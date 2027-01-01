// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-coupler-run: a freight train on openRTS's couplers (the СА-3 with
// the Ш-1-ТМ, docs/train.md "Couplers") over a profile of grade breaks, in
// traction and braking modes: the couplers' peak forces by joint and in time
// (testers 2026-12-12: how close the train's longitudinal forces come to the
// real ones, for a coupler break model).
//
//   openrts-coupler-run <root> [--wagon folder/name] [--cars 60]
//       [--consist "E30,L30"] [--empty-wagon folder/name] [--sections 2]
//       [--profile "4000:0,1500:-6,1500:6,1500:-6,6000:0"] [--condition 1..10]
//       [--scenario name[,name...]|all] [--out folder] [--forces name[,name...]|all]
//       [--swing-window 5] [--swing-min 100] [--coupler openrts|rts]
//       [--coach folder/name] [--passenger-gear r2p|r5p]
//       [--loco vl80s|vl10|te10m] [--spin-up s]
//       [--release-speed km/h] [--release-at km/h] [--wagon-mass t]
//       [--before name=m[,name=m]] [--half-mass t] [--forces-before s]
//
// The cars: --wagon from the installation at <root> (a loaded four-axle
// gondola by default), or --consist's blocks from the head of loaded (L)
// and empty (E, --empty-wagon) ones, behind a freight locomotive of this
// tool's own (--sections of --loco: an AC electric as a ВЛ80с by default,
// 96 t, 300 kN each at the start, 3260 kW; a DC one as a ВЛ10; a diesel as
// a 2ТЭ10М; --spin-up any one's time to the full notch): the keyboard
// driver's traction (MaxForce up to the power hyperbola, by the notch),
// sand below 15 km/h under traction. The settings as the game's openRTS brakes give them: the
// realistic air, the auto mode 265А-1, the brake force limit, the
// distributors' stability. The scenarios: starts, traction, coasting,
// braking, and wrong handling (wrong_*) for the largest forces. The profile: elements "length m:grade ‰" (+ rising the way the
// train goes), of one grade each as RTS's sections, so a break has no
// vertical curve. --out: per scenario <name>_joints.csv (each joint's peak
// tension and compression, when and where) and <name>_time.csv (every 0.5 s);
// --forces: <name>_forces.csv, every joint's force each 0.1 s from 10 s (--forces-before)
// before the scenario's event (for a heat map of the forces along the train).
// The swing: a joint's compression followed by tension (and the other way)
// within --swing-window s, each at least --swing-min kN, the range between
// the two (testers: the alternating load, for a coupler break model).
// Passenger coaches: P blocks in --consist ("P15", --coach, a ТВЗ
// 61-4440 by default) with the passenger cars' rubber gear of
// --passenger-gear (Р-2П or Р-5П, experimental estimates, testers
// 2026-12-12) in series with the locomotive's Ш-1-ТМ.
// From the testers' review of RZD's recommendations against coupler breaks
// (2026-12-13): release_* (a release after a 0.7 atm step, on the level, by
// a sag, by a hump: correct, or with too short a lap, too little
// overcharge, no locomotive's brake, the throttle too early, all of them),
// start_* after a stop (once the tail has let go, 30 s or 10 s after I, at
// once on the last notch), trip_* / slip_rise / drop_* (the traction lost:
// the protection, a wheel slip, the controller thrown back).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/simulation/auto_mode.hpp>
#include <openrts/simulation/train.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

using namespace openrts;
using Handle = simulation::DriverHandles::BrakeHandle;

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

// One element of the profile: its length (m) and grade (‰, + rising).
struct Element {
    double length{};
    double grade{};
};

constexpr double section_length = 50.0;

struct Profile {
    std::vector<Element> elements;
    [[nodiscard]] double length() const {
        double total = 0.0;
        for (const auto& e : elements) total += e.length;
        return total;
    }
    // The grade (‰) at `at` m from the start.
    [[nodiscard]] double grade_at(const double at) const {
        double from = 0.0;
        for (const auto& e : elements) {
            if (at < from + e.length) return e.grade;
            from += e.length;
        }
        return elements.empty() ? 0.0 : elements.back().grade;
    }
    // Where the grade changes, m.
    [[nodiscard]] std::vector<double> breaks() const {
        std::vector<double> out;
        double from = 0.0;
        for (std::size_t i = 0; i + 1 < elements.size(); ++i) {
            from += elements[i].length;
            if (elements[i].grade != elements[i + 1].grade) out.push_back(from);
        }
        return out;
    }
};

bool parse_profile(const std::string& text, Profile& out) {
    out.elements.clear();
    std::stringstream in(text);
    std::string item;
    while (std::getline(in, item, ',')) {
        const auto colon = item.find(':');
        if (colon == std::string::npos) return false;
        Element e{std::atof(item.substr(0, colon).c_str()), std::atof(item.substr(colon + 1).c_str())};
        // Whole sections of 50 m.
        e.length = std::max(section_length, std::round(e.length / section_length) * section_length);
        out.elements.push_back(e);
    }
    return !out.elements.empty();
}

// A straight track of the profile (simulation::straight_test_track with
// heights): 50 m sections, each of its element's grade.
std::unique_ptr<simulation::TrackNetwork> profile_track(const Profile& profile) {
    const std::string sections = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackSections ( 1\n"
                                 "    TrackSection ( 1 SectionSize ( 1.5 50 ) )\n)\nTrackShapes ( 0 )\n";
    std::string placements;
    int count = 0;
    double y = 0.0;
    double z = 0.0;
    char buffer[256];
    for (const auto& e : profile.elements) {
        const int n = static_cast<int>(std::round(e.length / section_length));
        // The height changes by -sin(pitch) a metre (track_geometry.hpp).
        const double pitch = -std::atan(e.grade / 1000.0);
        for (int i = 0; i < n; ++i) {
            std::snprintf(buffer, sizeof buffer, "1 0 0 0 0 1 1 00 0 0 0 %.6f %.3f %.9f 0 0 ", y, z, pitch);
            placements += buffer;
            y -= std::sin(pitch) * section_length;
            z += section_length;
            ++count;
        }
    }
    const std::string database = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 3\n"
                                 "TrackNode ( 1 TrVectorNode ( TrVectorSections ( "
        + std::to_string(count) + " " + placements
        + ") ) TrPins ( 1 1 TrPin ( 2 1 ) TrPin ( 3 1 ) ) )\n"
          "TrackNode ( 2 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 1 ) ) )\n"
          "TrackNode ( 3 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 0 ) ) )\n"
          ") TrItemTable ( 0\n) )\n";
    auto library = formats::parse_track_sections(sections);
    auto db = formats::parse_track_database(database);
    if (!library.ok() || !db.ok()) return nullptr;
    return std::make_unique<simulation::TrackNetwork>(std::move(db), std::move(library));
}

// The locomotive's section (--loco). vl80s: a four-axle section of an AC
// freight electric as a ВЛ80с's (96 t; 300 kN at the start, within the
// adhesion of the Правила тяговых расчётов' 0.36 sanded; 3260 kW, the
// hourly rating; 10 notches). vl10: a four-axle section of a 3 kV DC
// freight electric as a ВЛ10's (92 t; 307 kN at the start, the ПТР's ψк
// 0.34 for DC electrics at a stand; 2600 kW, the hourly rating; its 37
// running positions as notches). te10m: a six-axle diesel section as a
// 2ТЭ10М's (138 t; 400 kN at the start, the ПТР's ψк 0.30 at a stand;
// 1610 kW at the rims, its continuous 248 kN at 23.4 km/h; 15 notches).
struct LocomotiveKind {
    const char* name;
    const char* title;
    double mass_t, length_m, wheel_radius_m;
    int wheels, notches;
    double power_kw, force_kn, brake_kn, max_kmh;
    const char* line; // WorksOnLineVoltages' LineVoltage; nullptr a diesel
};
constexpr LocomotiveKind vl80s{"vl80s", "VL80s-like AC electric", 96.0, 16.4, 0.625, 8, 10, 3260.0, 300.0, 100.0, 110.0, "19000 29000 50 50"};
constexpr LocomotiveKind vl10{"vl10", "VL10-like DC electric", 92.0, 16.4, 0.625, 8, 37, 2600.0, 307.0, 100.0, 100.0, "2200 4000 0 0"};
constexpr LocomotiveKind te10m{"te10m", "2TE10M-like diesel", 138.0, 17.0, 0.525, 12, 15, 1610.0, 400.0, 140.0, 100.0, nullptr};
constexpr const LocomotiveKind* locomotive_kinds[] = {&vl80s, &vl10, &te10m};

// MaxReleaseRate 10 psi/s as the installed ВЛ80 and 2ТЭ10М files have it:
// the independent brake lets its cylinder out at the engine's own rate, and
// the 254 releases it fully within 13 s (Крылов, p. 114); the 0.8 here
// before took 37 s from 2 atm (testers 2026-12-13, case 8).
std::string locomotive_text(const LocomotiveKind& k) {
    std::ostringstream s;
    s << "Wagon ( coupler_run_loco\n"
         "    Type ( Engine )\n"
         "    Mass ( " << k.mass_t << "t )\n"
         "    Size ( 3.2m 5m " << k.length_m << "m )\n"
         "    WheelRadius ( " << k.wheel_radius_m << "m )\n"
         "    NumWheels ( " << k.wheels << " )\n"
         "    Coupling ( Type ( Automatic ) Spring ( Stiffness ( 1e6 2e6 ) Damping ( 1e6 2.5e6 ) Break ( 1.5e7 1.5e7 ) r0 ( 2cm 2cm ) ) )\n"
         "    Friction ( 258N/m/s 0 6mph 2.5 1.4 13N/rad/s 0 0.3rad/s 2.5 1.4 )\n"
         "    Adheasion ( 0.3 0.45 2 0 )\n"
         "    BrakeEquipmentType ( \"Triple_valve, Auxilary_reservoir, Engine_brake\" )\n"
         "    BrakeSystemType ( \"Air_single_pipe\" )\n"
         "    MaxBrakeForce ( " << k.brake_kn << "kN )\n"
         "    TripleValveRatio ( 2.5 )\n"
         "    MaxReleaseRate ( 10 )\n"
         "    MaxApplicationRate ( 8 )\n"
         "    MaxAuxilaryChargingRate ( 0.5 )\n"
         "    BrakeCylinderPressureForMaxBrakeBrakeForce ( 57 )\n"
         "    DerailBufferForce ( 730kN )\n"
         ")\n"
         "Engine ( coupler_run_loco\n"
         "    Type ( " << (k.line ? "Electric" : "Diesel") << " )\n"
         "    MaxPower ( " << k.power_kw << "kW )\n"
         "    MaxForce ( " << k.force_kn << "kN )\n"
         "    MaxVelocity ( " << k.max_kmh << "km/h )\n";
    if (k.line) s << "    WorksOnLineVoltages ( LineVoltage ( " << k.line << " ) )\n";
    s << "    AirBrakesMainResVolume ( 30 )\n"
         "    EngineControllers ( Throttle ( 0 1 0.1 0 NumNotches ( " << k.notches << " ) ) )\n"
         ")";
    return s.str();
}

struct Peak {
    double force{}; // N, signed as it was
    double time{}, speed{}, at{};
};

struct Sample {
    double time{}, speed{}, head{};
    double tension{}, compression{};
    int tension_joint = -1, compression_joint = -1;
    float pipe_head{}, pipe_tail{}, cylinder_first{}, cylinder_last{}, equalising{};
    std::uint32_t notch{};
    int handle{};
    double loco_force{};
    std::uint32_t slip{};
    double loco_resist{}, loco_brake{}, wagons_resist{}, wagons_brake{};
    float loco_cylinder{};
};

// A joint's swing from compression to tension (or back) within the swing
// window: the range between the two, when and where (at the later one).
struct Swing {
    double range = 0.0;
    double compression = 0.0, compression_time = 0.0;
    double tension = 0.0, tension_time = 0.0;
    double speed = 0.0, at = 0.0;
};

struct Run {
    const Profile& profile;
    std::unique_ptr<simulation::TrackNetwork> network;
    std::unique_ptr<simulation::Train> train;
    std::shared_ptr<simulation::DriverHandles> driver;
    double time = 0.0;
    std::size_t first_wagon = 2; // the locomotive's sections before it
    // The peaks since the scenario's event (the start, the throttle taken
    // back before the brakes, ...): what the report is about.
    double event_at = -1.0;
    // The train's length (first to last car's centre) as placed, and at the
    // event: the joints' play taken up (-) or let out (+).
    double placed_length = 0.0, event_length = 0.0;
    std::vector<Peak> tension, compression;
    std::vector<Sample> samples;
    double next_sample = 0.0;
    // The forces' extremes over the sample's 0.5 s, not the instant's.
    Sample window;
    double train_length = 0.0;
    // Brakes: when the driver's valve moved, when the first and the last
    // wagon's cylinder passed 0.3 atm after that.
    double brake_at = -1.0, first_cylinder_at = -1.0, last_cylinder_at = -1.0;
    double stopped_at = -1.0, stop_distance = 0.0, brake_head = 0.0, brake_speed = 0.0;
    // Every joint's force each 0.1 s (--forces): of the steps in that time
    // the one of the largest magnitude, signed (tension +). A row per time.
    bool record_forces = false;
    std::vector<float> force_window, forces, force_speeds;
    std::vector<double> force_times;
    double next_force = 0.0;
    // RTS's couplers (--coupler rts): a joint's force from the cars' motion
    // (Train::joint_forces, Newton), as RTS's own CF is the springs' part
    // only and stops at their full stretch. openRTS's: the draft gears'
    // force, the peak of the step's sub-steps.
    bool newton = false;
    std::vector<float> newton_forces;
    // The swings since the event, per joint: compression then tension
    // (to_tension) and tension then compression (to_compression) within
    // swing_window s. lows/highs: the window's samples kept as monotonic
    // queues, the front the window's least / largest force.
    double swing_window = 5.0;
    // Each side of a swing at least this, N: an alternation, not the slack's
    // crossing of zero.
    double swing_min = 100000.0;
    std::vector<std::deque<std::pair<double, double>>> lows, highs;
    std::vector<Swing> to_tension, to_compression;

    explicit Run(const Profile& p) : profile(p) {}

    [[nodiscard]] double head() const { return train->front_end() ? train->front_end()->offset() : 0.0; }
    [[nodiscard]] double tail() const { return head() - train_length; }
    [[nodiscard]] double middle() const { return head() - train_length * 0.5; }
    [[nodiscard]] double speed() const { return train->cars().front().velocity; }
    [[nodiscard]] double kmh() const { return speed() * 3.6; }
    // Where the joint behind car `j` is, m along the track.
    [[nodiscard]] double joint_at(const std::size_t j) const {
        const auto& cars = train->cars();
        const auto& front = cars.front();
        const auto& car = cars[j];
        return head() - (front.offset + front.definition->length * 0.5 - (car.offset - car.definition->length * 0.5));
    }

    void watch() {
        const auto& cars = train->cars();
        Sample& s = window;
        if (newton) newton_forces = train->joint_forces();
        for (std::size_t j = 0; j + 1 < cars.size(); ++j) {
            const double f = newton ? newton_forces[j] : cars[j].coupler_force;
            if (record_forces && std::abs(f) > std::abs(force_window[j])) force_window[j] = static_cast<float>(f);
            if (event_at >= 0.0) swing(j, f);
            if (event_at >= 0.0) {
                if (f > tension[j].force) tension[j] = {f, time, kmh(), joint_at(j)};
                if (f < compression[j].force) compression[j] = {f, time, kmh(), joint_at(j)};
            }
            if (f > s.tension) {
                s.tension = f;
                s.tension_joint = static_cast<int>(j);
            }
            if (f < s.compression) {
                s.compression = f;
                s.compression_joint = static_cast<int>(j);
            }
        }
        if (record_forces && time + 1e-9 >= next_force) {
            next_force += 0.1;
            force_times.push_back(time);
            force_speeds.push_back(static_cast<float>(kmh()));
            forces.insert(forces.end(), force_window.begin(), force_window.end());
            std::fill(force_window.begin(), force_window.end(), 0.0f);
        }
        if (brake_at >= 0.0) {
            if (first_cylinder_at < 0.0 && cars[first_wagon].cylinder > 0.3f) first_cylinder_at = time;
            if (last_cylinder_at < 0.0 && cars.back().cylinder > 0.3f) last_cylinder_at = time;
            if (stopped_at < 0.0 && std::abs(speed()) < 0.05) {
                stopped_at = time;
                stop_distance = head() - brake_head;
            }
        }
        if (time + 1e-9 >= next_sample) {
            next_sample += 0.5;
            s.time = time;
            s.speed = kmh();
            s.head = head();
            s.pipe_head = cars[first_wagon].pipe;
            s.pipe_tail = cars.back().pipe;
            s.cylinder_first = cars[first_wagon].cylinder;
            s.cylinder_last = cars.back().cylinder;
            s.equalising = driver->equalising;
            s.notch = driver->throttle;
            s.handle = static_cast<int>(driver->brake);
            for (std::size_t k = 0; k < cars.size(); ++k) {
                if (k < first_wagon) {
                    s.loco_force += cars[k].force;
                    s.slip |= cars[k].wheelslip << (8 * k);
                }
                (k < first_wagon ? s.loco_resist : s.wagons_resist) += cars[k].resistance;
                (k < first_wagon ? s.loco_brake : s.wagons_brake) += cars[k].brake_force;
            }
            s.loco_cylinder = cars[0].cylinder;
            samples.push_back(s);
            window = {};
        }
    }

    void swing(const std::size_t j, const double f) {
        auto& lo = lows[j];
        while (!lo.empty() && lo.back().second >= f) lo.pop_back();
        lo.emplace_back(time, f);
        while (lo.front().first < time - swing_window - 1e-9) lo.pop_front();
        auto& hi = highs[j];
        while (!hi.empty() && hi.back().second <= f) hi.pop_back();
        hi.emplace_back(time, f);
        while (hi.front().first < time - swing_window - 1e-9) hi.pop_front();
        if (f >= swing_min && lo.front().second <= -swing_min && f - lo.front().second > to_tension[j].range)
            to_tension[j] = {f - lo.front().second, -lo.front().second, lo.front().first, f, time, kmh(), joint_at(j)};
        if (f <= -swing_min && hi.front().second >= swing_min && hi.front().second - f > to_compression[j].range)
            to_compression[j] = {hi.front().second - f, -f, time, hi.front().second, hi.front().first, kmh(), joint_at(j)};
    }

    // The locomotive takes up the controller's notch no faster than idle
    // to the last in `spin_up` s (--spin-up; 0 at once): a diesel's engine
    // and generator, an electric's positions and current protection
    // (testers: 20-30 s to the protection or adhesion limit in service);
    // down at once. engine_notch: what it gives, the driver's handle left
    // as it was put.
    double spin_up = 0.0;
    double engine_notch = 0.0;
    // The traction lost without the driver (a wheel slip, the protection):
    // no notch reaches the train while set, the handle left as it is.
    bool cut = false;

    void step() {
        // The driver sands while starting.
        driver->sanding = driver->throttle > 0 && kmh() < 15.0;
        const auto handle = driver->throttle;
        if (spin_up > 0.0) {
            const double wanted = handle;
            engine_notch = wanted > engine_notch ? std::min(wanted, engine_notch + driver->notches * simulation::train_step / spin_up) : wanted;
            driver->throttle = static_cast<std::uint32_t>(std::floor(engine_notch + 1e-9));
        }
        if (cut) driver->throttle = 0;
        train->step();
        driver->throttle = handle;
        time += simulation::train_step;
        watch();
    }

    void event() {
        if (event_at >= 0.0) return;
        event_at = time;
        event_length = train->cars().front().offset - train->cars().back().offset;
    }

    void brake(const Handle handle) {
        if (brake_at < 0.0) {
            brake_at = time;
            brake_head = head();
            brake_speed = kmh();
        }
        driver->brake = handle;
    }
};

// A driver's hand on the controller: one notch a `pace` s towards keeping
// `target` km/h.
struct Governor {
    double target{};
    double pace = 1.0;
    double next = 0.0;
    void operator()(Run& r) {
        if (r.time < next) return;
        next = r.time + pace;
        auto& d = *r.driver;
        d.reverser = 1;
        const double v = r.kmh();
        if (v < target - 1.5 && d.throttle < d.notches) ++d.throttle;
        else if (v > target + 0.5 && d.throttle > 0) --d.throttle;
    }
};

// Throttle back one notch a `pace` s; true once at 0.
bool throttle_off(Run& r, double& next, const double pace = 0.5) {
    if (r.driver->throttle == 0) return true;
    if (r.time >= next) {
        --r.driver->throttle;
        next = r.time + pace;
    }
    return r.driver->throttle == 0;
}

struct Scenario {
    std::string name;
    std::string title; // Russian, for the report
    int condition = 0; // the couplers' and brakes' condition 1..10; 0: as new
    // The joints' play at the start: 1 the train bunched (its tail pushed
    // up to the braked locomotive), 0 as placed (each in the middle).
    int slack = 0;
    // One call a step (after it); false: the run is over.
    std::function<bool(Run&)> control;
};

// The release_* scenarios' speed before the step (--release-speed, km/h)
// and, if above 0, the speed at which the handle goes to I whether the
// tail has settled or not (--release-at; testers 2026-12-13: a release at
// 30-40 km/h on 100 wagons, the head under traction while the tail still
// brakes).
double release_speed = 60.0;
double release_at = 0.0;
// --before name=m[,name=m]: where the tester's cases t3-t8 begin, m before
// the first break (t3-t5 50, t6-t7 300, t8 and t8b 400), so that the release
// comes with the head past the break and the tail before it.
std::map<std::string, double> tester_before;

std::vector<Scenario> scenarios(const Profile& profile) {
    const auto breaks = profile.breaks();
    // The first sag (a fall then a rise) and hump (a rise then a fall).
    double sag = -1.0, hump = -1.0;
    {
        double from = 0.0;
        for (std::size_t i = 0; i + 1 < profile.elements.size(); ++i) {
            from += profile.elements[i].length;
            const double a = profile.elements[i].grade, b = profile.elements[i + 1].grade;
            if (sag < 0.0 && b > a) sag = from;
            if (hump < 0.0 && b < a && from > (breaks.empty() ? 0.0 : breaks.front())) hump = from;
        }
    }
    const double first_break = breaks.empty() ? profile.length() * 0.5 : breaks.front();
    const double last_break = breaks.empty() ? profile.length() * 0.5 : breaks.back();
    std::vector<Scenario> out;
    const auto gentle = [](Run& r) {
        r.event();
        r.driver->reverser = 1;
        const auto notch = static_cast<std::uint32_t>(r.time / 2.0 + 1.0);
        r.driver->throttle = std::min(notch, r.driver->notches);
        return r.time < 90.0;
    };
    const auto hard = [](Run& r) {
        r.event();
        r.driver->reverser = 1;
        r.driver->throttle = r.driver->notches;
        return r.time < 60.0;
    };
    out.push_back({"start_gentle_bunched", "Трогание сжатого поезда на площадке: по позиции каждые 2 с до последней", 0, 1, gentle});
    out.push_back({"start_hard_bunched", "Трогание сжатого поезда на площадке сразу последней позицией", 0, 1, hard});
    out.push_back({"start_hard_placed", "Трогание сразу последней позицией, зазоры сцепок посередине (как поставлен)", 0, 0, hard});
    out.push_back({"traction_60", "Тяга через весь профиль, держа 60 км/ч (позиции по одной в секунду; пики — от первого перелома)", 0, 0,
                   [gov = Governor{60.0}, first_break, last_break](Run& r) mutable {
                       if (r.head() >= first_break - 100.0) r.event();
                       gov(r);
                       return r.tail() < last_break + 100.0 && r.time < 1500.0;
                   }});
    out.push_back({"coast", "Разгон до 60 км/ч, перед первым переломом тяга снята, выбег через весь профиль", 0, 0,
                   [gov = Governor{60.0}, first_break, last_break, off = false, next = 0.0](Run& r) mutable {
                       if (!off && r.head() >= first_break - 100.0) off = true;
                       // The peaks from the throttle at 0.
                       if (off && throttle_off(r, next)) r.event();
                       if (!off) gov(r);
                       return r.tail() < last_break + 100.0 && r.time < 1500.0 && !(off && r.kmh() < 3.0);
                   }});
    const auto braking = [&](const std::string& name, const std::string& title, const double where, const int condition,
                             std::function<void(Run&, double since)> brakes, const bool to_stop) {
        out.push_back({name, title, condition, 0,
                       [gov = Governor{60.0}, where, brakes, to_stop, armed = false, next = 0.0, since = -1.0](Run& r) mutable {
                           if (!armed && r.middle() >= where) {
                               armed = true;
                               r.event();
                           }
                           if (!armed) {
                               gov(r);
                               return r.time < 1500.0;
                           }
                           if (since < 0.0) {
                               // Throttle back first, then the brakes 3 s on.
                               if (!throttle_off(r, next)) return true;
                               since = r.time + 3.0;
                           }
                           if (r.time >= since) brakes(r, r.time - since);
                           if (to_stop) return !(r.stopped_at >= 0.0 && r.time > r.stopped_at + 10.0) && r.time < 1500.0;
                           return r.time < since + 150.0;
                       }});
    };
    // A service step of 0.6 atm in the УР, held while the speed falls 20
    // km/h (at most 60 s), then the release: I for 4 s, then II.
    const auto step_and_release = [released = -1.0, from_speed = -1.0](Run& r, const double since) mutable {
        auto& d = *r.driver;
        if (from_speed < 0.0) from_speed = r.kmh();
        if (released < 0.0) {
            if (d.equalising > d.charging_pressure - 0.6f) r.brake(Handle::service);
            else d.brake = Handle::lap_feed;
            if (since > 3.0 && (r.kmh() < from_speed - 20.0 || since > 60.0)) {
                released = since;
                d.brake = Handle::charge;
            }
        } else if (since > released + 4.0) {
            d.brake = Handle::running;
        }
    };
    const auto full_service = [](Run& r, double) {
        auto& d = *r.driver;
        if (d.equalising > d.charging_pressure - 1.5f && d.brake != Handle::lap_feed) r.brake(Handle::service);
        else d.brake = Handle::lap_feed;
    };
    const auto emergency = [](Run& r, double) { r.brake(Handle::emergency); };
    if (sag > 0.0) {
        braking("step_release_sag", "Ступень 0,6 атм, когда середина поезда в яме; через 20 км/ч отпуск (I 4 с, затем II)", sag, 0,
                step_and_release, false);
        braking("full_service_sag", "Полное служебное (разрядка УР на 1,5 атм), середина поезда в яме, до остановки", sag, 0,
                full_service, true);
        braking("emergency_sag", "Экстренное, середина поезда в яме, до остановки", sag, 0, emergency, true);
        braking("emergency_sag_worn", "Экстренное в яме, сцепки изношены (состояние 1: зазоры 20–25 мм)", sag, 1, emergency, true);
    }
    if (hump > 0.0) {
        braking("emergency_hump", "Экстренное, середина поезда на горбе, до остановки", hump, 0, emergency, true);
        braking("full_service_hump", "Полное служебное, середина поезда на горбе, до остановки", hump, 0, full_service, true);
    }
    out.push_back({"loco_brake", "Разгон до 40 км/ч на площадке, тяга снята, кран вспомогательного тормоза 4 атм, 60 с", 0, 0,
                   [gov = Governor{40.0}, first_break, armed = false, next = 0.0](Run& r) mutable {
                       if (!armed && (r.kmh() >= 40.0 || r.head() > first_break - 200.0)) armed = true;
                       if (!armed) {
                           gov(r);
                           return r.time < 1500.0;
                       }
                       // The throttle back first; the peaks from the brake on.
                       if (!throttle_off(r, next)) return true;
                       if (r.event_at < 0.0) {
                           r.event();
                           r.brake_at = r.time;
                           r.brake_head = r.head();
                           r.brake_speed = r.kmh();
                       }
                       r.driver->independent = 4.0f;
                       return r.time < r.event_at + 60.0;
                   }});
    // Wrong handling (testers 2026-12-12: the largest force a coupler may see
    // for a break model).
    // The throttle opened before the tail has let go, across a hump: the
    // head released on the fall, the tail still braked on the rise. Moving:
    // a 1.0 atm step for 15 s from 40 km/h; stopped: a full service to a
    // stand with the middle near the crest. Then I for 5 s and II, and at
    // once a notch each 0.3 s up to the last.
    const auto release_traction = [&](const std::string& name, const std::string& title, const bool stop) {
        const double where = hump - (stop ? 300.0 : 100.0);
        out.push_back({name, title, 0, 0,
                       [gov = Governor{stop ? 30.0 : 40.0}, where, stop, phase = 0, next = 0.0, mark = 0.0](Run& r) mutable {
                           auto& d = *r.driver;
                           if (phase == 0) {
                               if (r.middle() < where) {
                                   gov(r);
                                   return r.time < 1500.0;
                               }
                               phase = 1;
                               r.event();
                           }
                           if (phase == 1) {
                               if (!throttle_off(r, next)) return true;
                               phase = 2;
                           }
                           if (phase == 2) {
                               if (d.equalising > d.charging_pressure - (stop ? 1.5f : 1.0f) && d.brake != Handle::lap_feed)
                                   r.brake(Handle::service);
                               else
                                   d.brake = Handle::lap_feed;
                               const bool done = stop ? r.stopped_at >= 0.0 && r.time > r.stopped_at + 5.0 : r.time > r.brake_at + 15.0;
                               if (done) {
                                   phase = 3;
                                   mark = r.time;
                                   next = r.time;
                                   d.brake = Handle::charge;
                               }
                               return r.time < 1500.0;
                           }
                           if (r.time > mark + 5.0) d.brake = Handle::running;
                           d.reverser = 1;
                           if (r.time >= next && d.throttle < d.notches) {
                               ++d.throttle;
                               next = r.time + 0.3;
                           }
                           return r.time < mark + 120.0;
                       }});
    };
    // Up to a hump held bunched on the locomotive's brake (the throttle off,
    // 4 atm from the head 150 m before the crest), let go once the head
    // and a third of the train are over and going down; with `traction`
    // the throttle opened at once as well.
    const auto over_hump = [&](const std::string& name, const std::string& title, const bool traction) {
        out.push_back({name, title, 0, 0,
                       [gov = Governor{50.0}, hump, traction, phase = 0, next = 0.0, mark = 0.0](Run& r) mutable {
                           auto& d = *r.driver;
                           if (phase == 0) {
                               if (r.head() < hump - 150.0) {
                                   gov(r);
                                   return r.time < 1500.0;
                               }
                               phase = 1;
                           }
                           if (phase == 1) {
                               if (!throttle_off(r, next)) return true;
                               d.independent = 4.0f;
                               r.event();
                               phase = 2;
                           }
                           if (phase == 2) {
                               if (r.head() < hump + r.train_length / 3.0 && r.kmh() > 5.0) return r.time < 1500.0;
                               d.independent = 0.0f;
                               phase = 3;
                               mark = r.time;
                               next = r.time;
                           }
                           if (traction) {
                               d.reverser = 1;
                               if (r.time >= next && d.throttle < d.notches) {
                                   ++d.throttle;
                                   next = r.time + 0.3;
                               }
                           }
                           return r.time < mark + 90.0;
                       }});
    };
    // Coasting into a sag (the train bunched there), the throttle thrown to
    // the last notch at once with the middle at the bottom.
    const auto jerk = [&](const std::string& name, const std::string& title) {
        out.push_back({name, title, 0, 0,
                       [gov = Governor{60.0}, first_break, sag, off = false, thrown = false, next = 0.0, mark = 0.0](Run& r) mutable {
                           auto& d = *r.driver;
                           if (!off && r.head() >= first_break - 100.0) off = true;
                           if (!off) {
                               gov(r);
                               return r.time < 1500.0;
                           }
                           if (!thrown) {
                               throttle_off(r, next);
                               if (r.middle() < sag || d.throttle != 0) return r.time < 1500.0;
                               thrown = true;
                               mark = r.time;
                               r.event();
                               d.reverser = 1;
                               d.throttle = d.notches;
                           }
                           return r.time < mark + 60.0;
                       }});
    };
    if (hump > 0.0) {
        release_traction("wrong_release_traction_hump", "Ошибка: на горбе ступень 1,0 атм с 40 км/ч, отпуск и сразу тяга до полной, хвост ещё на тормозах",
                         false);
        release_traction("wrong_release_traction_hump_stop",
                         "Ошибка: остановка полным служебным на горбе, отпуск и сразу тяга до полной, хвост ещё на тормозах", true);
        over_hump("wrong_loco_brake_over_hump", "Ошибка: в гору сжат вспомогательным тормозом, голова и треть поезда за горбом — отпуск", false);
        over_hump("wrong_loco_brake_over_hump_traction",
                  "Ошибка: в гору сжат вспомогательным тормозом, за горбом отпуск и сразу тяга до полной", true);
    }
    if (sag > 0.0) jerk("wrong_jerk_sag", "Ошибка: выбег в яму, в яме сразу полная тяга (рывок)");

    // From the testers' review of RZD's recommendations against coupler
    // breaks (2026-12-13): the release after a braking (about 70 % of the
    // breaks there), the start before the tail has let go (about 25 %), the
    // traction's jumps. Correct handling, and one fault at a time.
    //
    // A release after a 0.7 atm step from 60 km/h, the brakes applied with
    // the middle at `at`. Correct: IV until the last wagon's cylinder has
    // stopped rising (less than 0.01 atm more in 2 s) and 5 s on; I until the УР
    // is 0.6 atm over the charging pressure, then II; the locomotive's
    // brake at 1.5 atm from the release until the last wagon's cylinder is
    // under 0.4 atm; the throttle back towards 60 km/h (a notch each 2 s)
    // once the last wagon's cylinder is under 0.1 atm. The faults: IV for
    // 3 s only (short_lap), I for 1 s only (low_overcharge), no
    // locomotive's brake (no_loco), the throttle as soon as the handle is
    // in II (early_traction). The peaks from the brakes on, 120 s after the
    // release.
    struct ReleaseFaults {
        bool short_lap = false, low_overcharge = false, no_loco = false, early_traction = false;
    };
    const auto release_after_step = [&](const std::string& name, const std::string& title, const double at, const ReleaseFaults f) {
        out.push_back({name, title, 0, 0,
                       [gov = Governor{release_speed}, again = Governor{release_speed, 2.0}, at, f, phase = 0, next = 0.0, mark = 0.0, was = 0.0f, check = 0.0,
                        settled = -1.0](Run& r) mutable {
                           auto& d = *r.driver;
                           const float last = r.train->cars().back().cylinder;
                           if (phase == 0) {
                               if (r.middle() < at) {
                                   gov(r);
                                   return r.time < 1500.0;
                               }
                               phase = 1;
                               r.event();
                           }
                           if (phase == 1) {
                               if (!throttle_off(r, next)) return true;
                               phase = 2;
                               mark = r.time + 3.0;
                           }
                           if (phase == 2) {
                               if (r.time < mark) return true;
                               if (d.brake != Handle::lap_feed && d.equalising > d.charging_pressure - 0.7f) {
                                   r.brake(Handle::service);
                                   return true;
                               }
                               d.brake = Handle::lap_feed;
                               phase = 3;
                               mark = r.time;
                               was = last;
                               check = r.time + 2.0;
                           }
                           if (phase == 3) {
                               // Settled: less than 0.01 atm more in 2 s.
                               if (settled < 0.0 && r.time >= check) {
                                   if (last > 0.3f && last - was < 0.01f) settled = r.time;
                                   was = last;
                                   check = r.time + 2.0;
                               }
                               const bool ready = f.short_lap ? r.time >= mark + 3.0
                                                  : release_at > 0.0 ? r.kmh() <= release_at
                                                                     : settled >= 0.0 && r.time >= settled + 5.0;
                               if (!ready && r.time < mark + 120.0) return true;
                               phase = 4;
                               mark = r.time;
                               d.brake = Handle::charge;
                               if (!f.no_loco) d.independent = 1.5f;
                           }
                           if (phase == 4) {
                               const bool enough = f.low_overcharge ? r.time >= mark + 1.0 : d.equalising >= d.charging_pressure + 0.6f;
                               if (enough || r.time >= mark + 15.0) {
                                   d.brake = Handle::running;
                                   phase = 5;
                               }
                           }
                           if (phase == 5 && d.independent > 0.0f && last < 0.4f) d.independent = 0.0f;
                           if (phase == 5 && (f.early_traction || last < 0.1f)) {
                               phase = 6;
                               d.independent = 0.0f;
                           }
                           if (phase == 6) again(r);
                           return r.time < mark + 120.0;
                       }});
    };
    const auto release_set = [&](const std::string& where_name, const std::string& where_title, const double at) {
        release_after_step("release_ok_" + where_name, "Отпуск после ступени 0,7 атм с 60 км/ч, " + where_title +
                               ": правильно (IV до конца наполнения ТЦ хвоста, I до завышения УР на 0,6 атм, вспомогательный 1,5 атм до отпуска "
                               "хвоста, тяга после отпуска хвоста)",
                           at, {});
        release_after_step("release_short_lap_" + where_name, "Отпуск после ступени, " + where_title + ": ошибка — в IV только 3 с, хвост ещё тормозится",
                           at, {true, false, false, false});
        release_after_step("release_low_overcharge_" + where_name, "Отпуск после ступени, " + where_title + ": ошибка — I только 1 с, мало завышение УР",
                           at, {false, true, false, false});
        release_after_step("release_no_loco_brake_" + where_name, "Отпуск после ступени, " + where_title + ": ошибка — без вспомогательного тормоза",
                           at, {false, false, true, false});
        release_after_step("release_early_traction_" + where_name,
                           "Отпуск после ступени, " + where_title + ": ошибка — тяга сразу после перевода во II, хвост ещё не отпустил", at,
                           {false, false, false, true});
        release_after_step("release_all_faults_" + where_name, "Отпуск после ступени, " + where_title + ": все четыре ошибки сразу", at,
                           {true, true, true, true});
    };
    release_set("level", "площадка", first_break - 1300.0);
    if (sag > 0.0) release_set("sag", "середина поезда подходит к яме", sag - 500.0);
    if (hump > 0.0) release_set("hump", "середина поезда подходит к горбу", hump - 500.0);

    // A stop from 30 km/h on a 1.0 atm step with the middle from `at`, 20 s
    // standing, the release (I to 0.6 atm over the charging pressure, then
    // II); the start `wait` s after the handle went to I (< 0: once the last
    // wagon's cylinder is under 0.1 atm, and 5 s on; at most 300 s): a notch
    // each 2 s or (`thrown`) the last at once. The peaks from the release on.
    const auto start_after_stop = [&](const std::string& name, const std::string& title, const double at, const double wait,
                                      const bool thrown) {
        out.push_back({name, title, 0, 0,
                       [gov = Governor{30.0}, at, wait, thrown, phase = 0, next = 0.0, mark = 0.0, go = 0.0](Run& r) mutable {
                           auto& d = *r.driver;
                           const float last = r.train->cars().back().cylinder;
                           if (phase == 0) {
                               if (r.middle() < at) {
                                   gov(r);
                                   return r.time < 1500.0;
                               }
                               phase = 1;
                           }
                           if (phase == 1) {
                               if (!throttle_off(r, next)) return true;
                               phase = 2;
                           }
                           if (phase == 2) {
                               if (d.brake != Handle::lap_feed && d.equalising > d.charging_pressure - 1.0f)
                                   r.brake(Handle::service);
                               else
                                   d.brake = Handle::lap_feed;
                               if (!(r.stopped_at >= 0.0 && r.time > r.stopped_at + 20.0)) return r.time < 1500.0;
                               phase = 3;
                               mark = r.time;
                               r.event();
                               d.brake = Handle::charge;
                           }
                           if (d.brake == Handle::charge && (d.equalising >= d.charging_pressure + 0.6f || r.time >= mark + 15.0))
                               d.brake = Handle::running;
                           if (phase == 3) {
                               bool ready = false;
                               if (wait < 0.0) {
                                   if (go <= 0.0 && last < 0.1f) go = r.time;
                                   ready = (go > 0.0 && r.time >= go + 5.0) || r.time >= mark + 300.0;
                               } else {
                                   ready = r.time >= mark + wait;
                               }
                               if (!ready) return true;
                               phase = 4;
                               go = r.time;
                               next = r.time;
                           }
                           d.reverser = 1;
                           if (thrown) {
                               d.throttle = d.notches;
                           } else if (r.time >= next && d.throttle < d.notches) {
                               ++d.throttle;
                               next = r.time + 2.0;
                           }
                           return r.time < go + 90.0;
                       }});
    };
    const auto start_set = [&](const std::string& where_name, const std::string& where_title, const double at) {
        start_after_stop("start_after_release_" + where_name, "Трогание после остановки ступенью 1,0 атм, " + where_title +
                             ": правильно — после полного отпуска хвоста (ТЦ последнего меньше 0,1 атм), по позиции каждые 2 с",
                         at, -1.0, false);
        start_after_stop("start_wait30_" + where_name, "Трогание после остановки, " + where_title + ": ошибка — через 30 с после I, по позиции каждые 2 с",
                         at, 30.0, false);
        start_after_stop("start_wait10_" + where_name, "Трогание после остановки, " + where_title + ": ошибка — через 10 с после I, по позиции каждые 2 с",
                         at, 10.0, false);
        start_after_stop("start_at_once_thrown_" + where_name,
                         "Трогание после остановки, " + where_title + ": ошибка — сразу после перевода в I, контроллер сразу на последнюю позицию", at,
                         0.0, true);
    };
    start_set("level", "площадка", first_break - 1300.0);
    if (sag > 0.0) start_set("sag", "середина поезда в яме", sag - 250.0);
    if (hump > 0.0) start_set("hump", "середина поезда на горбе", hump - 300.0);

    // The traction lost without the driver under the throttle holding 60
    // km/h: `cuts` times for `off` s each `every` s from the middle at `at`;
    // with `renotch` it comes back from idle (the protection: the positions
    // taken again, at the --spin-up pace), else at once (a slip).
    const auto traction_cut = [&](const std::string& name, const std::string& title, const double at, const int cuts, const double off,
                                  const double every, const bool renotch) {
        out.push_back({name, title, 0, 0, [gov = Governor{60.0}, at, cuts, off, every, renotch, mark = -1.0](Run& r) mutable {
                           gov(r);
                           if (mark < 0.0) {
                               if (r.middle() < at) return r.time < 1500.0;
                               mark = r.time;
                               r.event();
                           }
                           const double since = r.time - mark;
                           const int k = static_cast<int>(since / every);
                           const bool cut = k < cuts && since - k * every < off;
                           if (r.cut && !cut && renotch) r.engine_notch = 0.0;
                           r.cut = cut;
                           return since < (cuts - 1) * every + off + 60.0;
                       }});
    };
    // The throttle thrown back to 0 at once under traction holding 60 km/h
    // with the middle at `at`, then coasting.
    const auto throttle_drop = [&](const std::string& name, const std::string& title, const double at) {
        out.push_back({name, title, 0, 0, [gov = Governor{60.0}, at, mark = -1.0](Run& r) mutable {
                           if (mark < 0.0) {
                               if (r.middle() < at) {
                                   gov(r);
                                   return r.time < 1500.0;
                               }
                               mark = r.time;
                               r.event();
                               r.driver->throttle = 0;
                           }
                           return r.time < mark + 60.0;
                       }});
    };
    if (sag > 0.0) {
        traction_cut("trip_sag", "Срабатывание защиты под тягой (60 км/ч), середина поезда в яме: тяги нет 5 с, потом набор заново", sag, 1, 5.0,
                     10.0, true);
        traction_cut("slip_rise", "Боксование на подъёме из ямы: три раза тяга пропадает на 1 с и сразу возвращается, через 3 с", sag + 300.0, 3,
                     1.0, 3.0, false);
        throttle_drop("drop_sag", "Резкий сброс контроллера до нуля под тягой, середина поезда в яме, дальше выбег", sag);
    }
    if (hump > 0.0) {
        traction_cut("trip_hump", "Срабатывание защиты под тягой (60 км/ч), середина поезда на горбе: тяги нет 5 с, потом набор заново", hump, 1,
                     5.0, 10.0, true);
        throttle_drop("drop_hump", "Резкий сброс контроллера до нуля под тягой, середина поезда на горбе, дальше выбег", hump);
    }
    // The brakes tester's cases (testers 2026-12-13), for a profile of a
    // level then a fall ("6000:0,8000:-5"): starts at a notch each 5 s or
    // 1 s (as placed and bunched); releases after a step with the head past
    // the first break and the tail still on the level, the handle in IV
    // until 5 s after the exhaust ends (testers) (t3: a 0.85 step, I to
    // 0.65 over the charging pressure, the locomotive's brake at 2 atm (let off over 10 s) for
    // 30 s, the throttle 30 s after that at a notch each 5 s; t4: a 0.75
    // step released by II alone, no throttle; t5: t4 with the throttle at a
    // notch each 1 s at once in II; t6: t3's release below 20 km/h, no
    // throttle; t7: t6 with the throttle at a notch each 1 s at once in II;
    // t3-t5 from 80 km/h, the step 50 m before the break, so that the
    // release comes under way; t6-t7 from 60 km/h, 300 m before);
    // t8: coasting from the level onto the fall bunched by the locomotive's
    // brake at 2 atm, released once half the train is on the fall. The
    // event: the handle to I or II (t8: the locomotive's brake released),
    // the forces recorded from 10 s before it.
    const auto start_at = [&](const std::string& name, const std::string& title, const double pace, const int slack) {
        out.push_back({name, title, 0, slack, [pace](Run& r) {
                           r.event();
                           r.driver->reverser = 1;
                           const auto notch = static_cast<std::uint32_t>(r.time / pace + 1.0);
                           r.driver->throttle = std::min(notch, r.driver->notches);
                           return r.time < r.driver->notches * pace + 90.0;
                       }});
    };
    start_at("t1_start_5s_placed", "Случай 1: трогание, по позиции каждые 5 с (зазоры посередине)", 5.0, 0);
    start_at("t1_start_5s_bunched", "Случай 1: трогание сжатого поезда, по позиции каждые 5 с", 5.0, 1);
    start_at("t2_start_1s_placed", "Случай 2: трогание, по позиции каждую 1 с (зазоры посередине)", 1.0, 0);
    start_at("t2_start_1s_bunched", "Случай 2: трогание сжатого поезда, по позиции каждую 1 с", 1.0, 1);
    // Their break: the crest of the first hump if the profile has one
    // (a level, a rise, then a fall: head on the fall, tail on the rise),
    // else the first break. The throttle after a release notches up to
    // the last notch at its pace (its target above any speed here).
    const double tester_break = hump > 0.0 ? hump : first_break;
    struct TesterRelease {
        float step = 0.75f;          // atm off the equalising reservoir
        double approach = 80.0;      // km/h before the step
        double before = 50.0;        // m before the first break: the step when the head is here
        bool overcharge = false;     // I to 0.65 over the charging pressure, else II at once
        float aux = 0.0f;            // the locomotive's brake at the release, atm, for aux_s
        double aux_s = 30.0;
        double hold = 5.0;           // s in IV after the exhaust ends
        double aux_ramp = 10.0;      // s the locomotive's brake is let off over, smoothly (testers 2026-12-13)
        double below = 0.0;          // the release once under this speed too, km/h
        double traction_after = -1;  // s after the release (t3: after the locomotive's brake), < 0 none
        double pace = 5.0;           // s a notch
    };
    const auto tester_release = [&](const std::string& name, const std::string& title, const TesterRelease c) {
        const auto given = tester_before.find(name);
        const double before = given != tester_before.end() ? given->second : c.before;
        out.push_back({name, title, 0, 0,
                       [gov = Governor{c.approach}, c, before, first_break = tester_break, phase = 0, next = 0.0, mark = 0.0, was = 0.0f, check = 0.0,
                        settled = -1.0, released = -1.0, traction = Governor{100.0}](Run& r) mutable {
                           auto& d = *r.driver;
                           if (phase == 0) {
                               if (r.head() < first_break - before) {
                                   gov(r);
                                   return r.time < 2000.0;
                               }
                               phase = 1;
                           }
                           if (phase == 1) {
                               if (!throttle_off(r, next)) return true;
                               phase = 2;
                               mark = r.time + 3.0;
                           }
                           if (phase == 2) {
                               if (r.time < mark) return true;
                               if (d.brake != Handle::lap_feed && d.equalising > d.charging_pressure - c.step) {
                                   r.brake(Handle::service);
                                   return true;
                               }
                               d.brake = Handle::lap_feed;
                               phase = 3;
                               was = r.train->cars().front().pipe;
                               check = r.time + 0.5;
                               mark = r.time;
                           }
                           if (phase == 3) {
                               // The exhaust ends once the pipe at the head
                               // stops falling (under 0.01 atm in 0.5 s).
                               const float pipe = r.train->cars().front().pipe;
                               if (settled < 0.0 && r.time >= check) {
                                   if (was - pipe < 0.01f) settled = r.time;
                                   was = pipe;
                                   check = r.time + 0.5;
                               }
                               const bool ready = settled >= 0.0 && r.time >= settled + c.hold && (c.below <= 0.0 || r.kmh() <= c.below);
                               if (!ready && r.time < mark + 300.0) return true;
                               phase = 4;
                               released = r.time;
                               r.event();
                               d.brake = c.overcharge ? Handle::charge : Handle::running;
                               if (c.aux > 0.0f) d.independent = c.aux;
                           }
                           if (phase >= 4) {
                               if (d.brake == Handle::charge &&
                                   (d.equalising >= d.charging_pressure + 0.65f || r.time >= released + 15.0))
                                   d.brake = Handle::running;
                               if (c.aux > 0.0f && r.time >= released + c.aux_s) {
                                   const double off = (r.time - released - c.aux_s) / (std::max)(c.aux_ramp, 0.1);
                                   d.independent = static_cast<float>(c.aux * (std::max)(0.0, 1.0 - off));
                               }
                               // t3: the throttle that long after the locomotive's brake is off.
                               const double from =
                                   released + (c.aux > 0.0f && c.traction_after > 0.0 ? c.aux_s + c.aux_ramp : 0.0) + c.traction_after;
                               if (c.traction_after >= 0.0 && r.time >= from && d.brake == Handle::running) {
                                   traction.pace = c.pace;
                                   traction(r);
                               }
                           }
                           return r.time < released + 150.0 || released < 0.0;
                       }});
    };
    tester_release("t3_release_overcharge_aux", "Случай 3: ступень 0,85, голова на спуске, хвост на площадке; I до +0,65, вспомогательный 2 атм 30 с, "
                   "тяга ещё через 30 с, по позиции каждые 5 с",
                   {.step = 0.85f, .overcharge = true, .aux = 2.0f, .traction_after = 30.0, .pace = 5.0});
    tester_release("t4_release_ii", "Случай 4: ступень 0,75, голова на спуске, хвост на площадке; отпуск II без завышения, без вспомогательного, без тяги",
                   {.step = 0.75f});
    tester_release("t5_release_ii_traction", "Случай 5: как 4, тяга сразу после отпуска, по позиции каждую 1 с",
                   {.step = 0.75f, .traction_after = 0.0, .pace = 1.0});
    tester_release("t6_release_slow", "Случай 6: отпуск ниже 20 км/ч: ступень 0,75, I до +0,65, вспомогательный 2 атм 30 с, без тяги",
                   {.step = 0.75f, .approach = 60.0, .before = 300.0, .overcharge = true, .aux = 2.0f, .below = 18.0});
    tester_release("t7_release_slow_traction", "Случай 7: как 6, тяга сразу после отпуска, по позиции каждую 1 с",
                   {.step = 0.75f, .approach = 60.0, .before = 300.0, .overcharge = true, .aux = 2.0f, .below = 18.0, .traction_after = 0.0, .pace = 1.0});
    // t9 (testers 2026-12-13): 30 s on the brakes, then a sharp release (I
    // to 0.65 over) with the throttle at once, a notch a second, no
    // locomotive's brake.
    tester_release("t9_long_brake_traction", "Случай 9: ступень 0,75, 30 с на тормозах, резкий отпуск I до +0,65 и сразу тяга, по позиции каждую 1 с",
                   {.step = 0.75f, .before = 350.0, .overcharge = true, .hold = 30.0, .traction_after = 0.0, .pace = 1.0});
    // t8b: the same released with the head 200 m on the fall, the whole
    // train still bunched (t8 releases it once its middle is there).
    const auto aux_fall = [&](const std::string& name, const std::string& title, const double head_past) {
        const auto given = tester_before.find(name);
        const double before = given != tester_before.end() ? given->second : 400.0;
        out.push_back({name, title, 0, 0, [gov = Governor{50.0}, first_break = tester_break, before, head_past, phase = 0, next = 0.0, mark = 0.0](Run& r) mutable {
                           auto& d = *r.driver;
                           if (phase == 0) {
                               if (r.head() < first_break - before) {
                                   gov(r);
                                   return r.time < 2000.0;
                               }
                               phase = 1;
                           }
                           if (phase == 1) {
                               if (!throttle_off(r, next)) return true;
                               d.independent = 2.0f;
                               phase = 2;
                           }
                           if (phase == 2) {
                               if (head_past < 0.0 ? r.middle() < first_break : r.head() < first_break + head_past) return r.time < 2000.0;
                               d.independent = 0.0f;
                               r.event();
                               mark = r.time;
                               phase = 3;
                           }
                           return r.time < mark + 120.0;
                       }});
    };
    aux_fall("t8_aux_bunched_fall", "Случай 8: выбег с площадки на спуск, поезд сжат вспомогательным 2 атм; отпущен, когда половина поезда на спуске", -1.0);
    aux_fall("t8b_aux_bunched_head", "Случай 8б: как 8, но отпущен, когда голова в 200 м на спуске, а весь поезд ещё сжат", 200.0);
    return out;
}

std::string kn(const double newtons) {
    char b[32];
    std::snprintf(b, sizeof b, "%.0f", newtons / 1000.0);
    return b;
}

} // namespace

int main(int raw_argc, char** raw_argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const auto args = utf8_arguments(raw_argc, raw_argv);
    if (args.size() < 2) {
        std::cerr << "usage: openrts-coupler-run <root> [--wagon folder/name] [--cars N] [--profile \"len:grade,...\"]\n"
                     "       [--consist \"E30,L30\"] [--empty-wagon folder/name] [--sections 1..4]\n"
                     "       [--condition 1..10] [--scenario name[,name]|all] [--out folder] [--forces name[,name]|all]\n"
                     "       [--swing-window seconds] [--swing-min kN] [--coupler openrts|rts]\n"
                     "       [--coach folder/name] [--passenger-gear r2p|r5p] [--loco vl80s|vl10|te10m] [--spin-up seconds]\n"
                     "       [--release-speed km/h] [--release-at km/h] [--wagon-mass t]\n"
                     "       [--before name=m[,name=m]] [--half-mass t] [--forces-before s]\n";
        return 2;
    }
    const std::filesystem::path root = core::utf8_path(args[1]);
    std::string wagon_folder = "tsrFr_Gondola", wagon_name = "mdd_Gondola-0001f_01";
    double wagon_mass = 0.0; // --wagon-mass t: the loaded wagon's mass instead of its file's
    double half_mass = 0.0;  // --half-mass t: an H wagon's mass (else half its load)
    double forces_before = 10.0; // --forces-before s: how long before the event <name>_forces.csv begins
    std::string empty_folder = "tsrFr_Gondola", empty_name = "mdd_Gondola-0001e";
    std::string coach_folder = "mdd_Pass_TVZ", coach_name = "mdd_TVZ_61-4440";
    auto passenger_gear = formats::DraftGear::r2p;
    std::size_t wagons = 60;
    // The wagons in blocks from the head: L loaded (--wagon), E empty
    // (--empty-wagon), "E20,L40"; empty: --cars loaded ones.
    std::string consist_text;
    std::size_t sections = 2;
    std::string profile_text = "4000:0,1500:-6,1500:6,1500:-6,6000:0";
    std::string wanted = "all";
    // The scenarios whose every joint's force in time goes to
    // <name>_forces.csv (from 10 s before the event): "all" or names.
    std::string forces_wanted;
    double swing_window = 5.0, swing_min = 100.0;
    auto coupler = simulation::CouplerModel::openrts;
    std::filesystem::path out;
    int condition = 0;
    const LocomotiveKind* loco = &vl80s;
    double spin_up = 0.0;
    for (std::size_t i = 2; i < args.size(); ++i) {
        const auto& a = args[i];
        const bool more = i + 1 < args.size();
        if ((a == "--wagon" || a == "--empty-wagon" || a == "--coach") && more) {
            const auto v = args[++i];
            const auto slash = v.find_first_of("/\\");
            if (slash == std::string::npos) {
                std::cerr << a << " folder/name\n";
                return 2;
            }
            (a == "--wagon" ? wagon_folder : a == "--coach" ? coach_folder : empty_folder) = v.substr(0, slash);
            (a == "--wagon" ? wagon_name : a == "--coach" ? coach_name : empty_name) = v.substr(slash + 1);
        } else if (a == "--passenger-gear" && more) {
            const auto gear = formats::draft_gear_from(args[++i]);
            if (!gear || (*gear != formats::DraftGear::r2p && *gear != formats::DraftGear::r5p)) {
                std::cerr << "--passenger-gear r2p|r5p\n";
                return 2;
            }
            passenger_gear = *gear;
        } else if (a == "--consist" && more) {
            consist_text = args[++i];
        } else if (a == "--sections" && more) {
            sections = static_cast<std::size_t>(std::clamp(std::atoi(args[++i].c_str()), 1, 4));
        } else if (a == "--cars" && more) {
            wagons = static_cast<std::size_t>(std::max(1, std::atoi(args[++i].c_str())));
        } else if (a == "--profile" && more) {
            profile_text = args[++i];
        } else if (a == "--coupler" && more) {
            const auto v = args[++i];
            if (v != "rts" && v != "openrts") {
                std::cerr << "--coupler rts|openrts\n";
                return 2;
            }
            coupler = v == "rts" ? simulation::CouplerModel::rts : simulation::CouplerModel::openrts;
        } else if (a == "--swing-min" && more) {
            swing_min = std::clamp(std::atof(args[++i].c_str()), 0.0, 5000.0);
        } else if (a == "--swing-window" && more) {
            swing_window = std::clamp(std::atof(args[++i].c_str()), 0.1, 60.0);
        } else if (a == "--forces" && more) {
            forces_wanted = args[++i];
        } else if (a == "--forces-before" && more) {
            forces_before = std::clamp(std::atof(args[++i].c_str()), 0.0, 600.0);
        } else if (a == "--scenario" && more) {
            wanted = args[++i];
        } else if (a == "--loco" && more) {
            const auto v = args[++i];
            const auto kind = std::find_if(std::begin(locomotive_kinds), std::end(locomotive_kinds),
                                           [&](const LocomotiveKind* k) { return v == k->name; });
            if (kind == std::end(locomotive_kinds)) {
                std::cerr << "--loco vl80s|vl10|te10m\n";
                return 2;
            }
            loco = *kind;
        } else if (a == "--before" && more) {
            std::stringstream list(args[++i]);
            std::string one;
            while (std::getline(list, one, ',')) {
                const auto eq = one.find('=');
                if (eq == std::string::npos) {
                    std::cerr << "--before: name=m[,name=m]\n";
                    return 2;
                }
                tester_before[one.substr(0, eq)] = std::atof(one.c_str() + eq + 1);
            }
        } else if (a == "--half-mass" && more) {
            half_mass = std::clamp(std::atof(args[++i].c_str()), 10.0, 200.0);
        } else if (a == "--wagon-mass" && more) {
            wagon_mass = std::clamp(std::atof(args[++i].c_str()), 10.0, 200.0);
        } else if (a == "--release-speed" && more) {
            release_speed = std::clamp(std::atof(args[++i].c_str()), 10.0, 120.0);
        } else if (a == "--release-at" && more) {
            release_at = std::clamp(std::atof(args[++i].c_str()), 0.0, 120.0);
        } else if (a == "--spin-up" && more) {
            spin_up = std::clamp(std::atof(args[++i].c_str()), 0.0, 120.0);
        } else if (a == "--condition" && more) {
            condition = std::clamp(std::atoi(args[++i].c_str()), 1, 10);
        } else if (a == "--out" && more) {
            out = core::utf8_path(args[++i]);
        } else {
            std::cerr << "unknown argument " << a << '\n';
            return 2;
        }
    }
    Profile profile;
    if (!parse_profile(profile_text, profile)) {
        std::cerr << "--profile: \"length:grade,...\"\n";
        return 2;
    }
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    auto wagon = formats::load_wagon(vfs, wagon_folder, wagon_name, false);
    if (wagon_mass > 0.0 && wagon.ok()) wagon.mass = static_cast<float>(wagon_mass * 1000.0);
    if (!wagon.ok()) {
        std::cerr << wagon_folder << '/' << wagon_name << ": " << wagon.error << '\n';
        return 1;
    }
    auto empty = formats::load_wagon(vfs, empty_folder, empty_name, false);
    if (!empty.ok()) {
        std::cerr << empty_folder << '/' << empty_name << ": " << empty.error << '\n';
        return 1;
    }
    if (consist_text.empty()) consist_text = "L" + std::to_string(wagons);
    // Coaches only for P blocks (a freight run needs none installed).
    formats::WagonDefinition coach;
    if (consist_text.find_first_of("Pp") != std::string::npos) {
        coach = formats::load_wagon(vfs, coach_folder, coach_name, false);
        if (!coach.ok()) {
            std::cerr << coach_folder << '/' << coach_name << ": " << coach.error << '\n';
            return 1;
        }
        // draft_gears.luau: a passenger car's gear, the setting's.
        coach.draft_gear = formats::DraftGear::passenger;
    }
    auto locomotive = formats::parse_wagon(locomotive_text(*loco));
    if (!locomotive.ok()) {
        std::cerr << "locomotive: " << locomotive.error << '\n';
        return 1;
    }
    // The stock rules of openRTS's pack openrts-stock (draft_gears.luau,
    // freight_locomotives.luau): the Ш-1-ТМ on freight cars and locomotives,
    // a freight locomotive's ВР 483.
    wagon.draft_gear = formats::DraftGear::sh1tm;
    empty.draft_gear = formats::DraftGear::sh1tm;
    locomotive.draft_gear = formats::DraftGear::sh1tm;
    locomotive.brakes.distributor = formats::BrakeDistributor::vr483;
    // H: the loaded wagon with half its load, between its auto mode's tare
    // and gross (its auto mode sets its cylinder by that).
    auto half = wagon;
    {
        const auto masses = simulation::auto_mode_masses(half);
        half.mass = half_mass > 0.0 ? static_cast<float>(half_mass * 1000.0) : masses.tare + 0.5f * (masses.gross - masses.tare);
    }
    std::vector<simulation::CarSetup> cars(sections, simulation::CarSetup{.definition = &locomotive});
    std::string kinds; // per wagon: L, E or P
    {
        std::stringstream in(consist_text);
        std::string block;
        while (std::getline(in, block, ',')) {
            const char kind = block.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(block[0])));
            const int count = block.size() > 1 ? std::atoi(block.c_str() + 1) : 0;
            if ((kind != 'L' && kind != 'E' && kind != 'P' && kind != 'H') || count <= 0) {
                std::cerr << "--consist: blocks as \"E20,L40\", \"L25,H30\" or \"P15\"\n";
                return 2;
            }
            for (int k = 0; k < count; ++k) {
                cars.push_back({.definition = kind == 'L' ? &wagon : kind == 'H' ? &half : kind == 'P' ? &coach : &empty});
                kinds += kind;
            }
        }
    }
    double length = 0.0, mass = 0.0;
    for (const auto& c : cars) {
        length += c.definition->length;
        mass += c.definition->mass;
    }
    if (!out.empty()) std::filesystem::create_directories(out);
    std::cout << "couplers: "
              << (coupler == simulation::CouplerModel::rts ? "RTS's springs from the files (forces from the cars' motion)"
                                                            : "openRTS's, the SA-3 with the Sh-1-TM")
              << (coupler == simulation::CouplerModel::openrts && kinds.find('P') != std::string::npos
                      ? std::string(", coaches ") + (passenger_gear == formats::DraftGear::r5p ? "R-5P" : "R-2P") +
                            " (experimental, estimated curves)"
                      : std::string())
              << '\n';
    // The kinds the consist has: "L folder/name, 93.1 t; P ...".
    std::string stock;
    const auto add_stock = [&](const char kind, const std::string& folder, const std::string& name, const double t) {
        if (kinds.find(kind) == std::string::npos) return;
        std::ostringstream one;
        one << (stock.empty() ? "" : "; ") << kind << ' ' << folder << '/' << name << ", " << t << " t";
        stock += one.str();
    };
    add_stock('L', wagon_folder, wagon_name, wagon.mass / 1000.0);
    add_stock('H', wagon_folder, wagon_name, half.mass / 1000.0);
    add_stock('E', empty_folder, empty_name, empty.mass / 1000.0);
    add_stock('P', coach_folder, coach_name, coach.mass / 1000.0);
    std::cout << "train: " << sections << " x " << loco->title << " section (" << loco->mass_t << " t, " << loco->force_kn << " kN at the start"
              << (spin_up > 0.0 ? ", " + kn(spin_up * 1000.0) + " s spin-up" : std::string()) << ") + " << consist_text << " (" << stock << "): " << kinds.size()
              << " wagons, " << mass / 1000.0 << " t, " << length << " m\n";
    std::cout << "profile:";
    for (const auto& e : profile.elements) std::cout << ' ' << e.length << " m " << e.grade << "‰;";
    std::cout << "\n\n";

    std::ofstream summary;
    if (!out.empty()) {
        summary.open(out / "summary.csv");
        summary << "scenario,title,condition,max_tension_kN,tension_joint,tension_time_s,tension_speed_kmh,tension_at_m,tension_grade,"
                   "max_compression_kN,compression_joint,compression_time_s,compression_speed_kmh,compression_at_m,compression_grade,"
                   "brake_speed_kmh,first_cylinder_s,last_cylinder_s,stop_s,stop_m,duration_s,swing_window_s,"
                   "swing_ct_kN,swing_ct_joint,swing_ct_compression_kN,swing_ct_compression_time_s,swing_ct_tension_kN,"
                   "swing_ct_tension_time_s,swing_ct_speed_kmh,swing_ct_at_m,swing_ct_grade,"
                   "swing_tc_kN,swing_tc_joint,swing_tc_compression_kN,swing_tc_compression_time_s,swing_tc_tension_kN,"
                   "swing_tc_tension_time_s,swing_tc_speed_kmh,swing_tc_at_m,swing_tc_grade\n";
    }
    for (const auto& scenario : scenarios(profile)) {
        if (wanted != "all" && ("," + wanted + ",").find("," + scenario.name + ",") == std::string::npos) continue;
        Run r(profile);
        r.network = profile_track(profile);
        if (!r.network) {
            std::cerr << "the track did not build\n";
            return 1;
        }
        simulation::TrainSettings settings;
        settings.coupler_model = coupler;
        settings.passenger_draft_gear = passenger_gear;
        settings.brake_model = simulation::BrakeModel::realistic;
        settings.limit_brake_force = true;
        settings.distributor_stability = true;
        settings.freight_auto_mode = true;
        r.train = std::make_unique<simulation::Train>(cars, settings);
        const int state = scenario.condition != 0 ? scenario.condition : condition;
        if (state != 0) r.train->set_brake_condition(state, 3u);
        std::string error;
        r.train_length = length;
        r.first_wagon = sections;
        r.spin_up = spin_up;
        // The tail 100 m past the track's start.
        if (!r.train->place(*r.network, 1, length + 100.0, true, &error)) {
            std::cerr << "placed: " << error << '\n';
            return 1;
        }
        r.driver = simulation::attach_keyboard_driver(*r.train);
        r.placed_length = r.train->cars().front().offset - r.train->cars().back().offset;
        r.newton = coupler == simulation::CouplerModel::rts;
        if (!r.driver || (coupler == simulation::CouplerModel::openrts && !r.train->draft_gears_everywhere())) {
            std::cerr << "no driver or not every joint with its gears\n";
            return 1;
        }
        // Charge standing on the locomotive's brake, then release it.
        const auto run_for = [&](const double seconds, const std::function<bool()>& until = {}) {
            for (int i = 0; i < static_cast<int>(seconds / simulation::train_step); ++i) {
                r.train->step();
                if (until && until()) return;
            }
        };
        const auto loco_released = [&] {
            const auto& c = r.train->cars();
            float force = 0.0f;
            for (std::size_t k = 0; k < sections; ++k) force += c[k].brake_force;
            return force < 100.0f;
        };
        r.driver->independent = 4.0f;
        run_for(240.0);
        if (scenario.slack > 0) {
            // Bunched: 150 kN at the tail, more than the train's resistance,
            // less than the gears' preload (200 kN).
            r.train->set_push(false, 150000.0f, 10.0);
            run_for(40.0);
        }
        // Until the locomotive's brake has let go (it takes a minute and more).
        r.driver->independent = 0.0f;
        run_for(1.0);
        run_for(300.0, loco_released);
        const std::size_t joints = r.train->cars().size() - 1;
        r.tension.assign(joints, {});
        r.compression.assign(joints, {});
        r.record_forces = !out.empty() && (forces_wanted == "all" ||
                                           ("," + forces_wanted + ",").find("," + scenario.name + ",") != std::string::npos);
        r.force_window.assign(joints, 0.0f);
        r.swing_window = swing_window;
        r.swing_min = swing_min * 1000.0;
        r.lows.assign(joints, {});
        r.highs.assign(joints, {});
        r.to_tension.assign(joints, {});
        r.to_compression.assign(joints, {});
        while (true) {
            r.step();
            if (!scenario.control(r)) break;
        }
        std::size_t tj = 0, cj = 0;
        for (std::size_t j = 0; j < joints; ++j) {
            if (r.tension[j].force > r.tension[tj].force) tj = j;
            if (r.compression[j].force < r.compression[cj].force) cj = j;
        }
        const auto& t = r.tension[tj];
        const auto& c = r.compression[cj];
        // Joints counted from the locomotive's front: 1 .. sections - 1
        // between its sections, `sections` behind it, k behind wagon
        // k - sections.
        std::size_t ctj = 0, tcj = 0;
        for (std::size_t j = 0; j < joints; ++j) {
            if (r.to_tension[j].range > r.to_tension[ctj].range) ctj = j;
            if (r.to_compression[j].range > r.to_compression[tcj].range) tcj = j;
        }
        const auto& ct = r.to_tension[ctj];
        const auto& tc = r.to_compression[tcj];
        std::printf("%s — %s%s\n", scenario.name.c_str(), scenario.title.c_str(), state != 0 ? (" (condition " + std::to_string(state) + ")").c_str() : "");
        std::printf("  tension     %6s kN at joint %2zu, t %6.1f s, %5.1f km/h, %7.0f m (%+.0f‰)\n", kn(t.force).c_str(), tj + 1, t.time,
                    t.speed, t.at, profile.grade_at(t.at));
        std::printf("  compression %6s kN at joint %2zu, t %6.1f s, %5.1f km/h, %7.0f m (%+.0f‰)\n", kn(-c.force).c_str(), cj + 1, c.time,
                    c.speed, c.at, profile.grade_at(c.at));
        if (r.brake_at >= 0.0) {
            std::printf("  brakes at %.1f s, %.1f km/h; first wagon's cylinder 0.3 atm +%.2f s, last +%.2f s", r.brake_at, r.brake_speed,
                        r.first_cylinder_at >= 0.0 ? r.first_cylinder_at - r.brake_at : -1.0,
                        r.last_cylinder_at >= 0.0 ? r.last_cylinder_at - r.brake_at : -1.0);
            if (r.stopped_at >= 0.0) std::printf("; stopped +%.1f s in %.0f m", r.stopped_at - r.brake_at, r.stop_distance);
            std::printf("\n");
        }
        std::printf("  event at %.1f s, the train %+.0f mm against its length as placed\n", r.event_at,
                    (r.event_length - r.placed_length) * 1000.0);
        if (ct.range > 0.0)
            std::printf("  swing c->t  %6.0f kN at joint %2zu: compression %.0f kN at %.1f s -> tension %.0f kN at %.1f s, %5.1f km/h, %7.0f m (%+.0f‰)\n",
                        ct.range / 1000.0, ctj + 1, ct.compression / 1000.0, ct.compression_time, ct.tension / 1000.0, ct.tension_time,
                        ct.speed, ct.at, profile.grade_at(ct.at));
        if (tc.range > 0.0)
            std::printf("  swing t->c  %6.0f kN at joint %2zu: tension %.0f kN at %.1f s -> compression %.0f kN at %.1f s, %5.1f km/h, %7.0f m (%+.0f‰)\n",
                        tc.range / 1000.0, tcj + 1, tc.tension / 1000.0, tc.tension_time, tc.compression / 1000.0, tc.compression_time,
                        tc.speed, tc.at, profile.grade_at(tc.at));
        std::printf("  duration %.0f s, end %.1f km/h at %.0f m\n\n", r.time, r.kmh(), r.head());
        if (!out.empty()) {
            const auto row = [&](const Peak& p, const std::size_t j, const double sign) {
                char b[160];
                std::snprintf(b, sizeof b, "%.1f,%zu,%.2f,%.1f,%.0f,%.1f", sign * p.force / 1000.0, j + 1, p.time, p.speed, p.at,
                              profile.grade_at(p.at));
                return std::string(b);
            };
            char tail[200];
            std::snprintf(tail, sizeof tail, "%.1f,%.2f,%.2f,%.1f,%.0f,%.0f", r.brake_at >= 0.0 ? r.brake_speed : -1.0,
                          r.first_cylinder_at >= 0.0 ? r.first_cylinder_at - r.brake_at : -1.0,
                          r.last_cylinder_at >= 0.0 ? r.last_cylinder_at - r.brake_at : -1.0,
                          r.stopped_at >= 0.0 ? r.stopped_at - r.brake_at : -1.0, r.stopped_at >= 0.0 ? r.stop_distance : -1.0, r.time);
            const auto swing_row = [&](const Swing& w, const std::size_t j) {
                char b[200];
                std::snprintf(b, sizeof b, "%.1f,%zu,%.1f,%.2f,%.1f,%.2f,%.1f,%.0f,%.1f", w.range / 1000.0, j + 1, w.compression / 1000.0,
                              w.compression_time, w.tension / 1000.0, w.tension_time, w.speed, w.at, profile.grade_at(w.at));
                return std::string(b);
            };
            summary << scenario.name << ",\"" << scenario.title << "\"," << state << ',' << row(t, tj, 1.0) << ',' << row(c, cj, -1.0) << ','
                    << tail << ',' << swing_window << ',' << swing_row(ct, ctj) << ',' << swing_row(tc, tcj) << '\n';
            std::ofstream jf(out / (scenario.name + "_joints.csv"));
            jf << "joint,behind,max_tension_kN,tension_time_s,tension_speed_kmh,tension_at_m,max_compression_kN,compression_time_s,"
                  "compression_speed_kmh,compression_at_m,swing_ct_kN,swing_ct_compression_time_s,swing_ct_tension_time_s,swing_tc_kN,"
                  "swing_tc_tension_time_s,swing_tc_compression_time_s\n";
            for (std::size_t j = 0; j < joints; ++j) {
                const auto& a = r.tension[j];
                const auto& b = r.compression[j];
                const auto& w = r.to_tension[j];
                const auto& v = r.to_compression[j];
                char line[320];
                std::snprintf(line, sizeof line, "%zu,%s,%.1f,%.2f,%.1f,%.0f,%.1f,%.2f,%.1f,%.0f,%.1f,%.2f,%.2f,%.1f,%.2f,%.2f\n", j + 1,
                              j < sections ? ("loco" + std::to_string(j + 1)).c_str() : ("wagon" + std::to_string(j - sections + 1) + kinds[j - sections]).c_str(), a.force / 1000.0, a.time,
                              a.speed, a.at, -b.force / 1000.0, b.time, b.speed, b.at, w.range / 1000.0, w.compression_time, w.tension_time,
                              v.range / 1000.0, v.tension_time, v.compression_time);
                jf << line;
            }
            std::ofstream tf(out / (scenario.name + "_time.csv"));
            tf << "time_s,speed_kmh,head_m,max_tension_kN,tension_joint,max_compression_kN,compression_joint,pipe_first_wagon,pipe_last,"
                  "cylinder_first_wagon,cylinder_last,equalising,notch,handle,loco_force_kN,slip,loco_resistance_kN,loco_brake_kN,wagons_resistance_kN,wagons_brake_kN,loco_cylinder\n";
            for (const auto& s : r.samples) {
                char line[400];
                std::snprintf(line, sizeof line, "%.1f,%.2f,%.1f,%.1f,%d,%.1f,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%u,%d,%.1f,%u,%.1f,%.1f,%.1f,%.1f,%.3f\n", s.time, s.speed, s.head,
                              s.tension / 1000.0, s.tension_joint + 1, -s.compression / 1000.0, s.compression_joint + 1, s.pipe_head,
                              s.pipe_tail, s.cylinder_first, s.cylinder_last, s.equalising, s.notch, s.handle,
                              s.loco_force / 1000.0, s.slip, s.loco_resist / 1000.0, s.loco_brake / 1000.0, s.wagons_resist / 1000.0,
                              s.wagons_brake / 1000.0, s.loco_cylinder);
                tf << line;
            }
            if (r.record_forces) {
                std::ofstream ff(out / (scenario.name + "_forces.csv"));
                ff << "time_s,speed_kmh";
                for (std::size_t j = 0; j < joints; ++j) ff << ",j" << j + 1;
                ff << '\n';
                const double from = std::max(0.0, r.event_at - forces_before);
                for (std::size_t k = 0; k < r.force_times.size(); ++k) {
                    if (r.force_times[k] + 1e-9 < from) continue;
                    char head[64];
                    std::snprintf(head, sizeof head, "%.2f,%.2f", r.force_times[k], r.force_speeds[k]);
                    ff << head;
                    for (std::size_t j = 0; j < joints; ++j) {
                        char v[24];
                        std::snprintf(v, sizeof v, ",%.1f", r.forces[k * joints + j] / 1000.0);
                        ff << v;
                    }
                    ff << '\n';
                }
            }
        }
    }
    return 0;
}
