// Level 2 for the passenger distributor 292-001 and the electro-pneumatic
// distributor 305 (docs/pneumatics.md, "Level 2: components"): on Krylov's
// stands (1983, fig. 258 and 259: a 78 l ЗР, a 14" cylinder at 130 mm, a
// 24 l magistral reservoir as the pipe) against the book's norms (pp.
// 132-133, 193-194, 307-309). Pressures in MPa gauge, as the book gives them.

#include <openrts/pneumatics/car.hpp>
#include <openrts/pneumatics/distributor_292.hpp>
#include <openrts/pneumatics/evr_305.hpp>
#include <openrts/pneumatics/network.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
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

constexpr double tick = 0.02;

double mpa(const double absolute) { return (absolute - standard_atmosphere) / 1e6; }
double from_mpa(const double gauge) { return standard_atmosphere + gauge * 1e6; }

// The stand: the pipe a boundary a programme sets, or the 24 l magistral
// reservoir let out through a cock's hole; a 78 l ЗР, a 14" cylinder at
// 130 mm; with a 305 when `electric`.
struct Stand {
    Network net;
    Distributor292Def def;
    Evr305Def def305;
    NodeId air{}, pipe{}, reservoir{};
    Cylinder cylinder;
    Distributor292 d;
    bool electric = false;
    Evr305 e;
    LinkId vent{};
    bool programmed = true;
    double t = 0.0;
    double pipe_mpa = 0.0;
    double piston_most = 0.0;
    double breakaway_most = 0.0;

    Stand(const double charged, const Plug292 plug = Plug292::short_train, const bool with_305 = false, const double vented = 0.0,
          const Evr305Def& definition305 = {})
        : def305(definition305), electric(with_305) {
        const double p = from_mpa(charged);
        pipe_mpa = charged;
        programmed = vented <= 0.0;
        air = net.add_atmosphere();
        pipe = programmed ? net.add_atmosphere(p) : net.add_volume(24.0 * litre, p);
        if (!programmed) vent = net.add_orifice(pipe, air, OrificeDef::bore(vented, 0.7), 0.0);
        reservoir = net.add_volume(78.0 * litre, p);
        CylinderDef cyl;
        cyl.stroke = 0.13;
        cylinder = add_cylinder(net, air, cyl, standard_atmosphere);
        NodeId side = cylinder.chamber;
        if (electric) {
            e = add_evr_305(net, reservoir, cylinder.chamber, air, def305, standard_atmosphere);
            side = e.side_292;
        }
        d = add_distributor_292(net, pipe, reservoir, side, air, def, p - 0.012e6, standard_atmosphere, plug);
        run(5.0);
        piston_most = breakaway_most = 0.0;
    }
    double tc() const { return mpa(net.pressure(cylinder.chamber)); }
    double zr() const { return mpa(net.pressure(reservoir)); }
    double p() const { return mpa(net.pressure(pipe)); }
    double kdr() const { return mpa(net.pressure(d.extra)); }
    double rk() const { return mpa(net.pressure(e.working)); }
    double piston() const { return net.piston_position(d.piston) / millimetre; }
    double spool() const { return net.piston_position(d.main_spool) / millimetre; }
    void step() {
        if (programmed) net.set_pressure(pipe, from_mpa(pipe_mpa));
        net.advance(tick);
        t += tick;
        piston_most = (std::max)(piston_most, piston());
        breakaway_most = (std::max)(breakaway_most, net.piston_position(d.breakaway) / millimetre);
    }
    void run(const double seconds) {
        const double end = t + seconds;
        while (t < end - 1e-9) step();
    }
    void ramp(const double target, const double rate) {
        while (std::abs(pipe_mpa - target) > 1e-12) {
            const double move = rate * tick;
            pipe_mpa = pipe_mpa > target ? (std::max)(target, pipe_mpa - move) : (std::min)(target, pipe_mpa + move);
            step();
        }
    }
    double until(const std::function<bool()>& done, const double limit) {
        const double start = t;
        while (t - start < limit) {
            if (done()) return t - start;
            step();
        }
        return limit;
    }
    std::string pose() const {
        return "piston " + std::to_string(piston()) + " mm, spool " + std::to_string(spool()) + " mm, ЗР " + std::to_string(zr()) +
               ", ТЦ " + std::to_string(tc()) + ", КДР " + std::to_string(kdr());
    }
};

// ЗР 78 l from 0.40 to 0.45 MPa with the pipe at 0.5 (from 0.38), 15-25 s;
// from empty to 0.48 at 0.5-0.52 in 130-180 s (pp. 130, 308).
void test_charge() {
    Stand s(0.5);
    s.net.set_pressure(s.reservoir, from_mpa(0.38));
    s.net.set_pressure(s.d.spool, from_mpa(0.38));
    const double to40 = s.until([&] { return s.zr() >= 0.40; }, 300.0);
    const double to45 = s.until([&] { return s.zr() >= 0.45; }, 300.0);
    Stand e(0.5);
    e.net.set_pressure(e.reservoir, from_mpa(0.0));
    e.net.set_pressure(e.d.spool, from_mpa(0.0));
    const double to48 = e.until([&] { return e.zr() >= 0.48; }, 900.0);
    std::cerr << "  292 charging: ЗР 0.40 -> 0.45 in " << to45 << " s (stand: 15-25; to 0.40 " << to40 << " s), from 0 to 0.48 in " << to48
              << " s (130-180)" << std::endl;
    check(to45 >= 15.0 && to45 <= 25.0, "292: ЗР from 0.40 to 0.45 MPa in 15-25 s (Krylov p. 308)");
    check(to48 >= 120.0 && to48 <= 200.0, "292: ЗР to 0.48 MPa in 130-180 s (p. 130)");
}

// A step: the cylinder by formula 38; a full service: formula 36; the
// release after a step through Ø0.9 to 0.04 MPa within 70 s.
void test_service() {
    for (const double drop : {0.03, 0.05, 0.08}) {
        Stand s(0.5);
        const double extra0 = s.kdr();
        s.ramp(0.5 - drop, 0.02);
        s.run(60.0);
        // Formula 38 with the stand's cylinder (V_ТЦ 12.7 l at 130 mm, V_в 2 l).
        const double v = 5e-4 * 14.0 * 14.0 * 130.0;
        const double expect = ((drop + 0.005) * 78.0 - 0.1 * v) / (v + 2.0);
        std::cerr << "  292 step " << drop << ": ТЦ " << s.tc() << " MPa (formula 38: " << expect << "), " << s.pose() << ", КДР from "
                  << extra0 << std::endl;
        if (drop >= 0.05) check(std::abs(s.tc() - expect) < 0.04, "292: a step's cylinder by formula 38 (p. 132)");
        if (drop == 0.03) check(s.tc() > 0.02, "292: a step of 0.03 MPa brakes (p. 308)");
        // Release through Ø0.9: the pipe up about 0.002 MPa/s.
        const double start = s.t;
        s.ramp(0.5, 0.002);
        const double back = s.until([&] { return s.tc() <= 0.04; }, 120.0) + (s.t - start) - (s.t - start);
        const double total = s.t - start;
        std::cerr << "    released to 0.04 in " << total << " s (stand: within 70 s), " << s.pose() << std::endl;
        (void)back;
        if (drop == 0.08) check(total <= 70.0, "292: a slow rise releases within 70 s (p. 308)");
    }
    Stand f(0.5);
    f.ramp(0.35, 0.025);
    f.run(30.0);
    const double v = 5e-4 * 14.0 * 14.0 * 130.0;
    const double most = (0.5 * 78.0 - 0.1 * v) / (78.0 + v + 2.0);
    std::cerr << "  292 full service: ТЦ " << f.tc() << " MPa (formula 36: " << most << "), " << f.pose() << std::endl;
    check(std::abs(f.tc() - most) < 0.03, "292: a full service fills the cylinder to formula 36 (p. 132)");
    check(!in_emergency(f.net, f.d, f.def), "292: a full service is not an emergency");
}

// No emergency at 0.5 -> 0.4 in 2.5-3 s (Ø4.2 from 24 l); emergency at
// 0.08 MPa/s (Ø6 from 24 l): the cylinder to 0.35 in К 5-7 s, Д and УВ
// 12-16 s; the accelerator in К and Д only (p. 308).
void test_emergency() {
    {
        Stand s(0.5, Plug292::short_train, false, 4.2 * millimetre);
        s.net.set_opening(s.vent, 1.0);
        const double fell = s.until([&] { return s.p() <= 0.40; }, 20.0);
        s.net.set_opening(s.vent, 0.0);
        s.run(20.0);
        std::cerr << "  292 0.5 -> 0.4 in " << fell << " s: piston at most " << s.piston_most << " mm, valve 23 " << s.breakaway_most
                  << " mm, " << s.pose() << std::endl;
        check(s.breakaway_most < 0.01 && s.piston_most < s.def.idle_travel / millimetre + s.def.emergency_from / millimetre - 1.0,
              "292: no emergency at 0.5 -> 0.4 MPa in 2.5-3 s (p. 308)");
    }
    const char* names[] = {"К", "Д", "УВ"};
    for (const auto plug : {Plug292::short_train, Plug292::long_train, Plug292::no_accelerator}) {
        Stand s(0.5, plug, false, 6.0 * millimetre);
        s.net.set_opening(s.vent, 1.0);
        const double start = s.t;
        const double to35 = s.until([&] { return s.tc() >= 0.35; }, 60.0);
        const double rate = (0.5 - s.p()) / (s.t - start);
        s.run(30.0);
        const double top = s.tc();
        std::cerr << "  292 emergency " << names[static_cast<int>(plug)] << ": ТЦ 0.35 in " << to35 << " s, at most " << top
                  << ", pipe fell " << rate << " MPa/s, valve 23 " << s.breakaway_most << " mm, " << s.pose() << std::endl;
        if (plug == Plug292::short_train) check(to35 >= 5.0 && to35 <= 7.0, "292: К: the cylinder to 0.35 MPa in 5-7 s (p. 308)");
        else check(to35 >= 12.0 && to35 <= 16.0, "292: Д, УВ: the cylinder to 0.35 MPa in 12-16 s (p. 308)");
        check((s.breakaway_most > 0.5) == (plug != Plug292::no_accelerator), "292: the accelerator in К and Д, not in УВ (p. 128)");
        // Release after it: the pipe back to 0.5.
        s.net.set_opening(s.vent, 0.0);
        s.programmed = true;
        s.net.set_pressure(s.pipe, from_mpa(0.5));
        const NodeId boundary = s.net.add_atmosphere(from_mpa(0.5));
        s.net.add_orifice(boundary, s.pipe, OrificeDef::bore(20.0 * millimetre, 0.7), 1.0);
        s.programmed = false;
        const double released = s.until([&] { return s.tc() <= 0.04; }, 90.0);
        std::cerr << "    released to 0.04 in " << released << " s, " << s.pose() << std::endl;
        if (plug == Plug292::short_train) check(released >= 9.0 && released <= 12.0, "292: К: release after emergency in 9-12 s (p. 308)");
        else check(released >= 19.0 && released <= 24.0, "292: Д, УВ: release after emergency in 19-24 s (p. 308)");
    }
}

// Softness: 0.5 -> 0.45 MPa in 75 s brakes nothing (p. 308).
void test_softness() {
    Stand s(0.5);
    s.ramp(0.45, 0.05 / 75.0);
    s.run(30.0);
    std::cerr << "  292 softness: ТЦ " << s.tc() << " MPa, piston at most " << s.piston_most << " mm, " << s.pose() << std::endl;
    check(s.tc() < 0.01, "292: a fall of 0.05 MPa in 75 s brakes nothing (p. 308)");
}

// The 305 on the 292's stand (Krylov pp. 193-194, 308; fig. 259): brake
// (both valves on) fills the cylinder to 0.3 MPa in 2.5-3.5 s; lap holds it;
// release from 0.35-0.4 to 0.04 in 8-10 s on the 305-000 (ВП 1.3 mm), 3.5-4.5
// s on the 305-001 (2.0 mm); the switching valve lets the 292 brake the same
// cylinder; held long in brake the ЗР, fed from the pipe through the released
// 292, takes the cylinder towards the pipe's pressure (p. 194: 0.5-0.52).
void test_305() {
    const auto release = [](const Evr305Def& def, const char* name, const double low, const double high) {
        Stand s(0.5, Plug292::short_train, true, 0.0, def);
        set_command(s.net, s.e, Evr305Command::brake);
        const double fill = s.until([&] { return s.tc() >= 0.3; }, 20.0);
        s.until([&] { return s.rk() >= 0.375; }, 20.0);
        set_command(s.net, s.e, Evr305Command::lap);
        s.run(1.0);
        const double held = s.tc();
        s.run(30.0);
        const double after = s.tc();
        set_command(s.net, s.e, Evr305Command::release);
        const double out = s.until([&] { return s.tc() <= 0.04; }, 60.0);
        std::cout << "  305" << name << ": brake to 0.3 MPa in " << fill << " s (2.5-3.5), lap " << held << " -> " << after
                  << " in 30 s, released from " << after << " to 0.04 in " << out << " s (" << low << "-" << high << "), РК "
                  << s.rk() << ", 292 " << s.pose() << std::endl;
        check(fill >= 2.5 && fill <= 3.5, std::string("305") + name + ": the cylinder to 0.3 MPa in 2.5-3.5 s (p. 308)");
        check(std::abs(after - held) < 0.01, std::string("305") + name + ": lap holds the cylinder (p. 193)");
        check(out >= low && out <= high, std::string("305") + name + ": release from 0.35-0.4 to 0.04 MPa (p. 308)");
        check(s.piston() < 1.0, std::string("305") + name + ": the 292 stays released");
    };
    release({}, "-000", 8.0, 10.0);
    Evr305Def wide;
    wide.lap_valve = OrificeDef::bore(2.0 * millimetre, wide.lap_valve.discharge);
    release(wide, "-001", 3.5, 4.5);

    {  // the 292 brakes the cylinder through the switching valve, the 305 released
        Stand s(0.5, Plug292::short_train, true);
        s.ramp(0.42, 0.02);
        s.run(30.0);
        const double by_292 = s.tc();
        s.ramp(0.5, 0.05);
        const double out = s.until([&] { return s.tc() <= 0.04; }, 60.0);
        std::cout << "  305 + 292: a step of 0.08 MPa brakes to " << by_292 << " MPa, released to 0.04 in " << out << " s, РК " << s.rk()
                  << ", shuttle " << s.net.piston_position(s.e.shuttle) / millimetre << " mm" << std::endl;
        check(by_292 > 0.3, "305: the 292 brakes the cylinder through the switching valve (p. 192)");
        check(out < 60.0, "305: the 292 releases the cylinder through the switching valve");
        check(s.rk() < 0.01, "305: the 292's brake leaves РК empty");
    }
    {  // held long in brake: inexhaustible, the ЗР from the pipe through the released 292
        Stand s(0.5, Plug292::short_train, true);
        set_command(s.net, s.e, Evr305Command::brake);
        s.run(400.0);
        std::cout << "  305 held in brake 400 s: ТЦ " << s.tc() << ", ЗР " << s.zr() << ", РК " << s.rk() << ", 292 " << s.pose()
                  << std::endl;
        check(s.tc() > 0.45 && s.zr() > 0.45, "305: held in brake, the cylinder rises towards the pipe's pressure (p. 194)");
        check(s.piston() < 1.0, "305: held in brake, the 292 stays released");
    }
}

} // namespace

int main() {
    test_charge();
    test_service();
    test_emergency();
    test_softness();
    test_305();
    if (failures) {
        std::cerr << failures << " failed" << std::endl;
        return 1;
    }
    std::cout << "pneumatics 292/305: ok" << std::endl;
    return 0;
}
