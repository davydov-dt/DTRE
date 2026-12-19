// Level 2 for the freight distributor 483 (docs/pneumatics.md, "Level 2:
// components"): on a stand whose brake pipe follows a programme, against
// Krylov's (1983) and ПТО-2014's numbers. Pressures in MPa gauge, as the
// book gives them.

#include <openrts/pneumatics/car.hpp>
#include <openrts/pneumatics/distributor_483.hpp>
#include <openrts/pneumatics/driver_valve_395.hpp>
#include <openrts/pneumatics/inspect.hpp>
#include <openrts/pneumatics/params.hpp>
#include <openrts/pneumatics/network.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <set>
#include <string>
#include <iomanip>
#include <iostream>
#include <string>

using namespace openrts::pneumatics;

namespace {

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << std::endl;
    }
}

constexpr double tick = 0.05;

double mpa(const double absolute) { return (absolute - standard_atmosphere) / 1e6; }
double from_mpa(const double gauge) { return standard_atmosphere + gauge * 1e6; }

// The stand: the brake pipe a boundary the programme sets, a 78 l ЗР and a
// 14" cylinder.
struct Stand {
    Network net;
    Distributor483Def def;
    NodeId air{}, pipe{}, reservoir{};
    Cylinder cylinder;
    Distributor483 d;
    double t = 0.0;
    double pipe_mpa = 0.0;

    Stand(const LoadMode483 load, const double charged, const Distributor483Def& definition = {},
          const ReleaseMode483 release = ReleaseMode483::flat)
        : def(definition) {
        const double p = charged >= 0.0 ? from_mpa(charged) : standard_atmosphere;
        pipe_mpa = (std::max)(charged, 0.0);
        air = net.add_atmosphere();
        pipe = net.add_atmosphere(p);
        reservoir = net.add_volume(78.0 * litre, p);
        cylinder = add_cylinder(net, air, CylinderDef{}, standard_atmosphere);
        d = add_distributor_483(net, pipe, reservoir, cylinder.chamber, air, def, p, p, load, release);
        // Settle the pistons.
        run(2.0);
    }
    double tc() const { return mpa(net.pressure(cylinder.chamber)); }
    double rk() const { return mpa(net.pressure(d.working)); }
    double zk() const { return mpa(net.pressure(d.spool)); }
    double zr() const { return mpa(net.pressure(reservoir)); }
    double kdr() const { return mpa(net.pressure(d.extra)); }
    void step() {
        net.set_pressure(pipe, from_mpa(pipe_mpa));
        net.advance(tick);
        t += tick;
    }
    void run(const double seconds) {
        const double end = t + seconds;
        while (t < end - 1e-9) step();
    }
    // The pipe moved at `rate` MPa/s to `target`.
    void ramp(const double target, const double rate) {
        while (std::abs(pipe_mpa - target) > 1e-12) {
            const double move = rate * tick;
            pipe_mpa = pipe_mpa > target ? (std::max)(target, pipe_mpa - move) : (std::min)(target, pipe_mpa + move);
            step();
        }
    }
    // Runs until `done` or `limit` s; the time it took (limit if never).
    double until(const std::function<bool()>& done, const double limit) {
        const double start = t;
        while (t - start < limit) {
            if (done()) return t - start;
            step();
        }
        return limit;
    }
};

void test_charge() {
    // From empty with the pipe at 0.50 MPa.
    Stand s(LoadMode483::loaded, -1.0);
    s.pipe_mpa = 0.5;
    const double zr40 = s.until([&] { return s.zr() >= 0.40; }, 900.0);
    const double zr45 = s.until([&] { return s.zr() >= 0.45; }, 300.0);
    Stand c(LoadMode483::loaded, -1.0);
    c.pipe_mpa = 0.5;
    const double zk46 = c.until([&] { return c.zk() >= 0.46; }, 900.0);
    Stand r(LoadMode483::loaded, -1.0);
    r.pipe_mpa = 0.5;
    const double rk46 = r.until([&] { return r.rk() >= 0.46; }, 900.0);
    Stand z(LoadMode483::loaded, -1.0);
    z.pipe_mpa = 0.5;
    const double zr48 = z.until([&] { return z.zr() >= 0.48; }, 900.0);
    std::cerr << "  483 charging at 0.50: ЗР 0.40 -> 0.45 in " << zr45 << " s (stand: 25-45), ЗР to 0.48 in " << zr48
              << " s (≈270), ЗК to 0.46 in " << zk46 << " s, РК to 0.46 in " << rk46 << " s (≈180 flat)" << std::endl;
    check(zr40 < 900.0 && zr45 >= 25.0 && zr45 <= 45.0, "483: ЗР from 0.40 to 0.45 MPa in 25-45 s (Krylov p. 312)");
    // Krylov p. 153 gives ЗК "to 0.12 MPa" in 20-35 s and РК in 65-95 s
    // (the pressure unexplained); p. 143 about 3 min to 0.46 for the 270's
    // main part: between them.
    check(zk46 >= 20.0 && zk46 <= 180.0 && rk46 >= 60.0 && rk46 <= 240.0, "483: ЗК and РК charge in 20 s to 4 min (pp. 143, 153)");
}

void test_softness() {
    for (const double seconds : {50.0, 12.0}) {
        Stand s(LoadMode483::loaded, 0.5);
        s.run(30.0);
        s.ramp(0.48, 0.02 / seconds);
        double top = 0.0;
        for (int i = 0; i < 1200; ++i) {
            s.step();
            top = (std::max)(top, s.tc());
        }
        std::cerr << "  483 softness: 0.02 MPa in " << seconds << " s, cylinder at most " << top << " MPa, РК " << s.rk() << ", ЗК " << s.zk()
                  << std::endl;
        if (seconds >= 50.0) check(top < 0.02, "483: a fall of 0.02 MPa in 50 s brakes nothing (Krylov p. 154, table 9)");
    }
}

// A fall of `drop` from 0.50 at a service rate, then lap: the cylinder after `hold` s.
double step_cylinder(const LoadMode483 load, const double drop, const double hold, const Distributor483Def& def = {}, double* low = nullptr,
                     double* high = nullptr) {
    Stand s(load, 0.5, def);
    s.run(30.0);
    s.ramp(0.5 - drop, 0.02);
    s.run(10.0);
    double lo = 1.0, hi = 0.0;
    const double end = s.t + hold;
    while (s.t < end) {
        s.step();
        lo = (std::min)(lo, s.tc());
        hi = (std::max)(hi, s.tc());
    }
    if (low) *low = lo;
    if (high) *high = hi;
    return s.tc();
}

void test_step_and_curve() {
    double low = 0.0, high = 0.0;
    const double first = step_cylinder(LoadMode483::loaded, 0.06, 120.0, {}, &low, &high);
    std::cerr << "  483 step of 0.06 MPa (loaded): cylinder " << first << " MPa, over 2 min " << low << ".." << high << std::endl;
    check(first >= 0.08 && first <= 0.18, "483: a step of 0.05-0.06 MPa fills the cylinder to 0.08-0.18 MPa (stand, p. 312)");
    check(high - low <= 0.01, "483: the step holds 2 min (p. 312)");

    const char* names[] = {"empty", "medium", "loaded"};
    const double lows[] = {0.14, 0.28, 0.39};
    const double highs[] = {0.18, 0.33, 0.45};
    for (const auto load : {LoadMode483::empty, LoadMode483::medium, LoadMode483::loaded}) {
        const auto i = static_cast<int>(load);
        std::cerr << "  483 " << names[i] << ": cylinder by the pipe's fall (fig. 135)";
        double limit = 0.0;
        for (const double drop : {0.04, 0.05, 0.06, 0.07, 0.08, 0.09, 0.10, 0.11, 0.12, 0.13, 0.15, 0.17}) {
            const double cylinder = step_cylinder(load, drop, 20.0);
            std::cerr << " " << drop << ":" << std::setprecision(3) << cylinder << std::setprecision(6);
            limit = cylinder;
        }
        std::cerr << std::endl;
        check(limit >= lows[i] && limit <= highs[i], std::string("483: the full service limit in the ") + names[i] + " mode (p. 145)");
    }
}

void test_filling() {
    for (const double hole : {0.9, 0.55}) {
        Distributor483Def def;
        def.hole_32 = OrificeDef::bore(hole * millimetre, 0.7);
        Stand s(LoadMode483::loaded, 0.5, def);
        s.run(30.0);
        // Full service: the pipe down 0.15 MPa at the 395's V (about 0.03 MPa/s).
        const double start = s.t;
        double reach = -1.0;
        s.pipe_mpa = 0.5;
        while (s.t - start < 60.0) {
            s.pipe_mpa = (std::max)(0.35, 0.5 - 0.03 * (s.t - start));
            s.step();
            if (reach < 0.0 && s.tc() >= 0.35) reach = s.t - start;
        }
        const double full = s.tc();
        // Release: the pipe back to 0.46 (stand: the cylinder to 0.04 in 60 s at most).
        s.ramp(0.46, 0.05);
        const double released = s.until([&] { return s.tc() <= 0.04; }, 180.0);
        // Emergency from charged: the pipe let out at 0.15 MPa/s (the 395's VI on one car).
        Stand e(LoadMode483::loaded, 0.5, def);
        e.run(30.0);
        const double from = e.t;
        const double emergency = e.until(
            [&] {
                e.pipe_mpa = (std::max)(0.0, 0.5 - 0.15 * (e.t - from));
                return e.tc() >= 0.35;
            },
            120.0);
        std::cerr << "  483 hole 32 of " << hole << " mm: full service to 0.35 in " << reach << " s, ends at " << full
                  << " MPa; released to 0.04 in " << released << " s; emergency to 0.35 in " << emergency << " s, ends at " << e.tc() << std::endl;
        if (hole > 0.8) {
            check(reach >= 6.0 && reach <= 15.0, "483: full service fills the cylinder to 0.35 MPa in 7-14 s with hole 32 of 0.9 mm (p. 154)");
            check(emergency >= 6.0 && emergency <= 15.0, "483: emergency fills it to 0.35 MPa in 7-14 s with hole 32 of 0.9 mm (p. 154)");
        } else {
            check(reach >= 14.0 && reach <= 24.0, "483: full service fills it to 0.35 MPa in 16-22 s with hole 32 of 0.55 mm (p. 154)");
            check(emergency >= 12.0 && emergency <= 22.0, "483: emergency in 14-20 s with hole 32 of 0.55 mm (p. 154)");
        }
        check(released <= 60.0, "483: released to 0.04 MPa in 60 s at most after full service (stand, pp. 312-313)");
    }
}

void test_release_modes() {
    // A step of 0.06, then a rise of 0.03 at 0.005 MPa/s (faster than 0.01
    // in 5-7 s: РК into ЗК, then into the pipe, p. 155).
    // The mountain mode from a deeper step (0.10): graduated down to the
    // equalising piston's seat (open: Krylov's full release only within
    // 0.02 MPa of the charging pressure, p. 148).
    // The mountain mode: ЗК follows the pipe up past holes 27's threshold
    // (0.024 MPa), so each rise releases what it takes ЗК over that; a rise
    // of 0.03 little (printed; the step's size is open for the testers), two
    // of 0.03 in turn a part each, and the pipe back at the charging
    // pressure all but the last.
    {
        Stand s(LoadMode483::loaded, 0.5);
        s.run(30.0);
        s.ramp(0.44, 0.02);
        s.run(30.0);
        const double braked = s.tc();
        s.ramp(0.47, 0.005);
        s.run(60.0);
        std::cerr << "  483 flat: step to " << braked << " MPa, a rise of 0.03 leaves " << s.tc() << " MPa, РК " << s.rk() << std::endl;
        check(s.tc() <= 0.04, "483 flat: a rise of 0.015-0.03 MPa releases fully (table 9)");
    }
    {
        Stand s(LoadMode483::loaded, 0.5, {}, ReleaseMode483::mountain);
        s.run(30.0);
        s.ramp(0.38, 0.02);
        s.run(30.0);
        const double braked = s.tc();
        double after[3] = {};
        const double rises[3] = {0.41, 0.44, 0.50};
        for (int i = 0; i < 3; ++i) {
            s.ramp(rises[i], 0.005);
            s.run(60.0);
            after[i] = s.tc();
        }
        std::cerr << "  483 mountain: step of 0.12 to " << braked << " MPa; the pipe up to 0.41: " << after[0] << ", 0.44: " << after[1]
                  << ", 0.50: " << after[2] << " MPa, РК " << s.rk() << std::endl;
        check(after[0] <= braked && after[1] < after[0] - 0.02 && after[1] > 0.04, "483 mountain: the pipe's rises release in steps");
        check(after[2] < after[1] && after[2] <= 0.1, "483 mountain: back at the charging pressure the brake is nearly off (p. 148)");
    }
    // The slow rise: full release at about 40 % of the step (p. 155).
    for (const double share : {0.25, 0.5}) {
        Stand s(LoadMode483::loaded, 0.5);
        s.run(30.0);
        s.ramp(0.42, 0.02);
        s.run(30.0);
        const double braked = s.tc();
        s.ramp(0.42 + 0.08 * share, 0.0005);
        s.run(90.0);
        std::cerr << "  483 flat, step of 0.08 to " << braked << " MPa, a slow rise of " << share * 100.0 << " % leaves " << s.tc() << " MPa" << std::endl;
        if (share > 0.45) check(s.tc() <= 0.04, "483 flat: a slow rise of half the step releases fully (40 %, p. 155)");
    }
}

// A freight train: an engine (its pipe, the 395 on a main reservoir held at
// 0.85 MPa) and `count` loaded cars with the 483, charged to 0.50 MPa.
struct TrainRig {
    Network net;
    NodeId air{}, main{};
    CarDef engine_def, car_def;
    Car engine;
    std::vector<Car> cars;
    DriverValve395 valve;
    double t = 0.0;

    explicit TrainRig(const std::size_t count) {
        air = net.add_atmosphere();
        main = net.add_atmosphere(from_mpa(0.85));
        const double p = from_mpa(0.5);
        engine_def.length = 21.0;
        engine_def.distributor = false;
        engine = add_car(net, air, engine_def, CarPressures::charged(p));
        DriverValve395Def valve_def;
        valve_def.charging = 0.5e6 / technical_atmosphere;
        valve = add_driver_valve_395(net, main, engine.front(), air, valve_def, p);
        const Car* previous = &engine;
        const CarDef* previous_def = &engine_def;
        cars.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            cars.push_back(add_car(net, air, car_def, CarPressures::charged(p)));
            couple_cars(net, *previous, *previous_def, cars.back(), car_def);
            previous = &cars.back();
            previous_def = &car_def;
        }
        run(20.0);
    }
    void run(const double seconds) {
        const double end = t + seconds;
        while (t < end - 1e-9) {
            net.advance(tick);
            t += tick;
        }
    }
    double tc(const std::size_t i) const { return mpa(net.pressure(cars[i].cylinder.chamber)); }
    double pipe(const std::size_t i) const { return mpa(net.pressure(cars[i].tee())); }
};

void test_train() {
    const std::size_t count = 100;
    const double length = 99.0 * CarDef{}.length;
    for (const bool emergency : {true, false}) {
        TrainRig rig(count);
        set_handle(rig.net, rig.valve, emergency ? Handle395::emergency : Handle395::service);
        const double start = rig.t;
        double head_start = -1.0, tail_start = -1.0, head_35 = -1.0, tail_35 = -1.0;
        bool lapped = false;
        while (rig.t - start < 120.0) {
            rig.run(tick);
            const double s = rig.t - start;
            // Full service: the УР down 0.15 MPa, then lap.
            if (!emergency && !lapped && mpa(rig.net.pressure(rig.valve.reservoir)) <= 0.35) {
                set_handle(rig.net, rig.valve, Handle395::lap_feed);
                lapped = true;
            }
            if (head_start < 0.0 && rig.tc(0) >= 0.01) head_start = s;
            if (tail_start < 0.0 && rig.tc(count - 1) >= 0.01) tail_start = s;
            if (head_35 < 0.0 && rig.tc(0) >= 0.35) head_35 = s;
            if (tail_35 < 0.0 && rig.tc(count - 1) >= 0.35) tail_35 = s;
        }
        const double wave = tail_start > head_start ? length / (tail_start - head_start) : 0.0;
        std::cerr << "  train of " << count << " loaded cars, " << (emergency ? "emergency" : "full service") << ": brakes from " << head_start
                  << " s at the head, " << tail_start << " s at the tail (wave " << wave << " m/s); cylinder 0.35 at " << head_35 << " / "
                  << tail_35 << " s; tail cylinder " << rig.tc(count - 1) << ", head " << rig.tc(0) << std::endl;
        if (emergency) {
            check(wave >= 240.0 && wave <= 340.0, "train: the emergency wave 290 m/s (table 9)");
            check(head_35 > 0.0 && head_35 <= 16.0 && tail_35 > 0.0 && tail_35 <= 40.0, "train: emergency cylinders 0.35 at 10/30 s (table 9, hole 0.9)");
        } else {
            check(wave >= 200.0 && wave <= 330.0, "train: the service wave 270 m/s (table 9)");
            check(head_35 > 0.0 && head_35 <= 20.0 && tail_35 > 0.0 && tail_35 <= 55.0, "train: full service cylinders 0.35 at 13/40 s (table 9, hole 0.9)");
            // Release by II.
            set_handle(rig.net, rig.valve, Handle395::running);
            const double from = rig.t;
            double tail_release = -1.0;
            while (rig.t - from < 240.0 && tail_release < 0.0) {
                rig.run(tick);
                if (rig.tc(count - 1) <= 0.04) tail_release = rig.t - from;
            }
            std::cerr << "  released by II: the tail cylinder at 0.04 after " << tail_release << " s (table 9: 60 s)" << std::endl;
            check(tail_release > 0.0 && tail_release <= 90.0, "train: the tail released in 60 s after full service (table 9)");
        }
    }
    // A first step by the УР in IV: 0.06 MPa, the least for a freight train
    // (the drivers' rule 0.06-0.08), brakes every car and holds; 0.04, the
    // least a distributor holds on its own (table 9), printed: the 395 fills
    // the pipe back after the extra discharge, and the tail may let go.
    for (const double drop : {0.04, 0.06}) {
        TrainRig rig(count);
        set_handle(rig.net, rig.valve, Handle395::service);
        while (mpa(rig.net.pressure(rig.valve.reservoir)) > 0.5 - drop) rig.run(tick);
        set_handle(rig.net, rig.valve, Handle395::lap_feed);
        rig.run(60.0);
        double low = 1.0, high = 0.0;
        for (std::size_t i = 0; i < count; ++i) {
            low = (std::min)(low, rig.tc(i));
            high = (std::max)(high, rig.tc(i));
        }
        rig.run(60.0);
        double low_later = 1.0;
        for (std::size_t i = 0; i < count; ++i) low_later = (std::min)(low_later, rig.tc(i));
        std::cerr << "  train, a step of " << drop << " by the УР: cylinders " << low << ".." << high << " after 60 s, at least " << low_later
                  << " after 2 min; УР " << mpa(rig.net.pressure(rig.valve.reservoir)) << ", pipe at the head " << rig.pipe(0) << ", the tail "
                  << rig.pipe(count - 1) << std::endl;
        if (drop > 0.05)
            check(low >= 0.05 && high <= 0.25 && low_later >= 0.05, "train: a first step of 0.06 MPa brakes every car and holds");
    }
    // The time a car's pneumatics takes a tick: a charged train standing,
    // then braking.
    TrainRig rig(count);
    set_handle(rig.net, rig.valve, Handle395::service);
    const auto from = std::chrono::steady_clock::now();
    std::uint64_t substeps = 0;
    const int ticks = 400;
    for (int i = 0; i < ticks; ++i) {
        rig.net.advance(tick);
        substeps += rig.net.substeps();
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    std::cerr << "  train of " << count << " braking: " << seconds / ticks / count * 1e6 << " µs a car a tick, " << double(substeps) / ticks
              << " sub-steps a tick, " << rig.net.node_count() << " nodes" << std::endl;
}

// OPENRTS_PNEU_PROBE=train: a train's full service, every 10th car's pipe,
// ЗК, РК and cylinder each second.
void probe_train() {
    TrainRig rig(100);
    set_handle(rig.net, rig.valve, Handle395::service);
    const double start = rig.t;
    bool lapped = false;
    const char* drop_env = std::getenv("OPENRTS_PNEU_DROP");
    const double target = 0.5 - (drop_env ? std::atof(drop_env) : 0.15);
    const double every = std::getenv("OPENRTS_PNEU_EVERY") ? std::atof(std::getenv("OPENRTS_PNEU_EVERY")) : 2.0;
    const double length = std::getenv("OPENRTS_PNEU_TIME") ? std::atof(std::getenv("OPENRTS_PNEU_TIME")) : 60.0;
    while (rig.t - start < length) {
        rig.run(tick);
        if (!lapped && mpa(rig.net.pressure(rig.valve.reservoir)) <= target) {
            set_handle(rig.net, rig.valve, Handle395::lap_feed);
            lapped = true;
        }
        if (std::fmod(rig.t - start + 1e-9, every) < tick * 0.5) {
            std::cerr << std::setprecision(3) << rig.t - start << " s: УР " << mpa(rig.net.pressure(rig.valve.reservoir)) << " head "
                      << mpa(rig.net.pressure(rig.engine.front())) << " relay " << rig.net.piston_position(rig.valve.relay) * 1000.0;
            for (std::size_t i = 0; i < 100; i += 11) {
                const auto& d = rig.cars[i].distributor;
                std::cerr << "  " << i << ":" << rig.pipe(i) << "/" << mpa(rig.net.pressure(d.spool)) << "/" << mpa(rig.net.pressure(d.working)) << "/"
                          << rig.tc(i) << "/" << rig.net.piston_position(d.diaphragm) * 1000.0 << "/" << rig.net.piston_position(d.main) * 1000.0;
            }
            std::cerr << std::endl;
        }
    }
}

// OPENRTS_PNEU_PROBE=emergency|service: a stand run printed every 0.25 s.
void probe(const std::string& what) {
    if (what == "train") return probe_train();
    Distributor483Def def;
    if (const char* hole = std::getenv("OPENRTS_PNEU_HOLE32")) def.hole_32 = OrificeDef::bore(std::atof(hole) * millimetre, 0.7);
    Stand s(LoadMode483::loaded, 0.5, def);
    s.run(30.0);
    const double start = s.t;
    std::cerr << "t pipe МК ЗК РК КДР ТЦ ЗР diaphragm_mm main_mm equalising_mm" << std::endl;
    const char* drop_env = std::getenv("OPENRTS_PNEU_DROP");
    const char* rate_env = std::getenv("OPENRTS_PNEU_RATE");
    const char* time_env = std::getenv("OPENRTS_PNEU_TIME");
    const double drop = drop_env ? std::atof(drop_env) : (what == "emergency" ? 0.5 : 0.15);
    const double rate = rate_env ? std::atof(rate_env) : (what == "emergency" ? 0.15 : 0.03);
    const double length = time_env ? std::atof(time_env) : 40.0;
    // OPENRTS_PNEU_RISE=<MPa>,<MPa/s>,<from s>: the pipe raised again.
    double rise = 0.0, rise_rate = 0.0, rise_from = 1e9;
    if (const char* r = std::getenv("OPENRTS_PNEU_RISE")) std::sscanf(r, "%lf,%lf,%lf", &rise, &rise_rate, &rise_from);
    std::cerr << "S КДР-ЗК_open  softness_mm" << std::endl;
    while (s.t - start < length) {
        s.pipe_mpa = (std::max)(0.5 - drop, 0.5 - rate * (s.t - start));
        if (s.t - start > rise_from) s.pipe_mpa = (std::min)(0.5 - drop + rise, 0.5 - drop + rise_rate * (s.t - start - rise_from));
        s.step();
        if (std::fmod(s.t - start + 1e-9, length > 60.0 ? 2.0 : 0.25) < tick * 0.5)
            std::cerr << std::setprecision(4) << s.t - start << " " << s.pipe_mpa << " " << mpa(s.net.pressure(s.d.magistral)) << " " << s.zk()
                      << " " << s.rk() << " " << s.kdr() << " " << s.tc() << " " << s.zr() << " " << s.net.piston_position(s.d.diaphragm) * 1000.0
                      << " " << s.net.piston_position(s.d.main) * 1000.0 << " " << s.net.piston_position(s.d.equalising) * 1000.0 << " S "
                      << s.net.piston_position(s.d.softness) * 1000.0 << std::endl;
    }
}

} // namespace

// The inspector's names (inspect.hpp): each of the 483's and the 395's
// parts named once, a link's ends its own, the forces' breakdown adding up.
void test_inspection() {
    Stand s(LoadMode483::loaded, 0.50);
    s.run(60.0);
    NamedParts parts;
    name_parts(s.d, parts);
    std::set<NodeId> nodes;
    std::set<PistonId> pistons;
    std::set<LinkId> links;
    for (const auto& c : parts.chambers) nodes.insert(c.node);
    for (const auto& p : parts.pistons) pistons.insert(p.piston);
    for (const auto& l : parts.links) links.insert(l.link);
    check(nodes.size() == parts.chambers.size() && parts.chambers.size() == 7, "inspect: the 483's 7 chambers, each once");
    check(pistons.size() == parts.pistons.size() && parts.pistons.size() == 5, "inspect: the 483's 5 pistons, each once");
    check(links.size() == parts.links.size() && parts.links.size() == 17, "inspect: the 483's 17 links, each once");
    // A full service (0.15 MPa at the 395's V, as test_filling): the main
    // piston leaves its stop, the brake valve lets the ЗР's air into the
    // cylinder.
    LinkId brake_valve{};
    for (const auto& l : parts.links)
        if (std::string(l.name) == "brake valve") brake_valve = l.link;
    bool filling = false;
    for (int i = 0; i < 400 && !filling; ++i) {
        s.pipe_mpa = (std::max)(0.35, s.pipe_mpa - 0.03 * tick);
        s.step();
        filling = s.net.opening(brake_valve) > 0.0 && s.net.flow(brake_valve) > 0.0;
    }
    check(filling, "inspect: the brake valve opens and lets the ЗР's air on");
    check(s.net.link_ends(brake_valve).first == s.reservoir && s.net.link_ends(brake_valve).second == s.d.ports,
          "inspect: the brake valve's ends are the ЗР and its ports");
    for (const auto& p : parts.pistons) {
        const auto f = s.net.piston_forces(p.piston);
        check(std::abs(f.air + f.springs + f.seats - f.unbalanced) < 1e-6, std::string("inspect: the forces add up: ") + p.name);
        const double x = s.net.piston_position(p.piston);
        check(x >= f.min - 1e-9 && x <= f.max + 1e-9, std::string("inspect: within its stops: ") + p.name);
    }
    // The 395 on its own pipe.
    Network net;
    const auto air = net.add_atmosphere();
    const auto main = net.add_volume(0.25, from_mpa(0.8));
    const auto pipe = net.add_volume(0.05, from_mpa(0.5));
    const auto v = add_driver_valve_395(net, main, pipe, air, DriverValve395Def{}, from_mpa(0.5), Handle395::running);
    NamedParts valve;
    name_parts(v, valve);
    std::set<LinkId> valve_links;
    for (const auto& l : valve.links) valve_links.insert(l.link);
    check(valve.chambers.size() == 6 && valve.pistons.size() == 3, "inspect: the 395's 6 chambers and 3 pistons");
    check(valve_links.size() == valve.links.size() && valve.links.size() == 16, "inspect: the 395's 16 links, each once");
    // Every name in the list the translations are checked by.
    std::set<std::string> listed;
    for (const char* name : part_names()) listed.insert(name);
    bool all = true;
    for (const auto* named : {&parts, &valve}) {
        for (const auto& c : named->chambers) all = all && listed.contains(c.name);
        for (const auto& p : named->pistons) all = all && listed.contains(p.name);
        for (const auto& l : named->links) all = all && listed.contains(l.name);
    }
    check(all, "inspect: every device's name is in part_names()");
}

// The devices' parameters as data (params.hpp): every key once, each read
// back as set, in its file unit.
void test_params() {
    DeviceSet set;
    auto params = parameters(set);
    std::set<std::string> keys;
    bool unique = true, sections = true, round = true, origins = true;
    for (auto& p : params) {
        unique = keys.insert(p.key).second && unique;
        const auto dot = p.key.find('.');
        sections = sections && dot != std::string::npos &&
                   std::find(std::begin(device_sections), std::end(device_sections), p.key.substr(0, dot)) != std::end(device_sections);
        origins = origins && static_cast<int>(p.origin) >= 1 && static_cast<int>(p.origin) <= 5;
        const double before = p.get();
        p.set(before);
        round = round && std::abs(p.get() - before) <= 1e-9 * (std::max)(1.0, std::abs(before));
    }
    std::printf("parameters: %zu\n", params.size());
    check(params.size() > 150, "every device's numbers are parameters");
    check(unique, "each key once");
    check(sections, "each key in a section");
    check(origins, "each has an origin class 1-5");
    check(round, "each reads back as set");
    // In the file's unit: hole 32 of 0.55 mm is the 1983 bore's area; ЗР in litres.
    for (auto& p : params) {
        if (p.key == "vr483.hole_32.bore") p.set(0.55);
        if (p.key == "car.reservoir") p.set(55.0);
        if (p.key == "car.joint.obstruction") p.set(100.0);
    }
    check(std::abs(set.vr483.hole_32.area - pi * 0.25 * 0.55e-3 * 0.55e-3) < 1e-12, "a bore in mm sets the orifice's area");
    check(std::abs(set.car.reservoir - 0.055) < 1e-12, "a volume in litres");
    check(std::abs(set.car.joint_obstruction - 100000.0) < 1e-6, "kPa*s/kg");
    // The joint's wear: 1 + wear·leak², the two cars' mean.
    const CarDef def;
    check(std::abs(joint_obstruction(def, 0.0, def, 0.0) - def.joint_obstruction) < 1e-9, "unworn joints: the base obstruction");
    const double worn = joint_obstruction(def, 0.4, def, 0.2);
    check(std::abs(worn - def.joint_obstruction * (1.0 + def.joint_wear * 0.5 * (0.16 + 0.04))) < 1e-6, "worn joints: 1 + wear * mean of leak^2");
}

int main() {
    if (const char* what = std::getenv("OPENRTS_PNEU_PROBE")) {
        probe(what);
        return 0;
    }
    test_charge();
    test_softness();
    test_step_and_curve();
    test_filling();
    test_release_modes();
    test_train();
    test_inspection();
    test_params();
    if (failures) {
        std::cerr << failures << " pneumatics car checks failed" << std::endl;
        return 1;
    }
    std::cerr << "pneumatics car tests passed" << std::endl;
    return 0;
}
