// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-train-check <installation root> [--run]
//
// Reads every consist of TRAINS/CONSISTS_RTS and TRAINS/CONSISTS (as RTS
// does), resolves and parses every engine and wagon they use, and reports
// failures. With --run every consist that loads also drives on a straight
// test track (full throttle, then full brake) to check the simulation.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/simulation/driver_valve.hpp>
#include <openrts/simulation/stock_rules.hpp>
#include <openrts/simulation/adhesion.hpp>
#include <openrts/simulation/brake_shoes.hpp>
#include <openrts/simulation/pneumatic_devices.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts {
int dll_check(const core::Vfs& vfs, const std::filesystem::path& root, const std::vector<std::string>& args);
int brakes_survey(const core::Vfs& vfs);
int cab_check(const core::Vfs& vfs, const std::vector<std::string>& args);
int shape_check(const core::Vfs& vfs, const std::vector<std::string>& args);
int prim_flags_check(const core::Vfs& vfs, const std::vector<std::string>& args);
int wheel_survey(const core::Vfs& vfs, const std::vector<std::string>& args);
int tail_disc_survey(const core::Vfs& vfs, const std::vector<std::string>& args);
int wheel_profile(const core::Vfs& vfs, const std::vector<std::string>& args);
}

namespace {

using namespace openrts;

void walk(const core::Vfs& vfs, const core::VirtualPath& directory,
          const std::function<void(const core::VirtualPath&)>& visit) {
    for (const auto& entry : vfs.list(directory)) {
        if (entry.directory) {
            walk(vfs, entry.path, visit);
        } else {
            visit(entry.path);
        }
    }
}

} // namespace

// --brake: one train made of the named consists (stems, searched in every
// subfolder), accelerated with full throttle to `speed_kmh` on a straight
// level track, then the brake valve to emergency (VI). Prints the stopping
// distance and time, how long the brakes take to reach the last car, the
// largest coupler tension and compression, breaks and derailments.
// --brake-ratio <folder> ...: every .eng in the TRAINSET folders, read as
// RTS reads it (with its .rtseng): its brake force at the full cylinder
// against its weight (at 40 km/h, the content's), what its shoes make of it
// at a stop in an emergency (3.8 atm), and whether that outgrows the
// adhesion of dry (0.33) and wet (0.215) rails, as is and with the
// limit to real stock's (docs/train.md). A force marked * is the engine's
// ORTSBrakeForce, which the limit leaves as it is.
int brake_ratio(const core::Vfs& vfs, const std::vector<std::string>& folders) {
    std::printf("%-34s %6s %8s %6s %-9s %6s %6s  %-15s %s\n", "engine", "t", "F kN", "F/W", "shoes", "stop", "limit", "as is: dry/wet",
                "limited: dry/wet");
    for (const auto& folder : folders) {
        const auto dir = core::VirtualPath::parse("TRAINS/TRAINSET/" + folder);
        if (!dir) continue;
        for (const auto& entry : vfs.list(*dir)) {
            const auto name = std::string(entry.path.filename());
            if (entry.directory || name.size() < 5 || core::fold_case(name.substr(name.size() - 4)) != ".eng") continue;
            const auto stem = name.substr(0, name.size() - 4);
            const auto wagon = formats::load_wagon(vfs, folder, stem, true, simulation::StockRules::of(vfs));
            if (!wagon.ok() || wagon.mass <= 0.0f) continue;
            const auto& brakes = wagon.brakes;
            const float weight = wagon.mass * 10.0f;
            // ORTSBrakeForce, when given, is the realistic air's (marked *).
            const bool own = brakes.realistic_brake_force > 0.0f;
            const float force = own ? brakes.realistic_brake_force : brakes.max_brake_force;
            const float ratio = force / weight;
            const auto shoe = simulation::shoe_of(wagon);
            const float share = brakes.cylinder_pressure_for_max_force > 0.0f ? (std::min)(3.8f / brakes.cylinder_pressure_for_max_force, 1.5f) : 1.0f;
            const float stop = ratio * share * simulation::shoe_factor(shoe, 0.0f, share);
            const float limited = (own ? ratio : (std::min)(ratio, simulation::shoe_force_limit(shoe))) * share * simulation::shoe_factor(shoe, 0.0f, share);
            const float dry = simulation::wheel_rail_adhesion(0.0f);
            const float wet = dry * simulation::rail_factor(simulation::RailCondition::wet);
            const auto verdict = [&](const float at_stop) {
                return std::string(at_stop > dry ? "slides" : "holds") + "/" + (at_stop > wet ? "slides" : "holds");
            };
            std::printf("%-34s %6.1f %7.1f%s %6.3f %-9s %6.3f %6.3f  %-15s %s\n", (folder + "/" + stem).c_str(), wagon.mass / 1000.0f,
                        force / 1000.0f, own ? "*" : " ", ratio, formats::brake_shoe_name(shoe), stop, limited, verdict(stop).c_str(),
                        verdict(limited).c_str());
        }
    }
    return 0;
}

// --charge <wagons> <folder/eng>[!] ... <folder/wag> [--realistic] [--physical] [--auto-mode]: the
// engines (the first is the master, keyboard driven, no DLL) and `wagons`
// of the wagon, standing; how long the air takes (docs/train.md): from
// empty, and released after VI with the pipe empty. The cars' times: the
// head and tail pipe to 4.5 and 4.8, the tail's auxiliary reservoir to 4.5,
// every cylinder below 0.4 (released).
int charge_test(const core::Vfs& vfs, std::vector<std::string> args) {
    const auto realistic_flag = std::find(args.begin(), args.end(), "--realistic");
    bool realistic = realistic_flag != args.end();
    if (realistic) args.erase(realistic_flag);
    // --physical: the cars' air of parts (TrainSettings::physical_air, over
    // the realistic air).
    const auto physical_flag = std::find(args.begin(), args.end(), "--physical");
    const bool physical = physical_flag != args.end();
    if (physical) {
        args.erase(physical_flag);
        realistic = true;
    }
    // --auto-mode: the freight cars' auto mode 265А-1 (TrainSettings::freight_auto_mode).
    const auto auto_flag = std::find(args.begin(), args.end(), "--auto-mode");
    const bool auto_mode = auto_flag != args.end();
    if (auto_mode) args.erase(auto_flag);
    // --condition <1..10>: the brakes' condition (seed 1); at the end the
    // pipe's fall in III and IV.
    int condition = 0;
    if (const auto flag = std::find(args.begin(), args.end(), "--condition"); flag != args.end() && flag + 1 != args.end()) {
        condition = std::atoi((flag + 1)->c_str());
        args.erase(flag, flag + 2);
    }
    // --i-ii: from empty, the pipe at the head second by second in I held
    // 20 s, then from empty again in II (testers 2026-12-09: II must not
    // charge the pipe faster than I), then nothing else.
    // --release-i <step, atm>: charged in II, a service step of that much by
    // the УР, 30 s in IV, then I held 20 s: the УР and the pipe at the head,
    // the middle and the tail every half second (testers 2026-12-18 on the
    // pipe's rise in I).
    float release_i = 0.0f;
    if (const auto flag = std::find(args.begin(), args.end(), "--release-i"); flag != args.end() && flag + 1 != args.end()) {
        release_i = static_cast<float>(std::atof((flag + 1)->c_str()));
        args.erase(flag, flag + 2);
    }
    // --i-hold <s>: I held so long, then 40 s in II (the pipe's fall after
    // I; testers 2026-12-18).
    float i_hold = -1.0f;
    if (const auto flag = std::find(args.begin(), args.end(), "--i-hold"); flag != args.end() && flag + 1 != args.end()) {
        i_hold = static_cast<float>(std::atof((flag + 1)->c_str()));
        args.erase(flag, flag + 2);
    }
    const auto i_ii_flag = std::find(args.begin(), args.end(), "--i-ii");
    const bool i_ii = i_ii_flag != args.end();
    if (i_ii) args.erase(i_ii_flag);
    // --relay-watch <s> (with --physical): charged in II 15 min, then II held
    // so long, then a step of 0.5 by the УР and IV held so long: the 395's
    // equalising piston step by step, the УР, the pipe at the engine, the
    // supply and exhaust valves (a tester 2026-12-20: the piston waits for
    // the pipe to fall 0.1-0.2, then evens it with a jump).
    float relay_watch = 0.0f;
    if (const auto flag = std::find(args.begin(), args.end(), "--relay-watch"); flag != args.end() && flag + 1 != args.end()) {
        relay_watch = static_cast<float>(std::atof((flag + 1)->c_str()));
        args.erase(flag, flag + 2);
    }
    // --step-profile: the service step's wagons' cylinders along the train
    // (seven of them, head to tail) at 5, 10, 20 and 60 s; --step-iv: the
    // handle in IV after V instead of III (testers 2026-12-18: the head
    // cars brake harder than the tail ones).
    const auto profile_flag = std::find(args.begin(), args.end(), "--step-profile");
    const bool step_profile = profile_flag != args.end();
    if (step_profile) args.erase(profile_flag);
    const auto iv_flag = std::find(args.begin(), args.end(), "--step-iv");
    const bool step_iv = iv_flag != args.end();
    if (step_iv) args.erase(iv_flag);
    // --overcharge <УР> [--removal <s>] [--from <atm>] (testers 2026-12-23):
    // a freight train charged as the books say. The engine's pipe at `from`
    // (a full service, 3.5 by default) joined to the empty wagons, the
    // valve in I till the УР is that high, then II, its stabiliser taking
    // the overcharge off (`removal` s for 0.2, 80-120 in the books); the
    // head and tail every 15 s, when the tail comes to 4.8 and to the
    // charge, the overcharge off, wagons braked meanwhile. Then the last
    // car's end cock open 10 s at once (the 418, the head's fall), and
    // again once the overcharge is off and the train charged.
    // `--overcharge 0`: II alone from the same start, for comparison.
    // `--blow-at <s>`: the end cock opened that long after joining instead
    // (the train charged so far), and nothing else.
    float overcharge = -1.0f, removal = 0.0f, overcharge_from = 3.5f, blow_at = 0.0f;
    for (const auto* name : {"--overcharge", "--removal", "--from", "--blow-at"}) {
        if (const auto flag = std::find(args.begin(), args.end(), name); flag != args.end() && flag + 1 != args.end()) {
            const float v = static_cast<float>(std::atof((flag + 1)->c_str()));
            const std::string which(name);
            (which == "--overcharge" ? overcharge : which == "--removal" ? removal : which == "--from" ? overcharge_from : blow_at) = v;
            args.erase(flag, flag + 2);
        }
    }
    // --seed <n>: the condition's seed (each car's leak and tempo).
    unsigned seed = 1;
    if (const auto flag = std::find(args.begin(), args.end(), "--seed"); flag != args.end() && flag + 1 != args.end()) {
        seed = static_cast<unsigned>(std::atoi((flag + 1)->c_str()));
        args.erase(flag, flag + 2);
    }
    if (args.size() < 3) {
        std::fprintf(stderr, "--charge <wagons> <folder/eng>[!] ... <folder/wag>[,<folder/wag>...] [--realistic] [--physical] [--auto-mode] [--condition <1..10>] [--seed <n>]\n");
        return 2;
    }
    const auto count = static_cast<std::size_t>(std::atoi(args[0].c_str()));
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    const auto load = [&](std::string spec, const bool engine) -> const formats::WagonDefinition* {
        bool flipped = false;
        if (!spec.empty() && spec.back() == '!') {
            flipped = true;
            spec.pop_back();
        }
        (void)flipped;
        const auto slash = spec.find('/');
        if (slash == std::string::npos) return nullptr;
        auto wagon = std::make_unique<formats::WagonDefinition>(formats::load_wagon(vfs, spec.substr(0, slash), spec.substr(slash + 1), engine, simulation::StockRules::of(vfs)));
        if (!wagon->ok()) {
            std::fprintf(stderr, "%s: %s\n", spec.c_str(), wagon->error.c_str());
            return nullptr;
        }
        stock.push_back(std::move(wagon));
        return stock.back().get();
    };
    std::vector<simulation::CarSetup> cars;
    for (std::size_t k = 1; k + 1 < args.size(); ++k) {
        const auto* engine = load(args[k], true);
        if (!engine) return 2;
        cars.push_back({.definition = engine, .flipped = !args[k].empty() && args[k].back() == '!'});
    }
    // The wagons: one kind, or several by commas taken in turn (a mixed
    // train as a tester's); "-" none (a multiple unit of engines only).
    std::vector<const formats::WagonDefinition*> wagons;
    for (std::size_t from = 0; args.back() != "-" && from <= args.back().size();) {
        const auto comma = args.back().find(',', from);
        const auto spec = args.back().substr(from, comma == std::string::npos ? std::string::npos : comma - from);
        const auto* wagon = load(spec, false);
        if (!wagon) return 2;
        wagons.push_back(wagon);
        if (comma == std::string::npos) break;
        from = comma + 1;
    }
    for (std::size_t k = 0; k < count && !wagons.empty(); ++k) cars.push_back({.definition = wagons[k % wagons.size()]});
    double length = 0.0, mass = 0.0;
    for (const auto& car : cars) {
        length += car.definition->length;
        mass += car.definition->mass;
    }
    // The physical air's device data as the game reads it
    // (TRAINS/OPENRTS/PNEUMATICS, a --mount folder's too).
    if (physical) {
        auto devices = simulation::load_device_data(vfs);
        for (const auto& issue : devices.issues)
            std::fprintf(stderr, "%s:%d:%d: %s\n", issue.file.c_str(), issue.line, issue.column, issue.detail.c_str());
        if (!devices.changed.empty()) std::printf("device data: %zu values changed\n", devices.changed.size());
        simulation::set_device_data(devices.set);
    }
    auto network = simulation::straight_test_track(length + 2000.0);
    simulation::Train train(cars);
    if (realistic) train.set_brake_model(simulation::BrakeModel::realistic);
    train.set_physical_air(physical);
    train.set_freight_auto_mode(auto_mode);
    if (condition > 0) train.set_brake_condition(condition, seed);
    std::string error;
    if (!network || !train.place(*network, 1, length + 100.0, true, &error)) {
        std::fprintf(stderr, "cannot place the train: %s\n", error.c_str());
        return 2;
    }
    const auto driver = simulation::attach_keyboard_driver(train);
    if (!driver) {
        std::fprintf(stderr, "no engine to drive\n");
        return 2;
    }
    std::printf("train: %zu cars (%zu wagons), %.0f t, %.0f m; %s air%s\n", cars.size(), count, mass / 1000.0, train.length(),
                physical ? "physical" : realistic ? "realistic" : "RTS", auto_mode ? ", the freight cars' auto mode" : "");
    const auto n = train.cars().size();
    // The run: until every figure came or 30 min; a line every 30 s.
    const auto run = [&](const char* what) {
        double time = 0.0, head45 = -1, tail45 = -1, tail48 = -1, zr45 = -1, released = -1;
        float least_mr = 99.0f;
        std::printf("%s\n     s  head pipe  tail pipe  tail aux  most cyl   MR\n", what);
        while (time < 1800.0) {
            train.step();
            time += simulation::train_step;
            const auto& c = train.cars();
            float most = 0.0f;
            for (const auto& car : c) most = (std::max)(most, (std::max)(car.cylinder, car.independent));
            least_mr = (std::min)(least_mr, c.front().main_reservoir);
            if (head45 < 0 && c.front().pipe >= 4.5f) head45 = time;
            if (tail45 < 0 && c.back().pipe >= 4.5f) tail45 = time;
            if (tail48 < 0 && c.back().pipe >= 4.8f) tail48 = time;
            if (zr45 < 0 && c.back().auxiliary >= 4.5f) zr45 = time;
            if (released < 0 && most < 0.4f) released = time;
            if (std::fmod(time + 1e-6, 30.0) < simulation::train_step) {
                std::printf("  %4.0f  %9.2f  %9.2f  %8.2f  %8.2f  %4.2f\n", time, c.front().pipe, c.back().pipe, c.back().auxiliary, most,
                            c.front().main_reservoir);
            }
            if (head45 >= 0 && tail48 >= 0 && zr45 >= 0 && released >= 0) break;
        }
        const auto when = [](const double t) { return t < 0 ? std::string("not in 30 min") : std::to_string(static_cast<int>(t + 0.5)) + " s"; };
        std::printf("  head pipe 4.5: %s; tail pipe 4.5: %s, 4.8: %s; tail aux 4.5: %s; released (every cylinder < 0.4): %s; MR at least %.2f\n",
                    when(head45).c_str(), when(tail45).c_str(), when(tail48).c_str(), when(zr45).c_str(), when(released).c_str(),
                    least_mr);
    };
    // From empty: every car's pipe, reservoirs and cylinder at 0.
    for (std::size_t k = 0; k < n; ++k) {
        const auto& c = train.cars()[k];
        train.set_air(k, {.pipe = 0.0f, .charging_pipe = 0.0f, .cylinder = 0.0f, .auxiliary = 0.0f, .control = 0.0f,
                          .main_reservoir = c.main_reservoir});
    }
    if (overcharge >= 0.0f) {
        using Flags = simulation::Train::CarFlags;
        using Handle = simulation::DriverHandles::BrakeHandle;
        if (removal > 0.0f) simulation::overcharge_removal_seconds() = removal;
        const float charge = driver->charging_pressure;
        std::size_t engines = 0;
        while (engines < n && train.cars()[engines].definition->engine) ++engines;
        // The engines charged alone (their pipe, reservoirs) and brought to
        // `from` by a service application: the wagons still empty.
        for (std::size_t k = 0; k < n; ++k) {
            const auto& c = train.cars()[k];
            const float p = k < engines ? charge : 0.0f;
            train.set_air(k, {.pipe = p, .charging_pipe = 0.0f, .cylinder = 0.0f, .auxiliary = p, .control = p, .main_reservoir = c.main_reservoir});
        }
        // The realistic air takes them afresh: set_air leaves its distributors'
        // own state (a 483's РК) as it was, charged at the placing.
        train.set_brake_model(simulation::BrakeModel::rts);
        train.set_brake_model(simulation::BrakeModel::realistic);
        if (engines < n) train.set_car_flags(engines - 1, Flags::pipe_ends, simulation::pipe_cock_rear, true);
        driver->brake = Handle::running;
        for (int k = 0; k < static_cast<int>(60.0 / simulation::train_step); ++k) train.step();
        driver->brake = Handle::service;
        while (driver->equalising > overcharge_from) train.step();
        driver->brake = Handle::lap_feed;
        for (int k = 0; k < static_cast<int>(20.0 / simulation::train_step); ++k) train.step();
        // Joined: the hoses on, the cocks open.
        if (engines < n) train.set_car_flags(engines - 1, Flags::pipe_ends, simulation::pipe_cock_rear, false);
        train.set_car_flags(engines, Flags::pipe_ends, simulation::pipe_cock_front, false);
        const bool by_i = overcharge > 0.0f;
        driver->brake = by_i ? Handle::charge : Handle::running;
        std::printf("%s (removal %.0f s for 0.2), the engines' pipe %.2f joined to empty wagons:\n"
                    "     s    УР  head pipe  tail pipe  tail aux  tail РК  wagons braked  MR\n",
                    by_i ? "I till the УР is over the charge, then II" : "II alone", 0.2f / simulation::stabiliser_rate(),
                    train.cars().front().pipe);
        double t = 0.0, in_i = -1.0, tail48 = -1.0, tail_charge = -1.0, overcharge_off = -1.0, steady = -1.0, tail_rk48 = -1.0;
        float tail_before = 0.0f;
        double tail_checked = 0.0;
        std::size_t braked_most = 0;
        while (t < 3600.0) {
            train.step();
            t += simulation::train_step;
            if (by_i && driver->brake == Handle::charge && driver->equalising >= overcharge) {
                driver->brake = Handle::running;
                in_i = t;
            }
            const auto& c = train.cars();
            std::size_t braked = 0;
            for (std::size_t k = engines; k < n; ++k) braked += c[k].cylinder > 0.4f ? 1 : 0;
            if (in_i >= 0.0 || !by_i) braked_most = (std::max)(braked_most, braked);
            if (tail48 < 0.0 && c.back().pipe >= 4.8f) tail48 = t;
            // The tail's РК (a 483's): ready to brake by the step.
            if (tail_rk48 < 0.0 && c.back().control >= 4.8f) tail_rk48 = t;
            if (tail_charge < 0.0 && c.back().pipe >= charge - 0.02f) tail_charge = t;
            if (overcharge_off < 0.0 && (in_i >= 0.0 || !by_i) && driver->equalising <= charge + 0.01f) overcharge_off = t;
            // Steady: the tail risen less than 0.01 in 10 s (the gauge stands).
            if (t - tail_checked >= 10.0) {
                if (steady < 0.0 && t > 30.0 && c.back().pipe - tail_before < 0.01f) steady = t;
                tail_before = c.back().pipe;
                tail_checked = t;
            }
            if (std::fmod(t + 1e-6, 15.0) < simulation::train_step)
                std::printf("  %4.0f  %4.2f  %9.2f  %9.2f  %8.2f  %7.2f  %13zu  %4.2f\n", t, driver->equalising, c.front().pipe, c.back().pipe,
                            c.back().auxiliary, c.back().control, braked, c.front().main_reservoir);
            if (steady >= 0.0 && overcharge_off >= 0.0 && tail_charge >= 0.0 && (tail_rk48 >= 0.0 || t > 1200.0)) break;
            if (blow_at > 0.0f && t >= blow_at) break;
        }
        const auto when = [](const double v) { return v < 0 ? std::string("never") : std::to_string(static_cast<int>(v + 0.5)) + " s"; };
        std::printf("  I held %s; the tail's pipe 4.8 at %s, %.1f at %s; the tail stands still at %s; the overcharge off at %s; "
                    "wagons braked after I at most %zu; the tail's РК 4.8 at %s\n",
                    when(in_i).c_str(), when(tail48).c_str(), charge, when(tail_charge).c_str(), when(steady).c_str(),
                    when(overcharge_off).c_str(), braked_most, when(tail_rk48).c_str());
        // The continuity check: the last car's end cock open 10 s.
        const auto blow = [&](const char* when_text) {
            const float head0 = train.cars().front().pipe;
            float head_low = head0;
            double head_low_at = 0.0, lit_at = -1.0, discharge_at = -1.0;
            float rk = -1.0f;
            train.set_car_flags(n - 1, Flags::pipe_ends, simulation::pipe_cock_rear, false);
            double u = 0.0;
            for (int k = 0; k < static_cast<int>(10.0 / simulation::train_step); ++k) {
                train.step();
                u += simulation::train_step;
                const auto& c = train.cars();
                if (c.front().pipe < head_low) {
                    head_low = c.front().pipe;
                    head_low_at = u;
                }
                for (std::size_t e = 0; e < engines; ++e) {
                    if (lit_at < 0.0 && c[e].sensor418) lit_at = u;
                    if (discharge_at < 0.0 && c[e].distributor_discharge) {
                        discharge_at = u;
                        std::printf("    the engine %zu's 483 applies at %.2f s: its channel %.2f, cylinder %.2f, 418 %d, fitted %d\n", e, u,
                                    c[e].distributor_channel, c[e].cylinder, c[e].sensor418 ? 1 : 0,
                                    simulation::sensor418_fitted(*c[e].definition) ? 1 : 0);
                    }
                }
                if (std::fmod(u + 1e-6, 0.5) < simulation::train_step)
                    std::printf("    %4.1f  head pipe %.3f  the engine's РК %.3f  channel %.2f  cylinder %.2f  second engine pipe %.3f РК %.3f\n", u,
                                c.front().pipe, c.front().control, c.front().distributor_channel, c.front().cylinder,
                                c[engines - 1].pipe, c[engines - 1].control);
            }
            (void)rk;
            train.set_car_flags(n - 1, Flags::pipe_ends, simulation::pipe_cock_rear, true);
            std::printf("  the tail's end cock open 10 s %s (head %.2f, УР %.2f): the head's pipe down %.2f, lowest at %.1f s; "
                        "the engine's 483 applied (its additional discharge) %s; the 418 lit %s\n",
                        when_text, head0, driver->equalising, head0 - head_low, head_low_at,
                        discharge_at < 0 ? "never" : (std::to_string(discharge_at).substr(0, 4) + " s").c_str(),
                        lit_at < 0 ? "never" : (std::to_string(lit_at).substr(0, 4) + " s").c_str());
            for (int k = 0; k < static_cast<int>(120.0 / simulation::train_step); ++k) train.step();
        };
        if (blow_at > 0.0f) {
            blow(("at " + std::to_string(static_cast<int>(blow_at)) + " s").c_str());
            return 0;
        }
        blow("as the tail stood still");
        driver->brake = Handle::running;
        while (driver->equalising > charge + 0.01f) train.step();
        for (int k = 0; k < static_cast<int>(600.0 / simulation::train_step); ++k) train.step();
        blow("with the overcharge off, 10 min on");
        return 0;
    }
    if (relay_watch > 0.0f) {
        driver->brake = simulation::DriverHandles::BrakeHandle::running;
        for (int k = 0; k < static_cast<int>(900.0 / simulation::train_step); ++k) train.step();
        const auto watch = [&](const char* what) {
            std::printf("%s\n      s     УР   pipe0  pipe1  piston mm  speed mm/s  supply %%  l/min  exhaust %%  l/min\n", what);
            int openings = 0, steps = 0, moving_steps = 0;
            bool was_open = false;
            float least = 99.0f, most = 0.0f, gap = 0.0f;
            for (double t = 0.0; t < relay_watch; t += simulation::train_step) {
                train.step();
                const auto air = train.inspect_air(0);
                if (!air) {
                    std::printf("  no air of parts at the engine\n");
                    return;
                }
                const simulation::AirPiston* piston = nullptr;
                const simulation::AirLink *supply = nullptr, *exhaust = nullptr;
                for (const auto& p : air->pistons)
                    if (std::string(p.name).rfind("relay's equalising", 0) == 0) piston = &p;
                for (const auto& l : air->links) {
                    if (std::string(l.name) == "relay's supply valve") supply = &l;
                    if (std::string(l.name) == "relay's exhaust valve") exhaust = &l;
                }
                const auto& c = train.cars();
                const float p0 = c[0].pipe, p1 = c.size() > 1 ? c[1].pipe : p0;
                least = (std::min)(least, p0);
                most = (std::max)(most, p0);
                gap = (std::max)(gap, driver->equalising - p0);
                const bool open = supply && supply->opening > 0.0f;
                if (open && !was_open) ++openings;
                was_open = open;
                ++steps;
                if (piston && piston->moving) ++moving_steps;
                // Every second, and every step the piston moves.
                if ((piston && piston->moving) || std::fmod(t + 1e-6, 1.0) < simulation::train_step) {
                    std::printf("  %5.2f  %.3f  %.3f  %.3f  %8.3f  %10.2f  %8.1f  %5.0f  %9.1f  %5.0f\n", t, driver->equalising, p0, p1,
                                piston ? piston->position : 0.0f, piston ? piston->speed : 0.0f, supply ? supply->opening * 100.0f : 0.0f,
                                supply ? supply->flow : 0.0f, exhaust ? exhaust->opening * 100.0f : 0.0f, exhaust ? exhaust->flow : 0.0f);
                }
            }
            std::printf("  the supply valve opened %d times in %.0f s; the piston moving %d of %d steps; the pipe at the engine "
                        "%.3f..%.3f, at most %.3f under the УР\n",
                        openings, relay_watch, moving_steps, steps, least, most, gap);
        };
        watch("II held:");
        const float charged = driver->equalising;
        driver->brake = simulation::DriverHandles::BrakeHandle::service;
        while (driver->equalising > charged - 0.5f) train.step();
        driver->brake = simulation::DriverHandles::BrakeHandle::lap_feed;
        watch("a step of 0.5, IV held:");
        return 0;
    }
    if (release_i > 0.0f) {
        driver->brake = simulation::DriverHandles::BrakeHandle::running;
        for (int k = 0; k < static_cast<int>(900.0 / simulation::train_step); ++k) train.step();
        const float charged = driver->equalising;
        driver->brake = simulation::DriverHandles::BrakeHandle::service;
        while (driver->equalising > charged - release_i) train.step();
        driver->brake = simulation::DriverHandles::BrakeHandle::lap_feed;
        for (int k = 0; k < static_cast<int>(30.0 / simulation::train_step); ++k) train.step();
        std::printf("a step of %.2f, 30 s in IV, then I (MR %.2f): s  УР  pipe head/middle/tail  cylinder engine/head/tail\n", release_i,
                    train.cars().front().main_reservoir);
        driver->brake = simulation::DriverHandles::BrakeHandle::charge;
        const int halves = i_hold >= 0.0f ? static_cast<int>(i_hold * 2.0f + 0.5f) + 80 : 40;
        for (int half = 0; half <= halves; ++half) {
            if (i_hold >= 0.0f && half == static_cast<int>(i_hold * 2.0f + 0.5f)) {
                driver->brake = simulation::DriverHandles::BrakeHandle::running;
                std::printf("  II\n");
            }
            const auto& c = train.cars();
            std::printf("  %4.1f  %.2f  %.2f/%.2f/%.2f  %.2f/%.2f/%.2f\n", half * 0.5, driver->equalising, c.front().pipe, c[n / 2].pipe,
                        c.back().pipe, c.front().cylinder, c[n - count].cylinder, c.back().cylinder);
            for (int k = 0; k < static_cast<int>(0.5 / simulation::train_step + 0.5); ++k) train.step();
        }
        return 0;
    }
    if (i_ii) {
        const auto empty = [&] {
            for (std::size_t k = 0; k < n; ++k) {
                const auto& c = train.cars()[k];
                train.set_air(k, {.pipe = 0.0f, .charging_pipe = 0.0f, .cylinder = 0.0f, .auxiliary = 0.0f, .control = 0.0f,
                                  .main_reservoir = 9.0f});
                (void)c;
            }
            driver->equalising = 0.0f; // the УР empty too (a cold start)
        };
        for (const auto handle : {simulation::DriverHandles::BrakeHandle::charge, simulation::DriverHandles::BrakeHandle::running}) {
            empty();
            driver->brake = handle;
            std::printf("from empty (MR 9), the valve in %s: head pipe / tail pipe each second\n ",
                        handle == simulation::DriverHandles::BrakeHandle::charge ? "I" : "II");
            for (int second = 1; second <= 20; ++second) {
                for (int k = 0; k < static_cast<int>(1.0 / simulation::train_step + 0.5); ++k) train.step();
                std::printf(" %.2f/%.2f", train.cars().front().pipe, train.cars().back().pipe);
            }
            std::printf("\n");
        }
        return 0;
    }
    driver->brake = simulation::DriverHandles::BrakeHandle::running;
    run("from empty, the valve in II:");
    // Charged for 10 min more, then VI for 40 s, then II.
    for (int k = 0; k < static_cast<int>(600.0 / simulation::train_step); ++k) train.step();
    // The steady pipe in II (testers 2026-12-10: head to tail on 300 axles
    // about 0.10-0.15 at condition 6, 0.35-0.40 at 1).
    std::printf("steady in II: the УР %.3f, head pipe %.3f, middle %.3f, tail %.3f; head - tail %.3f\n", driver->equalising,
                train.cars().front().pipe, train.cars()[n / 2].pipe, train.cars().back().pipe,
                train.cars().front().pipe - train.cars().back().pipe);
    // VI: the emergency wave as Крылов's brake wave (below): the train's
    // length over the time to the last car's cylinder filling (0.05 atm).
    driver->brake = simulation::DriverHandles::BrakeHandle::emergency;
    double emergency_filling = -1.0, head_one = -1.0;
    const float head_before = train.cars().front().pipe;
    for (int k = 0; k < static_cast<int>(40.0 / simulation::train_step); ++k) {
        train.step();
        if (emergency_filling < 0.0 && train.cars().back().cylinder > 0.05f) emergency_filling = (k + 1) * simulation::train_step;
        if (head_one < 0.0 && train.cars().front().pipe <= 1.0f) head_one = (k + 1) * simulation::train_step;
    }
    // The 395's check (testers 2026-12-09): the head pipe 5 to 1 in VI in at
    // most 3 s, not under a second.
    std::printf("VI: the head pipe from %.2f to 1.0 in %.2f s\n", head_before, head_one);
    std::printf("after 40 s of VI: head pipe %.2f, tail pipe %.2f, tail aux %.2f, tail cylinder %.2f", train.cars().front().pipe,
                train.cars().back().pipe, train.cars().back().auxiliary, train.cars().back().cylinder);
    if (emergency_filling > 0.0) std::printf("; the emergency wave %.0f m/s (the last car at %.2f s)", train.length() / emergency_filling, emergency_filling);
    std::printf("\n");
    driver->brake = simulation::DriverHandles::BrakeHandle::running;
    run("released after VI, the valve in II:");
    // The service brake wave: charged 10 min more, then V for 1.6 s (the
    // pipe down about 0.4) and III; when each wagon's cylinder passes 0.1.
    // The wave as Крылов (§10, p. 23) gives it: the brake pipe's length
    // over the time from the handle put to braking to the air starting into
    // the last car's cylinder (here 0.05 atm in it); a 292-001's train 120
    // m/s, a 483's 270 (table 9; 290 in emergency). Until 2026-12-04 only
    // the speed from the first wagon to the last ("along the wagons", the
    // head's delay left out, about 385 m/s with 483s), still printed.
    // Engines alone ("-"): no wagons to time the waves by.
    if (count == 0) return 0;
    for (int k = 0; k < static_cast<int>(600.0 / simulation::train_step); ++k) train.step();
    driver->brake = simulation::DriverHandles::BrakeHandle::service;
    std::vector<double> applied(n, -1.0), filling(n, -1.0);
    double time = 0.0;
    while (time < 60.0) {
        if (time >= 1.6 && driver->brake == simulation::DriverHandles::BrakeHandle::service) {
            driver->brake = step_iv ? simulation::DriverHandles::BrakeHandle::lap_feed : simulation::DriverHandles::BrakeHandle::lap;
        }
        train.step();
        time += simulation::train_step;
        for (std::size_t k = 0; k < n; ++k) {
            if (applied[k] < 0.0 && train.cars()[k].cylinder > 0.1f) applied[k] = time;
            if (filling[k] < 0.0 && train.cars()[k].cylinder > 0.05f) filling[k] = time;
        }
        if (step_profile) {
            for (const double at : {5.0, 10.0, 20.0, 60.0}) {
                if (std::abs(time - at) >= simulation::train_step / 2) continue;
                std::printf("  step %s, %2.0f s: ТЦ/ТМ", step_iv ? "IV" : "III", at);
                for (int s = 0; s <= 6; ++s) {
                    const auto k = (n - count) + static_cast<std::size_t>(s) * (count - 1) / 6;
                    std::printf(" %.2f/%.2f", train.cars()[k].cylinder, train.cars()[k].pipe);
                }
                std::printf("\n");
            }
        }
    }
    const std::size_t first = n - count, last = n - 1;
    float least = 99.0f, most = 0.0f;
    for (std::size_t k = first; k <= last; ++k) {
        least = (std::min)(least, train.cars()[k].cylinder);
        most = (std::max)(most, train.cars()[k].cylinder);
    }
    const double span = std::abs(train.cars()[first].offset - train.cars()[last].offset);
    const double pipe_length = train.length();
    std::printf("service step (V 1.6 s, then III): first wagon brakes at %.2f s, the middle one at %.2f s, the last at %.2f s",
                applied[first], applied[(first + last) / 2], applied[last]);
    if (filling[last] > 0.0) std::printf("; the wave %.0f m/s (%.0f m in %.2f s)", pipe_length / filling[last], pipe_length, filling[last]);
    if (applied[first] >= 0.0 && applied[last] > applied[first]) std::printf(", along the wagons %.0f m/s", span / (applied[last] - applied[first]));
    std::printf("; after 60 s the wagons' cylinders %.2f..%.2f\n", least, most);
    // Full service (V until the УР is 1.5 down, then III), then II: the
    // first and last wagons' cylinders to 90 % of where they end, and the
    // last one released (< 0.4) (Крылов, table 9, a 483-000's train: 18 s
    // at the head, 48 s at the tail to 0.35 MPa; released in 60 s).
    driver->brake = simulation::DriverHandles::BrakeHandle::running;
    for (int k = 0; k < static_cast<int>(400.0 / simulation::train_step); ++k) train.step();
    const float charged_ur = driver->equalising;
    driver->brake = simulation::DriverHandles::BrakeHandle::service;
    std::vector<std::vector<float>> history(n);
    std::vector<double> first_applied(n, -1.0), first_filling(n, -1.0);
    time = 0.0;
    while (time < 90.0) {
        if (driver->brake == simulation::DriverHandles::BrakeHandle::service && driver->equalising <= charged_ur - 1.5f) {
            driver->brake = simulation::DriverHandles::BrakeHandle::lap;
        }
        train.step();
        time += simulation::train_step;
        for (std::size_t k = 0; k < n; ++k) {
            history[k].push_back(train.cars()[k].cylinder);
            if (first_applied[k] < 0.0 && train.cars()[k].cylinder > 0.1f) first_applied[k] = time;
            if (first_filling[k] < 0.0 && train.cars()[k].cylinder > 0.05f) first_filling[k] = time;
        }
    }
    const auto to90 = [&](const std::size_t k) {
        const float end = history[k].back();
        for (std::size_t s = 0; s < history[k].size(); ++s)
            if (history[k][s] >= 0.9f * end) return (s + 1) * simulation::train_step;
        return -1.0;
    };
    std::printf("full service: the wagons' cylinders %.2f (first) .. %.2f (last); to 90 %% of it: first %.1f s, last %.1f s",
                history[first].back(), history[last].back(), to90(first), to90(last));
    if (first_filling[last] > 0.0) std::printf("; the wave %.0f m/s", pipe_length / first_filling[last]);
    if (first_applied[first] >= 0.0 && first_applied[last] > first_applied[first])
        std::printf(", along the wagons %.0f m/s", span / (first_applied[last] - first_applied[first]));
    std::printf("\n");
    // II: when each wagon's cylinder is released (< 0.4), and the release
    // wave as the brake wave: the pipe's length over the time from the
    // handle in II to the last car's cylinder starting to fall (0.05 below
    // where it stood); along the wagons by the release as before.
    driver->brake = simulation::DriverHandles::BrakeHandle::running;
    std::vector<double> released(n, -1.0), releasing(n, -1.0);
    std::vector<float> held(n);
    for (std::size_t k = 0; k < n; ++k) held[k] = train.cars()[k].cylinder;
    time = 0.0;
    while (time < 300.0 && released[last] < 0.0) {
        train.step();
        time += simulation::train_step;
        for (std::size_t k = 0; k < n; ++k) {
            if (released[k] < 0.0 && train.cars()[k].cylinder < 0.4f) released[k] = time;
            if (releasing[k] < 0.0 && train.cars()[k].cylinder < held[k] - 0.05f) releasing[k] = time;
        }
    }
    std::printf("released by II: the first wagon %.1f s, the middle one %.1f s, the last %.1f s", released[first],
                released[(first + last) / 2], released[last]);
    if (releasing[last] > 0.0)
        std::printf("; the release wave %.0f m/s (the last starts at %.1f s)", pipe_length / releasing[last], releasing[last]);
    if (released[first] >= 0.0 && released[last] > released[first])
        std::printf(", along the wagons %.0f m/s", span / (released[last] - released[first]));
    std::printf("\n");
    // The pipe's tightness: charged 10 min more, then a minute in III (no
    // feed) and, charged again, a minute in IV (fed).
    for (const auto handle : {simulation::DriverHandles::BrakeHandle::lap, simulation::DriverHandles::BrakeHandle::lap_feed}) {
        driver->brake = simulation::DriverHandles::BrakeHandle::running;
        for (int k = 0; k < static_cast<int>(600.0 / simulation::train_step); ++k) train.step();
        const float head = train.cars().front().pipe, tail = train.cars().back().pipe, mr = train.cars().front().main_reservoir;
        driver->brake = handle;
        float highest = 0.0f;
        double first_braked = -1.0; // s, a wagon's cylinder over 0.4 by itself
        std::size_t braked = 0;
        for (int k = 0; k < static_cast<int>(60.0 / simulation::train_step); ++k) {
            train.step();
            for (std::size_t c = first; c <= last; ++c) {
                highest = (std::max)(highest, train.cars()[c].cylinder);
                if (first_braked < 0.0 && train.cars()[c].cylinder > 0.4f) first_braked = (k + 1) * simulation::train_step;
            }
        }
        for (std::size_t c = first; c <= last; ++c) braked += train.cars()[c].cylinder > 0.4f ? 1 : 0;
        std::printf("a minute in %s: head pipe %.2f -> %.2f, tail pipe %.2f -> %.2f, the wagons' cylinders up to %.2f, MR %.2f -> %.2f",
                    handle == simulation::DriverHandles::BrakeHandle::lap ? "III" : "IV", head, train.cars().front().pipe, tail,
                    train.cars().back().pipe, highest, mr, train.cars().front().main_reservoir);
        if (first_braked >= 0.0) std::printf("; the first wagon braked (> 0.4) at %.0f s, %zu at the end", first_braked, braked);
        std::printf("\n");
    }
    // The pipe's continuity (Т07, the testers' note 2026-12-04; Инструкция
    // 808-2022 ПКБ ЦВ, приложение К): charged, the valve in II, the last
    // car's end cock open for 10 s (as the game's check: the norm 8-10,
    // testers 2026-12-05 10) and shut; how far the fall goes, which
    // wagons brake and how the train recovers. Nothing here forces an
    // emergency: what brakes comes of the pipe at each car.
    if (realistic) {
        using Flags = simulation::Train::CarFlags;
        driver->brake = simulation::DriverHandles::BrakeHandle::running;
        for (int k = 0; k < static_cast<int>(600.0 / simulation::train_step); ++k) train.step();
        const float head0 = train.cars().front().pipe, tail0 = train.cars().back().pipe;
        std::printf("Т07, the last car's end cock open 10 s, the valve in II (head %.2f, tail %.2f):\n"
                    "     s  head pipe  mid pipe  tail pipe  wagons braked  most wagon cyl\n",
                    head0, tail0);
        float head_low = head0;
        double head_low_at = 0.0; // s after the cock opened
        std::vector<char> braked(n, 0);
        // The 418 (its ДДР): a locomotive's 483 starting an application with
        // its additional discharge while its ДТЦ is shut (CarState::sensor418;
        // any section's lights the working cab's lamp).
        bool sensor418 = false;
        std::vector<char> lit(first, 0); // which locomotive car's (the game's lamp is its cab's car's)
        const auto watch_418 = [&] {
            for (std::size_t c = 0; c < first; ++c) {
                const auto& car = train.cars()[c];
                if (car.sensor418) sensor418 = lit[c] = 1;
            }
        };
        const auto line = [&](const double t) {
            std::size_t now = 0;
            float most = 0.0f;
            for (std::size_t c = first; c <= last; ++c) {
                const float cyl = train.cars()[c].cylinder;
                if (cyl > 0.3f) ++now;
                most = (std::max)(most, cyl);
            }
            std::printf("  %4.1f  %9.2f  %8.2f  %9.2f  %13zu  %14.2f\n", t, train.cars().front().pipe, train.cars()[n / 2].pipe,
                        train.cars().back().pipe, now, most);
        };
        train.set_car_flags(n - 1, Flags::pipe_ends, simulation::pipe_cock_rear, false);
        double t = 0.0;
        for (int k = 0; k < static_cast<int>(10.0 / simulation::train_step); ++k) {
            train.step();
            t += simulation::train_step;
            if (train.cars().front().pipe < head_low) {
                head_low = train.cars().front().pipe;
                head_low_at = t;
            }
            watch_418();
            for (std::size_t c = first; c <= last; ++c)
                if (train.cars()[c].cylinder > 0.3f) braked[c] = 1;
            if (std::fmod(t + 1e-6, 2.0) < simulation::train_step) line(t);
        }
        train.set_car_flags(n - 1, Flags::pipe_ends, simulation::pipe_cock_rear, true);
        double released = -1.0;
        for (int k = 0; k < static_cast<int>(300.0 / simulation::train_step); ++k) {
            train.step();
            t += simulation::train_step;
            if (train.cars().front().pipe < head_low) {
                head_low = train.cars().front().pipe;
                head_low_at = t;
            }
            watch_418();
            float most = 0.0f;
            for (std::size_t c = first; c <= last; ++c) {
                if (train.cars()[c].cylinder > 0.3f) braked[c] = 1;
                most = (std::max)(most, train.cars()[c].cylinder);
            }
            if (std::fmod(t + 1e-6, 10.0) < simulation::train_step && t < 70.0) line(t);
            if (released < 0.0 && most < 0.4f && t > 9.0) released = t;
        }
        std::size_t ever = 0, front_most = n;
        for (std::size_t c = first; c <= last; ++c)
            if (braked[c]) {
                ++ever;
                front_most = (std::min)(front_most, c);
            }
        std::printf("  the head's pipe fell by %.2f atm at most (%.1f s after the cock opened); %zu of %zu wagons braked (cylinder > 0.3)",
                    head0 - head_low, head_low_at, ever,
                    last - first + 1);
        if (ever > 0) std::printf(", the foremost the %zu-th from the head", front_most - first + 1);
        std::printf("; the locomotives' 418 %s", sensor418 ? "lit" : "not lit");
        if (sensor418) {
            std::printf(" (car");
            for (std::size_t c = 0; c < first; ++c)
                if (lit[c]) std::printf(" %zu", c + 1);
            std::printf(")");
        }
        std::printf("; every cylinder < 0.4 again at %s\n",
                    released < 0.0 ? "not in 5 min" : (std::to_string(static_cast<int>(released + 0.5)) + " s").c_str());
        // Service steps by the УР (testers 2026-12-09: a 2ТЭ10М with 19
        // passenger cars went into emergency from the tail at 0.5): for each
        // depth, charged in II, V until the УР is that far down, then IV;
        // which car's accelerator fired first and why. The pipe's fall
        // behind a 0.6 s chamber as realistic_air.cpp keeps one, at the
        // train's step, the most each car saw before any emergency; with the
        // car's own КДР draw, which the model's chamber leaves out (0.25).
        for (const float depth : {0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 1.0f, 1.5f}) {
            driver->brake = simulation::DriverHandles::BrakeHandle::running;
            for (int k = 0; k < static_cast<int>(600.0 / simulation::train_step); ++k) train.step();
            (void)train.take_emergency_starts();
            (void)train.take_accelerators_fired();
            const float ur0 = driver->equalising;
            const bool detail = depth == 0.5f;
            if (detail)
                std::printf("УР 0.5 down (V, then IV), from УР %.2f, head %.2f, tail %.2f:" "\n"
                            "     s  head pipe  mid pipe  tail pipe    УР  most wagon cyl" "\n",
                            ur0, train.cars().front().pipe, train.cars().back().pipe);
            driver->brake = simulation::DriverHandles::BrakeHandle::service;
            std::vector<float> lowest(n, 99.0f), chamber(n), most_lag(n, 0.0f);
            for (std::size_t c = 0; c < n; ++c) chamber[c] = train.cars()[c].pipe;
            std::vector<simulation::Train::EmergencyStart> starts;
            float least_pipe_before = 99.0f; // the first-fired car's pipe when it fired
            for (int k = 1; k <= static_cast<int>(40.0 / simulation::train_step); ++k) {
                if (driver->brake == simulation::DriverHandles::BrakeHandle::service && driver->equalising <= ur0 - depth)
                    driver->brake = simulation::DriverHandles::BrakeHandle::lap_feed;
                train.step();
                const auto now = train.take_emergency_starts();
                if (starts.empty() && !now.empty()) least_pipe_before = train.cars()[now.front().car].pipe;
                for (std::size_t c = 0; c < n; ++c) {
                    const float p = train.cars()[c].pipe;
                    if (starts.empty() && now.empty()) {
                        lowest[c] = (std::min)(lowest[c], p);
                        most_lag[c] = (std::max)(most_lag[c], chamber[c] - p);
                    }
                    chamber[c] += (p - chamber[c]) * (std::min)(static_cast<float>(simulation::train_step) / 0.6f, 1.0f);
                }
                for (const auto& s : now) starts.push_back(s);
                const double t = k * simulation::train_step;
                if (detail && t <= 8.0 && std::fmod(t + 1e-6, 0.25) < simulation::train_step) {
                    float most = 0.0f;
                    for (std::size_t c = first; c <= last; ++c) most = (std::max)(most, train.cars()[c].cylinder);
                    std::printf("  %4.2f  %9.2f  %8.2f  %9.2f  %5.2f  %14.2f" "\n", t, train.cars().front().pipe, train.cars()[n / 2].pipe,
                                train.cars().back().pipe, driver->equalising, most);
                }
            }
            (void)train.take_accelerators_fired();
            float most = 0.0f;
            for (std::size_t c = first; c <= last; ++c) most = (std::max)(most, train.cars()[c].cylinder);
            std::printf("УР %.1f down: ", depth);
            if (starts.empty()) {
                std::printf("no emergency");
            } else {
                using C = simulation::Train::EmergencyStart::Cause;
                const auto& s = starts.front();
                std::printf("EMERGENCY, first car %zu (%s, its pipe %.2f), %zu cars", s.car + 1,
                            s.cause == C::valve      ? "valve"
                            : s.cause == C::open_end ? "open end"
                            : s.cause == C::fast_fall ? "fast fall"
                            : s.cause == C::script   ? "script"
                                                     : "restored",
                            least_pipe_before, starts.size());
            }
            std::printf("; wagons' cylinders up to %.2f; before it, the lowest pipe / most fall behind 0.6 s (head, mid, tail): %.2f/%.2f %.2f/%.2f %.2f/%.2f" "\n",
                        most, lowest[0], most_lag[0], lowest[n / 2], most_lag[n / 2], lowest[n - 1], most_lag[n - 1]);
            if (detail) {
                std::printf("  each car's lowest pipe / most fall behind 0.6 s before it:");
                for (std::size_t c = 0; c < n; ++c) std::printf(" %zu:%.2f/%.2f", c + 1, lowest[c], most_lag[c]);
                std::printf("\n");
            }
        }
        // The train's tightness by the main reservoirs (testers 2026-12-10,
        // the density check): charged in II, the compressors stopped (here
        // from their cut-out, the governor keeping them off down to its
        // cut-in), the reservoirs' fall by 0.5 timed after the first 0.4.
        // The sections' reservoirs are one (the feed pipe); their volume as
        // the simulation reads the files (over 100: litres, else ft³).
        driver->brake = simulation::DriverHandles::BrakeHandle::running;
        for (int k = 0; k < static_cast<int>(600.0 / simulation::train_step); ++k) train.step();
        double reservoirs = 0.0; // m³
        for (std::size_t c = 0; c < first; ++c) {
            const auto& engine = train.cars()[c].definition->engine;
            if (!engine) continue;
            const float v = engine->main_reservoir_volume;
            reservoirs += v <= 0.0f ? 1.0 : v > 100.0f ? v * 0.001 : v * 0.0283;
        }
        const auto range = simulation::compressor_range(train.cars().front().definition->engine ? &*train.cars().front().definition->engine : nullptr);
        double waited = 0.0;
        while (train.cars().front().main_reservoir < range.off - 0.01f && waited < 900.0) {
            train.step();
            waited += simulation::train_step;
        }
        const float top = train.cars().front().main_reservoir;
        double since = 0.0, from = -1.0, to = -1.0;
        while (since < 1200.0 && to < 0.0 && train.cars().front().main_reservoir >= range.on) {
            train.step();
            since += simulation::train_step;
            const float mr = train.cars().front().main_reservoir;
            if (from < 0.0 && mr <= top - 0.4f) from = since;
            if (from >= 0.0 && mr <= top - 0.9f) to = since;
        }
        if (to > 0.0) {
            const double seconds = to - from;
            std::printf("density (II, the compressors off from %.2f): the main reservoirs (%.0f l) 0.5 down in %.0f s after the first 0.4; "
                        "the leaks %.0f l/min of free air; head pipe %.2f, tail %.2f\n",
                        top, reservoirs * 1000.0, seconds, 0.5 * reservoirs * 1000.0 / seconds * 60.0, train.cars().front().pipe,
                        train.cars().back().pipe);
        } else {
            std::printf("density: no 0.9 fall between the compressor's cut-out %.2f and cut-in %.2f\n", range.off, range.on);
        }
        // The valve held in I (testers 2026-12-05: a passenger train's
        // pipe at the head rose to about 5.8 and stood there): charged in
        // II, then 30 s in I.
        driver->brake = simulation::DriverHandles::BrakeHandle::running;
        for (int k = 0; k < static_cast<int>(600.0 / simulation::train_step); ++k) train.step();
        std::printf("I held 30 s after a charge in II:\n"
                    "     s  head pipe  mid pipe  tail pipe    УР     MR\n");
        driver->brake = simulation::DriverHandles::BrakeHandle::charge;
        for (int k = 1; k <= static_cast<int>(30.0 / simulation::train_step); ++k) {
            train.step();
            const double s = k * simulation::train_step;
            if (std::fmod(s + 1e-6, 2.0) < simulation::train_step)
                std::printf("%6.1f  %9.2f  %8.2f  %9.2f  %5.2f  %5.2f\n", s, train.cars().front().pipe, train.cars()[n / 2].pipe,
                            train.cars().back().pipe, driver->equalising, train.cars().front().main_reservoir);
        }
        driver->brake = simulation::DriverHandles::BrakeHandle::running;
    }
    if (condition > 0) std::printf("brakes' condition %d: brake pressing %.0f tf per 100 tf\n", condition, train.brake_pressing());
    return 0;
}

int brake_test(const core::Vfs& vfs, const std::vector<core::VirtualPath>& consists, const double speed_kmh,
               std::vector<std::string> names) {
    // --realistic among the names: accepted for older scripts, the air is always the realistic one.
    const auto realistic_flag = std::find(names.begin(), names.end(), "--realistic");
    const bool realistic = realistic_flag != names.end();
    if (realistic) names.erase(realistic_flag);
    (void)realistic;
    // --limit-brakes: TrainSettings::limit_brake_force.
    const auto limit_flag = std::find(names.begin(), names.end(), "--limit-brakes");
    const bool limit_brakes = limit_flag != names.end();
    if (limit_brakes) names.erase(limit_flag);
    // --rails dry|wet|snow|ice|leaves: the rails' state (adhesion.hpp); RTS's by default.
    auto rails = simulation::RailCondition::rts;
    if (const auto flag = std::find(names.begin(), names.end(), "--rails"); flag != names.end() && flag + 1 != names.end()) {
        const auto value = *(flag + 1);
        rails = value == "dry"    ? simulation::RailCondition::dry
              : value == "wet"    ? simulation::RailCondition::wet
              : value == "snow"   ? simulation::RailCondition::snow
              : value == "ice"    ? simulation::RailCondition::ice
              : value == "leaves" ? simulation::RailCondition::leaves
                                  : simulation::RailCondition::rts;
        names.erase(flag, flag + 2);
    }
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    std::vector<simulation::CarSetup> cars;
    for (const auto& name : names) {
        const core::VirtualPath* found = nullptr;
        for (const auto& path : consists) {
            // The file name without ".con".
            auto stem = std::string(path.filename());
            if (stem.size() > 4) stem.resize(stem.size() - 4);
            if (core::fold_case(stem) == core::fold_case(name)) found = &path;
        }
        if (!found) {
            std::fprintf(stderr, "consist %s not found\n", name.c_str());
            return 2;
        }
        std::string error;
        const auto bytes = vfs.read(*found, &error);
        const auto consist = bytes ? formats::parse_consist(*bytes) : formats::ConsistDefinition{.error = error};
        if (!consist.ok()) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), consist.error.c_str());
            return 2;
        }
        for (const auto& entry : consist.entries) {
            auto wagon = std::make_unique<formats::WagonDefinition>(formats::load_wagon(vfs, entry.folder, entry.name, entry.engine, simulation::StockRules::of(vfs)));
            if (!wagon->ok()) {
                std::fprintf(stderr, "%s/%s: %s\n", entry.folder.c_str(), entry.name.c_str(), wagon->error.c_str());
                return 2;
            }
            cars.push_back({.definition = wagon.get(), .flipped = entry.flipped});
            stock.push_back(std::move(wagon));
        }
    }
    double length = 0.0, mass = 0.0;
    for (const auto& car : cars) {
        length += car.definition->length;
        mass += car.definition->mass;
    }
    auto network = simulation::straight_test_track(length + 80000.0);
    simulation::Train train(cars);
    train.set_rails(rails);
    train.set_limit_brake_force(limit_brakes);
    std::string error;
    if (!network || !train.place(*network, 1, length + 100.0, true, &error)) {
        std::fprintf(stderr, "cannot place the train: %s\n", error.c_str());
        return 2;
    }
    const auto driver = simulation::attach_keyboard_driver(train);
    if (!driver) {
        std::fprintf(stderr, "no engine to drive\n");
        return 2;
    }
    std::printf("train: %zu cars, %.0f t, %.0f m (%s)\n", cars.size(), mass / 1000.0, train.length(), names.front().c_str());

    struct Extreme {
        double force = 0.0;
        std::size_t coupler = 0;
        double time = 0.0;
    };
    Extreme tension, compression;
    std::size_t breaks = 0, derailments = 0;
    std::string first_derailment;
    double time = 0.0;
    const auto watch = [&] {
        const auto& states = train.cars();
        for (std::size_t j = 0; j + 1 < states.size(); ++j) {
            const double force = states[j].coupler_force;
            if (force > tension.force) tension = {force, j + 1, time};
            if (-force > compression.force) compression = {-force, j + 1, time};
        }
        for (const auto& event : train.take_events()) {
            if (event.kind == simulation::TrainEventKind::coupler_break) ++breaks;
            if (event.kind == simulation::TrainEventKind::derailment && derailments++ == 0) {
                char text[64];
                std::snprintf(text, sizeof text, "car %u at %.1f s", event.car + 1, time);
                first_derailment = text;
            }
        }
    };

    // Accelerate: full throttle until the speed is reached.
    driver->reverser = 1;
    driver->throttle = driver->notches;
    const double target = speed_kmh / 3.6;
    while (train.speed() < target && time < 1800.0) {
        train.step();
        time += simulation::train_step;
        watch();
    }
    if (train.speed() < target) {
        std::printf("did not reach %.0f km/h in 30 min (top %.1f km/h)\n", speed_kmh, train.speed() * 3.6);
        return 1;
    }
    std::printf("start: %.0f km/h after %.0f s; on the way the largest tension %.0f kN (coupler %zu), compression %.0f kN (coupler %zu)\n",
                train.speed() * 3.6, time, tension.force / 1000.0, tension.coupler, compression.force / 1000.0, compression.coupler);

    // Emergency.
    tension = compression = {};
    breaks = derailments = 0;
    first_derailment.clear();
    driver->throttle = 0;
    driver->brake = simulation::KeyboardController::BrakeHandle::emergency;
    const double brake_at = time;
    const double from = train.front_end()->offset();
    const double speed_at_brake = train.speed();
    double head_brakes = -1.0, tail_brakes = -1.0;
    std::string profile;
    double next_mark = 0.0;
    const auto fastest = [&] {
        double fastest_speed = 0.0;
        for (const auto& car : train.cars()) fastest_speed = (std::max)(fastest_speed, std::abs(static_cast<double>(car.velocity)));
        return fastest_speed;
    };
    while (fastest() > 0.01 && time - brake_at < 900.0) {
        const double since = time - brake_at;
        if (since >= next_mark) {
            char mark[48];
            std::snprintf(mark, sizeof mark, "%s%.0f s %.0f km/h", profile.empty() ? "" : ", ", since, train.speed() * 3.6);
            profile += mark;
            next_mark += 10.0;
        }
        train.step();
        time += simulation::train_step;
        watch();
        if (head_brakes < 0.0 && train.cars().front().cylinder > 0.1f) head_brakes = time - brake_at;
        // Where the first car's wheels start sliding (the realistic air).
        if (static bool told = false; !told && train.cars().front().sliding()) {
            told = true;
            const auto& c = train.cars().front();
            std::printf("  car 1 slides from %.1f km/h: cylinder %.2f, independent %.2f, brake %.0f kN, shoes wet %.2f\n",
                        std::abs(c.velocity) * 3.6, c.cylinder, c.independent, c.brake_force / 1000.0, c.shoe_state[0].wet);
        }
        if (tail_brakes < 0.0 && train.cars().back().cylinder > 0.1f) tail_brakes = time - brake_at;
    }
    const double distance = std::abs(train.front_end()->offset() - from);
    std::printf("emergency at %.1f km/h: stopped after %.0f m in %.0f s\n", speed_at_brake * 3.6, distance, time - brake_at);
    std::printf("  brakes: the first car after %.1f s, the last after %.1f s (cylinder above 0.1 atm)\n", head_brakes, tail_brakes);
    {
        // Wheel slide (the realistic air): the cars that slid and how far.
        std::size_t slid = 0;
        float most = 0.0f;
        for (const auto& car : train.cars()) {
            if (car.slid > 0.0f) ++slid;
            most = (std::max)(most, car.slid);
        }
        std::printf("  wheel slide: %zu cars slid, the most %.0f m\n", slid, most);
        for (std::size_t k = 0; k < train.cars().size(); ++k) {
            const auto& car = train.cars()[k];
            if (car.slid > 0.0f) std::printf("    car %zu (%s): %.0f m\n", k + 1, car.definition->name.c_str(), car.slid);
        }
    }
    std::printf("  couplers: the largest compression %.0f kN (coupler %zu, %.1f s), tension %.0f kN (coupler %zu, %.1f s)\n",
                compression.force / 1000.0, compression.coupler, compression.time - brake_at, tension.force / 1000.0, tension.coupler,
                tension.time - brake_at);
    std::printf("  coupler breaks %zu, derailments %zu%s%s\n", breaks, derailments, first_derailment.empty() ? "" : ", first: ",
                first_derailment.c_str());
    {
        // The shoes' warmth at the stop (simulation/adhesion.cpp): the hottest bogie.
        float hottest = 0.0f;
        std::size_t hottest_car = 0;
        for (std::size_t k = 0; k < train.cars().size(); ++k) {
            for (const auto& shoe : train.cars()[k].shoe_state) {
                if (shoe.heat > hottest) {
                    hottest = shoe.heat;
                    hottest_car = k + 1;
                }
            }
        }
        std::printf("  shoes at the stop: the hottest +%.0f K (car %zu)\n", hottest, hottest_car);
    }
    std::printf("  speed: %s\n", profile.c_str());

    // Release: the valve to II (running), as after a stop; how long the
    // pipe, the cylinders and the auxiliary reservoirs take.
    driver->brake = simulation::KeyboardController::BrakeHandle::running;
    const double release_at = time;
    struct Mark {
        const char* what;
        std::function<bool()> reached;
        double at = -1.0;
    };
    const auto& states = train.cars();
    const std::size_t middle = states.size() / 2;
    std::vector<Mark> marks{
        {"head pipe 4.8 atm", [&] { return train.cars().front().pipe >= 4.8f; }},
        {"middle pipe 4.5 atm", [&] { return train.cars()[middle].pipe >= 4.5f; }},
        {"tail pipe 4.5 atm", [&] { return train.cars().back().pipe >= 4.5f; }},
        {"tail pipe 4.9 atm", [&] { return train.cars().back().pipe >= 4.9f; }},
        {"head cylinder below 0.4 atm", [&] { return train.cars()[2].cylinder < 0.4f; }},
        {"tail cylinder below 0.4 atm", [&] { return train.cars().back().cylinder < 0.4f; }},
        {"tail auxiliary 4.8 atm", [&] { return train.cars().back().auxiliary >= 4.8f; }},
    };
    float lowest_main = train.cars().front().main_reservoir;
    const float start_pipe = states.front().pipe;
    double next_row = 0.0;
    std::printf("release (II): t, pipe head / middle / tail, tail cylinder, tail auxiliary, main reservoir, equalising (atm)\n");
    while (time - release_at < 900.0) {
        if (time - release_at >= next_row && next_row <= 300.0) {
            const auto& s = train.cars();
            std::printf("  %4.0f s  pipe %.2f / %.2f / %.2f  cyl %.2f  aux %.2f  main %.2f  eq %.2f\n", time - release_at, s.front().pipe,
                        s[middle].pipe, s.back().pipe, s.back().cylinder, s.back().auxiliary, s.front().main_reservoir,
                        driver->equalising);
            next_row += next_row < 60.0 ? 10.0 : 60.0;
        }
        train.step();
        time += simulation::train_step;
        lowest_main = (std::min)(lowest_main, train.cars().front().main_reservoir);
        bool all = true;
        for (auto& mark : marks) {
            if (mark.at < 0.0 && mark.reached()) mark.at = time - release_at;
            all = all && mark.at >= 0.0;
        }
        if (all) break;
    }
    std::printf("release (II) after the stop, the pipe from %.2f atm at the head:\n", start_pipe);
    for (const auto& mark : marks) {
        if (mark.at >= 0.0) std::printf("  %-28s after %5.1f s\n", mark.what, mark.at);
        else std::printf("  %-28s not within 900 s\n", mark.what);
    }
    std::printf("  main reservoir at its lowest %.2f atm; equalising reservoir now %.2f atm\n", lowest_main,
                driver->equalising);
    return 0;
}

// The command line as UTF-8 (Windows hands main() the ANSI code page, which
// loses consist names such as "ВЛ85-001").
std::vector<std::string> utf8_arguments(int argc, char** argv) {
#ifdef _WIN32
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        std::vector<std::string> out;
        for (int i = 0; i < count; ++i) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string a(static_cast<std::size_t>((std::max)(n - 1, 0)), '\0');
            if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, a.data(), n, nullptr, nullptr);
            out.push_back(std::move(a));
        }
        LocalFree(wide);
        return out;
    }
#endif
    return std::vector<std::string>(argv, argv + argc);
}

int main(int argc, char** argv) {
    auto args = utf8_arguments(argc, argv);
    // --mount <folder>: a content folder over the installation, as the
    // viewer's (a copy to change without touching the installation).
    std::vector<std::filesystem::path> mounts;
    for (std::size_t i = 1; i + 1 < args.size();) {
        if (args[i] == "--mount") {
            mounts.emplace_back(std::u8string(args[i + 1].begin(), args[i + 1].end()));
            args.erase(args.begin() + static_cast<std::ptrdiff_t>(i), args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
        } else {
            ++i;
        }
    }
    std::vector<char*> pointers;
    for (const auto& a : args) pointers.push_back(const_cast<char*>(a.c_str()));
    argc = static_cast<int>(pointers.size());
    argv = pointers.data();
    if (argc < 2) {
        std::fprintf(stderr, "usage: openrts-train-check <installation root> [--run]\n"
                             "       openrts-train-check <installation root> --brake <km/h> <consist> [consist...]\n"
                             "       openrts-train-check <installation root> --dll <TRAINSET folder> <eng|wag>[!]... [--script <file>] [--seconds <s>]\n");
        return 2;
    }
    const bool run = argc > 2 && std::string(argv[2]) == "--run";
    const std::filesystem::path root = std::filesystem::path(std::u8string(args[1].begin(), args[1].end()));
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    if (!mounts.empty()) {
        int order = 1000;
        for (const auto& extra : mounts) vfs.mount_directory(extra, {.layer = core::VfsLayer::mod, .priority = order++});
        vfs.build_index();
    }

    std::vector<core::VirtualPath> consists;
    for (const char* top : {"TRAINS/CONSISTS_RTS", "TRAINS/CONSISTS"}) {
        if (const auto directory = core::VirtualPath::parse(top)) {
            walk(vfs, *directory, [&](const core::VirtualPath& path) {
                if (core::fold_case(path.extension()) == ".con") consists.push_back(path);
            });
        }
    }
    if (argc > 4 && std::string(argv[2]) == "--ace-raw") {
        // A texture as raw RGBA8 (for viewing): --ace-raw <virtual path> <out file>.
        const auto path = core::VirtualPath::parse(argv[3]);
        const auto decoded = path ? formats::decode_ace_rgba(vfs, *path) : formats::AceDecodeResult{.error = "bad path"};
        if (!decoded.ok()) {
            std::fprintf(stderr, "%s: %s\n", argv[3], decoded.error.c_str());
            return 1;
        }
        std::FILE* out = nullptr;
        if (fopen_s(&out, argv[4], "wb") == 0 && out) {
            std::fwrite(decoded.image->pixels.data(), 1, decoded.image->pixels.size(), out);
            std::fclose(out);
        }
        std::printf("%u %u\n", decoded.image->width, decoded.image->height);
        return 0;
    }
    if (argc > 2 && std::string(argv[2]) == "--prim-flags") {
        return prim_flags_check(vfs, std::vector<std::string>(argv + 3, argv + argc));
    }
    if (argc > 2 && std::string(argv[2]) == "--shape") {
        return shape_check(vfs, std::vector<std::string>(argv + 3, argv + argc));
    }
    if (argc > 2 && std::string(argv[2]) == "--cab") {
        return cab_check(vfs, std::vector<std::string>(argv + 3, argv + argc));
    }
    if (argc > 2 && std::string(argv[2]) == "--brakes-survey") return brakes_survey(vfs);
    if (argc > 2 && std::string(argv[2]) == "--wheels") return wheel_survey(vfs, std::vector<std::string>(argv + 3, argv + argc));
    if (argc > 2 && std::string(argv[2]) == "--tail-discs") return tail_disc_survey(vfs, std::vector<std::string>(argv + 3, argv + argc));
    if (argc > 2 && std::string(argv[2]) == "--wheel-profile") return wheel_profile(vfs, std::vector<std::string>(argv + 3, argv + argc));
    if (argc > 2 && std::string(argv[2]) == "--dll") {
        return dll_check(vfs, root, std::vector<std::string>(argv + 3, argv + argc));
    }
    if (argc > 3 && std::string(argv[2]) == "--brake-ratio") {
        return brake_ratio(vfs, std::vector<std::string>(argv + 3, argv + argc));
    }
    if (argc > 4 && std::string(argv[2]) == "--charge") {
        return charge_test(vfs, std::vector<std::string>(argv + 3, argv + argc));
    }
    if (argc > 4 && std::string(argv[2]) == "--brake") {
        return brake_test(vfs, consists, std::atof(argv[3]), std::vector<std::string>(argv + 4, argv + argc));
    }

    std::size_t consist_failed = 0;
    std::size_t consists_complete = 0;
    std::map<std::string, formats::WagonDefinition> stock; // by path key
    std::map<std::string, std::size_t> missing;             // file -> uses
    std::map<std::string, std::string> broken;              // file -> error
    std::vector<std::string> consist_errors;
    std::vector<std::pair<std::string, formats::ConsistDefinition>> loaded;
    for (const auto& path : consists) {
        std::string error;
        const auto bytes = vfs.read(path, &error);
        auto consist = bytes ? formats::parse_consist(*bytes) : formats::ConsistDefinition{.error = error};
        if (!consist.ok()) {
            ++consist_failed;
            if (consist_errors.size() < 10) consist_errors.push_back(path.str() + ": " + consist.error);
            continue;
        }
        bool complete = true;
        for (const auto& entry : consist.entries) {
            const auto file = formats::wagon_path(entry.folder, entry.name, entry.engine);
            if (!vfs.exists(file)) {
                ++missing[file.str()];
                complete = false;
                continue;
            }
            auto [it, inserted] = stock.try_emplace(file.key());
            if (inserted) it->second = formats::load_wagon(vfs, entry.folder, entry.name, entry.engine, simulation::StockRules::of(vfs));
            if (!it->second.ok()) {
                broken[file.str()] = it->second.error;
                complete = false;
            }
        }
        if (complete) {
            ++consists_complete;
            loaded.emplace_back(path.str(), std::move(consist));
        }
    }

    std::size_t engines = 0;
    std::size_t with_dll = 0;
    std::size_t no_shape = 0;
    for (const auto& [_, wagon] : stock) {
        if (wagon.engine) {
            ++engines;
            with_dll += wagon.engine->library_module.empty() ? 0 : 1;
        }
        no_shape += wagon.shape.empty() ? 1 : 0;
    }
    std::printf("consists: %zu read, %zu failed, %zu with all stock loadable\n", consists.size() - consist_failed,
                consist_failed, consists_complete);
    std::printf("stock: %zu files (%zu engines, %zu with a DLL), %zu broken, %zu missing files, %zu without shape\n",
                stock.size(), engines, with_dll, broken.size(), missing.size(), no_shape);
    std::size_t shown = 0;
    for (const auto& [file, error] : broken) {
        if (shown++ >= 12) break;
        std::printf("  BROKEN %s: %s\n", file.c_str(), error.c_str());
    }
    shown = 0;
    for (const auto& [file, uses] : missing) {
        if (shown++ >= 8) break;
        std::printf("  missing %s (%zu uses)\n", file.c_str(), uses);
    }
    for (const auto& line : consist_errors) std::printf("  FAIL %s\n", line.c_str());

    int status = consist_failed > 0 ? 1 : 0;
    if (run) {
        std::size_t ran = 0;
        std::size_t bad = 0;
        double worst_stop = 0.0;
        for (const auto& [path, consist] : loaded) {
            std::vector<simulation::CarSetup> cars;
            for (const auto& entry : consist.entries) {
                const auto& wagon = stock.at(formats::wagon_path(entry.folder, entry.name, entry.engine).key());
                cars.push_back({.definition = &wagon, .flipped = entry.flipped});
            }
            const auto result = simulation::test_run(cars);
            ++ran;
            if (!result.ok) {
                if (++bad <= 10) std::printf("  RUN %s: %s\n", path.c_str(), result.message.c_str());
                continue;
            }
            worst_stop = (std::max)(worst_stop, result.stopping_time);
        }
        std::printf("runs: %zu consists, %zu failed, longest stop %.0f s\n", ran, bad, worst_stop);
        if (bad > 0) status = 1;
    }
    return status;
}
