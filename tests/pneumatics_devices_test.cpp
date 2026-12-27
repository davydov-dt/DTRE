// openRTS's pneumatics, level 2 of docs/pneumatics.md's test plan, the
// devices: the driver's valve 395 on the stand of the norms (a 20 l УР, a
// 55 l reservoir for the brake pipe, [К] pp. 304-305) against the norms and
// textbook times. Pass or fail only on classes 1 and 2 (norms, textbook
// figures); the tester's estimates and the diagram's shapes are printed.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iostream>
#include <string>

#include <openrts/pneumatics/driver_valve_395.hpp>
#include <openrts/pneumatics/epk_150.hpp>
#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/units.hpp>

namespace {

using namespace openrts::pneumatics;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << std::endl;
    }
}

constexpr double tick = 0.05;

// The stand: the main reservoir held at 8.5 kgf/cm² (a big reservoir and
// its compressor), the brake pipe a 55 l reservoir.
struct Stand {
    Network net;
    NodeId main{}, air{}, pipe{};
    DriverValve395 valve;
    double time = 0.0;
    std::uint32_t most = 0;

    // main_volume 0: the main reservoir held at its pressure. `way`: the
    // valve on a locomotive's pipes (ValveWay), not on the stand's.
    explicit Stand(const double ur, const double pipe_pressure, const Handle395 position, const DriverValve395Def& def = {},
                   const double main_pressure = 8.5, const double main_volume = 0.0, const bool way = false) {
        main = main_volume > 0.0 ? net.add_volume(main_volume, from_kgf(main_pressure)) : net.add_atmosphere(from_kgf(main_pressure));
        air = net.add_atmosphere();
        pipe = net.add_volume(55.0 * litre, from_kgf(pipe_pressure));
        const auto pipes = way ? add_valve_way(net, main, pipe, ValveWayDef{}) : ValveWay{.main = main, .pipe = pipe};
        valve = add_driver_valve_395(net, pipes.main, pipes.pipe, air, def, from_kgf(ur), position);
    }
    void run(const double seconds, const std::function<void()>& each = {}) {
        const auto ticks = static_cast<int>(std::lround(seconds / tick));
        for (int i = 0; i < ticks; ++i) {
            net.advance(tick);
            time += tick;
            most = (std::max)(most, net.substeps());
            if (each) each();
        }
    }
    double ur() const { return to_kgf(net.pressure(valve.reservoir)); }
    double uk() const { return to_kgf(net.pressure(valve.chamber)); }
    double tm() const { return to_kgf(net.pressure(pipe)); }
    double gr() const { return to_kgf(net.pressure(main)); }
    // Seconds until `done` holds, at most `limit`; -1 if never.
    double until(const std::function<bool()>& done, const double limit) {
        const double start = time;
        const auto ticks = static_cast<int>(std::lround(limit / tick));
        for (int i = 0; i < ticks; ++i) {
            net.advance(tick);
            time += tick;
            most = (std::max)(most, net.substeps());
            if (done()) return time - start;
        }
        return -1.0;
    }
};

// Charged on the stand: II for two minutes from 5.0 everywhere.
Stand charged(const DriverValve395Def& def = {}) {
    Stand s(5.0, 5.0, Handle395::running, def);
    s.run(120.0);
    return s;
}

// II from nothing: the УР to the charging pressure in 30-40 s ([К]
// pp. 304-305, norm). The brake pipe's peak and the УК's are the diagram's
// (R04, printed).
void test_running_charge() {
    Stand s(0.0, 0.0, Handle395::running);
    double peak = 0.0, peak_at = 0.0, uk_peak = 0.0;
    double back = -1.0;
    double at6 = 0.0, at20 = 0.0, at34 = 0.0;
    const double t = s.until(
        [&] {
            if (s.tm() > peak) peak = s.tm(), peak_at = s.time;
            uk_peak = (std::max)(uk_peak, s.uk());
            if (std::abs(s.time - 6.0) < 0.5 * tick) at6 = s.tm();
            if (std::abs(s.time - 20.0) < 0.5 * tick) at20 = s.tm();
            if (std::abs(s.time - 34.0) < 0.5 * tick) at34 = s.tm();
            return s.ur() >= 4.95;
        },
        120.0);
    std::cerr << "  395 II from 0: brake pipe at 6 / 20 / 34 s: " << at6 << " / " << at20 << " / " << at34 << std::endl;
    s.run(30.0, [&] {
        if (back < 0.0 && s.tm() <= 5.05) back = s.time;
    });
    std::cerr << "  395 II from 0: УР to 4.95 in " << t << " s (norm 30-40); brake pipe peak " << peak << " at " << peak_at << " s, УК peak " << uk_peak
              << ", brake pipe back to 5.05 at " << back << " s (diagram: 7.6-7.7 at 6 s, back at 39 s); ends УР " << s.ur() << " ТМ " << s.tm()
              << ", " << s.most << " sub-steps a tick at most" << std::endl;
    check(t >= 30.0 && t <= 40.0, "395: II charges the УР from 0 to 5.0 in 30-40 s");
    // The textbook diagram, read off (low confidence): wide margins.
    check(at6 > 7.3 && at6 < 7.9 && at20 > 7.2 && at20 < 7.9 && at34 > 7.3 && at34 < 7.9 && back > 35.0 && back < 43.0,
          "395: the brake pipe's plateau while the УР charges, as the diagram");
    check(std::abs(s.ur() - 5.0) < 0.05 && std::abs(s.tm() - 5.0) < 0.05, "395: II settles the УР and the brake pipe at the charging pressure");
}

// I from nothing: the УР charges from УК fed straight from the main
// reservoir, faster than in II (R03: ≈30 s, tester, printed).
void test_release_charge() {
    Stand s(0.0, 0.0, Handle395::release);
    const double t = s.until([&] { return s.ur() >= 4.95; }, 120.0);
    std::cerr << "  395 I from 0: УР to 4.95 in " << t << " s (tester ≈30, not slower than II), brake pipe " << s.tm() << std::endl;
    check(t > 0.0 && t <= 40.0, "395: I charges the УР not slower than II");
}

// V and VA: the УР's rates ([К] pp. 102-103, 304-305, norms).
void test_service() {
    {
        Stand s = charged();
        set_handle(s.net, s.valve, Handle395::service);
        const double start = s.ur();
        const double t = s.until([&] { return s.ur() <= start - 1.0; }, 30.0);
        const double lag = s.tm() - s.ur();
        set_handle(s.net, s.valve, Handle395::lap_feed);
        const double lapped = s.ur();
        s.run(60.0);
        std::cerr << "  395 V: УР " << start << " -> -1.0 in " << t << " s (norm 4-6), brake pipe " << lag << " over it then; on IV the УР rises "
                  << s.ur() - lapped << " in 60 s ([К]: +0.2-0.3 after a full service), brake pipe " << s.tm() - s.ur() << " over it" << std::endl;
        check(t >= 4.0 && t <= 6.0, "395: V lets the УР down 1.0 in 4-6 s");
        check(s.tm() - s.ur() < 0.1 && s.tm() - s.ur() >= -0.15, "395: IV holds the brake pipe at the УР within the norm's 0.15");
    }
    {
        Stand s = charged();
        set_handle(s.net, s.valve, Handle395::slow_service);
        const double start = s.ur();
        const double t = s.until([&] { return s.ur() <= start - 0.5; }, 60.0);
        std::cerr << "  395 VA: УР " << start << " -> -0.5 in " << t << " s (norm 15-20)" << std::endl;
        check(t >= 15.0 && t <= 20.0, "395: VA lets the УР down 0.5 in 15-20 s");
    }
}

// The stabiliser: an overcharged УР from 6.0 to 5.8 in II in 80-120 s ([К]
// pp. 305, 337, norm).
void test_stabiliser() {
    Stand s(6.0, 6.0, Handle395::running);
    const double t = s.until([&] { return s.ur() <= 5.8; }, 400.0);
    s.run(600.0);
    std::cerr << "  395 stabiliser: УР 6.0 -> 5.8 in II in " << t << " s (norm 80-120), ends " << s.ur() << std::endl;
    check(t >= 80.0 && t <= 120.0, "395: the stabiliser takes an overcharge of 0.2 off in 80-120 s");
    check(std::abs(s.ur() - 5.0) < 0.05, "395: the overcharge goes down to the charging pressure");
    // ПТО-2014: overcharged to 6.3, the УР from 5.7 to 5.5 in 80-120 s.
    Stand rules(6.3, 6.3, Handle395::running);
    rules.until([&] { return rules.ur() <= 5.7; }, 400.0);
    const double t2 = rules.until([&] { return rules.ur() <= 5.5; }, 400.0);
    std::cerr << "  395 stabiliser, ПТО-2014: from 6.3, УР 5.7 -> 5.5 in " << t2 << " s (norm 80-120)" << std::endl;
    check(t2 >= 80.0 && t2 <= 120.0, "395: the stabiliser by ПТО-2014, 5.7 to 5.5 in 80-120 s");
}

// A 2 mm leak from the brake pipe in II and in IV: it falls at most 0.15
// kgf/cm² ([К] pp. 304-305, norm). On the locomotive a 5 mm one in II, by
// its gauge: where the pipe settles.
void test_leak() {
    for (const auto position : {Handle395::running, Handle395::lap_feed}) {
        Stand s = charged();
        set_handle(s.net, s.valve, position);
        s.net.add_orifice(s.pipe, s.air, OrificeDef::bore(2.0 * millimetre, 0.7), 1.0);
        double lowest = s.tm();
        s.run(60.0, [&] { lowest = (std::min)(lowest, s.tm()); });
        std::cerr << "  395 " << (position == Handle395::running ? "II" : "IV") << " with a 2 mm leak: brake pipe falls " << 5.0 - lowest
                  << " at most (norm 0.15), УР " << s.ur() << std::endl;
        check(5.0 - lowest <= 0.15, "395: a 2 mm leak takes at most 0.15 off the brake pipe");
    }
    // ПТО-2014, on the locomotive: a 5 mm leak in II, at most 0.15 off.
    Stand s = charged();
    s.net.add_orifice(s.pipe, s.air, OrificeDef::bore(5.0 * millimetre, 0.7), 1.0);
    double lowest = s.tm();
    s.run(60.0, [&] { lowest = (std::min)(lowest, s.tm()); });
    std::cerr << "  395 II with a 5 mm leak (ПТО-2014): brake pipe falls " << 5.0 - s.tm() << " (norm 0.15), " << 5.0 - lowest << " at most" << std::endl;
    check(5.0 - s.tm() <= 0.15 && 5.0 - lowest <= 0.2, "395: a 5 mm leak in II takes at most 0.15 off the brake pipe (ПТО-2014)");
}

// The relay feeds a steady leak without jerks: the brake pipe's change in a
// second over two minutes (it stuck and slipped by 0.05, its friction at
// rest over the sliding one).
void test_steady_feed() {
    for (const double hole : {1.0, 2.0}) {
        Stand s = charged();
        s.net.add_orifice(s.pipe, s.air, OrificeDef::bore(hole * millimetre, 0.7), 1.0);
        s.run(60.0);
        double low = s.tm(), high = low, most = 0.0;
        for (int second = 0; second < 120; ++second) {
            const double from = s.tm();
            s.run(1.0);
            most = (std::max)(most, std::abs(s.tm() - from));
            low = (std::min)(low, s.tm());
            high = (std::max)(high, s.tm());
        }
        std::cerr << "  395 II with a " << hole << " mm leak, two minutes: brake pipe " << low << ".." << high << ", " << most << " a second at most"
                  << std::endl;
        check(most <= 0.01, "395: II feeds a steady leak without jerks");
    }
}

// The throughput of the valve and the locomotive's pipes (ПТО-2014, app. 5,
// 7 and 8): the brake pipe open through its end cock, a 1000 l main
// reservoir falls from 6.0 to 5.0 in 9-12 s in I and in 16-20 s in II.
void test_throughput() {
    for (const auto position : {Handle395::release, Handle395::running}) {
        const bool release = position == Handle395::release;
        Stand s(5.0, 5.0, Handle395::running, {}, 6.5, 1000.0 * litre, true);
        s.run(10.0);
        set_handle(s.net, s.valve, position);
        s.net.add_orifice(s.pipe, s.air, OrificeDef::bore(33.0 * millimetre, 0.7), 1.0);
        s.until([&] { return s.gr() <= 6.0; }, 60.0);
        const double t = s.until([&] { return s.gr() <= 5.0; }, 60.0);
        std::cerr << "  395 throughput (ПТО-2014), " << (release ? "I" : "II") << ": main reservoir 1000 l 6.0 -> 5.0 in " << t << " s (norm "
                  << (release ? "9-12" : "16-20") << "), brake pipe " << s.tm() << std::endl;
        check(release ? t >= 9.0 && t <= 12.0 : t >= 16.0 && t <= 20.0,
              release ? "395: the throughput in I, 1000 l from 6.0 to 5.0 in 9-12 s (ПТО-2014)"
                      : "395: the throughput in II, 1000 l from 6.0 to 5.0 in 16-20 s (ПТО-2014)");
    }
}

// The ЭПК's breakaway valve on the driver's valve's stand ([К] pp. 306-307):
// shut, a fast charge lifts nothing; tripped in III, it lets the brake pipe
// out and seats at 0.15 +0.05 -0.02 MPa.
void test_epk() {
    Stand s(0.0, 0.0, Handle395::release);
    const auto epk = add_epk_150(s.net, s.pipe, s.air, Epk150Def{});
    double lift = 0.0;
    s.run(5.0, [&] { lift = (std::max)(lift, s.net.piston_position(epk.breakaway)); });
    check(lift == 0.0 && s.tm() > 5.0, "ЭПК: a fast charge of the pipe does not lift its breakaway valve");
    set_handle(s.net, s.valve, Handle395::lap);
    s.run(2.0);
    const double from = s.tm();
    set_tripped(s.net, epk, true);
    s.run(0.5);
    const double open = s.net.piston_position(epk.breakaway);
    const double t = s.until([&] { return s.net.piston_position(epk.breakaway) <= 0.0; }, 30.0);
    const double seats = s.tm();
    std::cerr << "  ЭПК 150 tripped in III: brake pipe " << from << ", the valve " << open * 1000.0 << " mm up, seats after " << 0.5 + t << " s at "
              << seats << " (norm 1.3-2.0)" << std::endl;
    check(open > 0.0 && t > 0.0 && seats >= 1.3 && seats <= 2.0, "ЭПК: tripped, its breakaway valve seats at 0.13-0.20 MPa");
}

// III: the leak is not fed; the УР goes down with the brake pipe through
// the check valve ([К] pp. 100, 102, textbook).
void test_lap() {
    Stand s = charged();
    set_handle(s.net, s.valve, Handle395::lap);
    s.net.add_orifice(s.pipe, s.air, OrificeDef::bore(1.0 * millimetre, 0.7), 1.0);
    s.run(60.0);
    std::cerr << "  395 III with a 1 mm leak, 60 s: brake pipe " << s.tm() << ", УР " << s.ur() << std::endl;
    check(s.tm() < 4.6 && s.ur() - s.tm() < 0.15, "395: III feeds no leak, the УР follows the brake pipe down");
}

// VI: the brake pipe's rate, at least the distributors' emergency
// threshold of 0.08 MPa/s ([К] pp. 132, 154).
void test_emergency() {
    Stand s = charged();
    set_handle(s.net, s.valve, Handle395::emergency);
    const double start = s.tm();
    s.run(1.0);
    const double first = start - s.tm();
    const double half = s.tm() <= 2.5 ? 1.0 : 1.0 + s.until([&] { return s.tm() <= 2.5; }, 30.0);
    const double t = s.until([&] { return s.tm() <= 1.0; }, 30.0);
    std::cerr << "  395 VI: brake pipe falls " << first << " in the first second (threshold 0.8), to 2.5 in " << half << " s (ПТО-2014: at most 3), to 1.0 in "
              << half + t << " s" << std::endl;
    check(first >= 0.8, "395: VI empties the brake pipe faster than the emergency threshold");
    check(half > 0.0 && half <= 3.0, "395: VI lets the brake pipe from 5.0 to 2.5 in at most 3 s (ПТО-2014)");
}

// VI's УР, through УР3, УР4 and hole 9 (testers: from 5 to nothing in 40-45
// s: printed). Its two screws: the feed valve turned, the stabiliser faster
// and slower.
void test_reservoir_and_screws() {
    {
        Stand s = charged();
        set_handle(s.net, s.valve, Handle395::emergency);
        const double half = s.until([&] { return s.ur() <= 2.5; }, 120.0);
        const double t = s.until([&] { return s.ur() <= 0.05; }, 120.0);
        std::cerr << "  395 VI: УР 5.0 -> 2.5 in " << half << " s, -> 0.05 in " << half + t << " s (testers: 40-45, a straight line)" << std::endl;
        check(half > 0.0 && t > 0.0, "395: VI empties the УР");
    }
    const DriverValve395Def def;
    {
        Stand s = charged(def);
        set_charging(s.net, s.valve, def, 5.5);
        s.run(60.0);
        check(std::abs(s.ur() - 5.5) < 0.05 && std::abs(s.tm() - s.ur()) < 0.2, "395: the feed valve turned to 5.5 charges to it");
    }
    double own = 0.0;
    for (const double pace : {1.0, 0.5, 2.0}) {
        Stand s(6.0, 6.0, Handle395::running, def);
        set_stabiliser(s.net, s.valve, def, stabiliser_setting(def, pace));
        const double t = s.until([&] { return s.ur() <= 5.8; }, 600.0);
        if (pace == 1.0) own = t;
        std::cerr << "  395 stabiliser at a pace of " << pace << ": УР 6.0 -> 5.8 in " << t << " s" << std::endl;
        check(t > 0.0 && std::abs(t * pace / own - 1.0) < 0.1, "395: the stabiliser's screw sets the overcharge's pace");
    }
}

} // namespace

int main() {
    test_running_charge();
    test_release_charge();
    test_service();
    test_stabiliser();
    test_leak();
    test_steady_feed();
    test_throughput();
    test_epk();
    test_lap();
    test_emergency();
    test_reservoir_and_screws();
    if (failures) {
        std::cerr << failures << " pneumatics device checks failed" << std::endl;
        return 1;
    }
    std::cerr << "pneumatics device tests passed" << std::endl;
    return 0;
}
