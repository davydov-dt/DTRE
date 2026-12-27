// openRTS's pneumatics, levels 1 and 2 of docs/pneumatics.md's test plan:
// the numerical method against analytical solutions and conservation, then
// the moving parts (pistons, valves, selectors, check valves) against
// force balances, still no brake data.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <openrts/pneumatics/flow.hpp>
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

bool near_rel(const double a, const double b, const double rel) { return std::abs(a - b) <= rel * (std::max)(std::abs(a), std::abs(b)); }

double psi_of(const double r, const double kappa) {
    return std::sqrt(kappa / (kappa - 1.0) * (std::pow(r, 2.0 / kappa) - std::pow(r, (kappa + 1.0) / kappa)));
}

// The orifice laws against their formulas; the slopes against differences.
void test_orifice() {
    const Gas gas;
    const auto def = OrificeDef::bore(2.0 * millimetre, 0.7);
    const double t = standard_temperature;
    const double k = 0.7 * circle_area(0.002) * std::sqrt(2.0 / (gas.r * t));
    // Choked: two textbook forms.
    const double rc = gas.critical_ratio();
    const auto choked = orifice_flow(def, 1.0, 6e5, t, standard_atmosphere, t, gas);
    const double by_psi = k * 6e5 * psi_of(rc, gas.kappa);
    const double by_textbook =
        0.7 * circle_area(0.002) * 6e5 * std::sqrt(gas.kappa / (gas.r * t)) * std::pow(2.0 / (gas.kappa + 1.0), (gas.kappa + 1.0) / (2.0 * (gas.kappa - 1.0)));
    check(near_rel(choked.flow, by_psi, 1e-12) && near_rel(choked.flow, by_textbook, 1e-9), "choked orifice against both formulas");
    check(near_rel(rc, 0.528282, 1e-5), "air's critical ratio 0.528");
    // Unchoked.
    const auto sub = orifice_flow(def, 1.0, 6e5, t, 5e5, t, gas);
    check(near_rel(sub.flow, k * 6e5 * psi_of(5e5 / 6e5, gas.kappa), 1e-12), "unchoked orifice against the formula");
    // Backwards: the same flow negated.
    const auto back = orifice_flow(def, 1.0, 5e5, t, 6e5, t, gas);
    check(near_rel(back.flow, -sub.flow, 1e-12) && near_rel(back.by_a, -sub.by_b, 1e-12) && near_rel(back.by_b, -sub.by_a, 1e-12),
          "an orifice backwards: negated, its slopes swapped");
    // Slopes by differences: choked, unchoked, laminar.
    for (const double down : {standard_atmosphere, 5e5, 5.99e5}) {
        const auto at = orifice_flow(def, 1.0, 6e5, t, down, t, gas);
        const double h = 1.0;
        const double da = (orifice_flow(def, 1.0, 6e5 + h, t, down, t, gas).flow - orifice_flow(def, 1.0, 6e5 - h, t, down, t, gas).flow) / (2 * h);
        const double db = (orifice_flow(def, 1.0, 6e5, t, down + h, t, gas).flow - orifice_flow(def, 1.0, 6e5, t, down - h, t, gas).flow) / (2 * h);
        check(near_rel(at.by_a, da, 1e-4) && (std::abs(at.by_b - db) <= 1e-4 * std::abs(at.by_a) + 1e-14),
              "orifice slopes by differences at " + std::to_string(down));
    }
    // ISO 6358.
    const auto iso = OrificeDef::iso(5e-9, 0.3);
    const auto q = orifice_flow(iso, 1.0, 6e5, t, 3.6e5, t, gas);
    const double x = (0.6 - 0.3) / 0.7;
    check(near_rel(q.flow, 5e-9 * iso_reference_density * 6e5 * std::sqrt(iso_reference_temperature / t) * std::sqrt(1.0 - x * x), 1e-12),
          "ISO 6358 against its formula");
    check(near_rel(orifice_flow(iso, 1.0, 6e5, t, 1e5, t, gas).flow, 5e-9 * iso_reference_density * 6e5, 1e-12), "ISO 6358 choked");
    check(near_rel(darcy_factor(1000.0, 0.0), 0.064, 1e-12) && darcy_factor(1e5, 1e-3) > 0.021 && darcy_factor(1e5, 1e-3) < 0.023,
          "Darcy's factor: 64/Re, Moody's 0.022 at Re 1e5 and 1e-3");
}

// A reservoir emptied through an orifice: isothermal against the closed
// form; adiabatic (A1's bound) against its own.
void test_blowdown() {
    const Gas gas;
    const double v = 20.0 * litre, p0 = 6e5, half = 3e5, t = standard_temperature;
    const double k = 0.7 * circle_area(0.002) * std::sqrt(2.0 / (gas.r * t));
    const double tau = v / (gas.r * t * k * psi_of(gas.critical_ratio(), gas.kappa));
    const double iso_expected = tau * std::log(p0 / half);
    const double e = (gas.kappa - 1.0) / (2.0 * gas.kappa), a = gas.kappa / tau;
    const double adiabatic_expected = (std::pow(p0 / half, e) - 1.0) / (e * a);
    const auto run = [&](const Thermal thermal) {
        Network net(gas);
        const auto tank = net.add_volume(v, p0, thermal);
        const auto air = net.add_atmosphere();
        net.add_orifice(tank, air, OrificeDef::bore(0.002, 0.7));
        double time = 0.0, last = p0;
        const double tick = 0.05;
        while (time < 200.0) {
            net.advance(tick);
            time += tick;
            const double p = net.pressure(tank);
            if (p <= half) return time - tick + tick * (last - half) / (last - p);
            last = p;
        }
        return -1.0;
    };
    const double iso = run({});
    const double adiabatic = run(Thermal{.isothermal = false, .wall = t, .conductance = 0.0});
    std::cerr << "  blowdown 20 l, 6 -> 3 bar abs through 2 mm: isothermal " << iso << " s (closed form " << iso_expected << "), adiabatic "
              << adiabatic << " s (closed form " << adiabatic_expected << "): A1 empties " << (iso / adiabatic) << " times slower" << std::endl;
    check(near_rel(iso, iso_expected, 0.005), "isothermal blowdown within 0.5 % of the closed form");
    check(near_rel(adiabatic, adiabatic_expected, 0.01), "adiabatic blowdown within 1 % of the closed form");
}

// Mass: a network of reservoirs, a pipe, orifices to each other and to the
// atmosphere, an adiabatic volume, openings changed on the way.
std::vector<double> conservation_run(bool print) {
    Network net;
    const auto a = net.add_volume(20 * litre, from_kgf(5.0));
    const auto b = net.add_volume(50 * litre, from_kgf(1.0), Thermal{.isothermal = false, .conductance = 2.0});
    const auto air = net.add_atmosphere();
    const auto pipe = net.add_pipe(PipeDef{.diameter = 0.032, .length = 100.0}, from_kgf(3.0));
    const auto in = net.add_orifice(a, pipe.cells.front(), OrificeDef::bore(0.003));
    net.add_orifice(pipe.cells.back(), b, OrificeDef::bore(0.003));
    const auto leak = net.add_orifice(pipe.cells[pipe.cells.size() / 2], air, OrificeDef::bore(0.001), 0.0);
    const double initial = net.air_mass();
    for (int i = 0; i < 1200; ++i) {
        if (i == 100) net.set_opening(leak, 1.0);
        if (i == 400) net.set_opening(in, 0.3);
        if (i == 700) net.set_opening(leak, 0.0);
        net.advance(0.05);
    }
    const double drift = net.air_mass() + net.boundary_mass() - initial;
    if (print) std::cerr << "  conservation: air " << net.air_mass() << " kg, out " << net.boundary_mass() << " kg, drift " << drift << " kg" << std::endl;
    check(std::abs(drift) <= 1e-12 * initial, "mass conserved to rounding");
    check(net.floor_hits() == 0, "no mass clamped");
    return net.state();
}

// A frictionless pipe: the front's speed c = sqrt(RT), Joukowsky's flow,
// the closed end doubling it.
void test_wave() {
    Gas gas;
    gas.viscosity = 0.0;
    Network net(gas);
    const double p0 = 5e5, dp = 1e4, length = 1000.0, cell = 1.0;
    const auto pipe = net.add_pipe(PipeDef{.diameter = 0.032, .length = length, .roughness = 0.0, .cell = cell}, p0);
    const auto source = net.add_atmosphere(p0 + dp);
    net.add_line(source, pipe.cells.front(), LineDef{.segments = {{0.5 * cell, 0.032, 0.0}}});
    const double c = gas.isothermal_sound(standard_temperature);
    const double distance = length - 0.5 * cell + 0.5 * cell;
    const auto mid_face = pipe.faces[pipe.faces.size() / 2];
    double arrival = -1.0, time = 0.0, flow_sum = 0.0, tail_sum = 0.0;
    int flow_n = 0, tail_n = 0;
    double last_tail = p0;
    const double tick = 0.002;
    while (time < 5.0) {
        net.advance(tick);
        time += tick;
        const double tail = net.pressure(pipe.cells.back());
        if (arrival < 0.0 && tail >= p0 + dp) arrival = time - tick + tick * (p0 + dp - last_tail) / (tail - last_tail);
        last_tail = tail;
        if (time > 2.2 && time < 3.2) flow_sum += net.flow(mid_face), ++flow_n;
        if (arrival > 0.0 && time > arrival + 0.3 && time < arrival + 1.2) tail_sum += tail, ++tail_n;
    }
    const double expected = distance / c;
    const double joukowsky = circle_area(0.032) * dp / c;
    const double flow = flow_sum / flow_n, doubled = tail_sum / tail_n - p0;
    std::cerr << "  wave: c " << c << " m/s, front at the end " << arrival << " s (L/c " << expected << "), flow behind it " << flow
              << " kg/s (Joukowsky " << joukowsky << "), at the closed end +" << doubled << " Pa (2 dp " << 2 * dp << ")" << std::endl;
    check(near_rel(arrival, expected, 0.01), "the front arrives at L/c within 1 %");
    check(near_rel(flow, joukowsky, 0.02), "Joukowsky's flow behind the front within 2 %");
    check(near_rel(doubled, 2 * dp, 0.03), "the closed end doubles the step within 3 %");
}

// Steady flow between two held pressures through a pipe of cells.
double steady_flow(const Gas& gas, const double diameter, const double length, const double roughness, const double cell, const double p1,
                   const double p2, const double seconds) {
    Network net(gas);
    const auto pipe = net.add_pipe(PipeDef{.diameter = diameter, .length = length, .roughness = roughness, .cell = cell}, 0.5 * (p1 + p2));
    const auto in = net.add_atmosphere(p1);
    const auto out = net.add_atmosphere(p2);
    net.add_line(in, pipe.cells.front(), LineDef{.segments = {{0.5 * pipe.cell_length, diameter, roughness}}});
    net.add_line(pipe.cells.back(), out, LineDef{.segments = {{0.5 * pipe.cell_length, diameter, roughness}}});
    for (double time = 0.0; time < seconds; time += 0.05) net.advance(0.05);
    return net.flow(pipe.faces[pipe.faces.size() / 2]);
}

void test_steady() {
    const Gas gas;
    const double t = standard_temperature;
    // Laminar: isothermal Hagen–Poiseuille, q = π D⁴ (p1² − p2²) / (256 μ L R T).
    {
        const double d = 0.004, l = 10.0, p1 = 2e5 + 50.0, p2 = 2e5 - 50.0;
        const double q = steady_flow(gas, d, l, 0.0, 0.5, p1, p2, 30.0);
        const double expected = pi * std::pow(d, 4) * (p1 * p1 - p2 * p2) / (256.0 * gas.viscosity * l * gas.r * t);
        std::cerr << "  laminar 4 mm x 10 m, 100 Pa: " << q << " kg/s (Hagen-Poiseuille " << expected << ")" << std::endl;
        check(near_rel(q, expected, 0.01), "laminar flow within 1 % of Hagen-Poiseuille");
    }
    // Turbulent: the isothermal friction law (p1² − p2²) = f L G² R T / D,
    // f by Haaland at the flow's Re; and how far the law with the
    // acceleration term (2 ln p1/p2) is, the convective term left out (A3).
    {
        const double d = 0.032, l = 100.0, eps = 0.045e-3, p1 = 6e5, p2 = 5.8e5;
        const double q = steady_flow(gas, d, l, eps, 3.5, p1, p2, 60.0);
        const double area = circle_area(d);
        double g = q / area;
        for (int i = 0; i < 50; ++i) {
            const double f = darcy_factor(g * d / gas.viscosity, eps / d);
            g = std::sqrt((p1 * p1 - p2 * p2) * d / (f * l * gas.r * t));
        }
        const double f = darcy_factor(g * d / gas.viscosity, eps / d);
        const double full = std::sqrt((p1 * p1 - p2 * p2) / (gas.r * t * (f * l / d + 2.0 * std::log(p1 / p2))));
        const double mach = g / (p2 / (gas.r * t)) / gas.isothermal_sound(t);
        std::cerr << "  turbulent 32 mm x 100 m, 6 -> 5.8 bar: " << q << " kg/s (friction law " << g * area << ", with acceleration "
                  << full * area << ", Mach " << mach << ")" << std::endl;
        check(near_rel(q, g * area, 0.01), "turbulent flow within 1 % of the isothermal friction law");
    }
}

// The head of a 1 km pipe let down from 5.0 to 4.5 atm (a relay holding a
// reduction), its end closed: pressures at the head, middle and tail.
struct Trace {
    std::vector<double> head, middle, tail;
};
Trace reduction(const double cell, const double courant) {
    NetworkSettings settings;
    settings.courant = courant;
    Network net({}, settings);
    const auto pipe = net.add_pipe(PipeDef{.diameter = 0.032, .length = 1000.0, .cell = cell}, from_kgf(5.0));
    const auto relay = net.add_atmosphere(from_kgf(4.5));
    net.add_line(relay, pipe.cells.front(), LineDef{.segments = {{0.5 * pipe.cell_length, 0.032, 0.045e-3}}});
    Trace trace;
    const auto at = [&](const double x) { return pipe.cells[(std::min)(pipe.cells.size() - 1, static_cast<std::size_t>(x / pipe.cell_length))]; };
    for (int i = 0; i < 600; ++i) {
        net.advance(0.05);
        trace.head.push_back(to_kgf(net.pressure(at(0.0))));
        trace.middle.push_back(to_kgf(net.pressure(at(500.0))));
        trace.tail.push_back(to_kgf(net.pressure(pipe.cells.back())));
    }
    return trace;
}

double arrival(const std::vector<double>& tail) {
    for (std::size_t i = 1; i < tail.size(); ++i)
        if (tail[i] <= 4.95) return 0.05 * (static_cast<double>(i) + (tail[i - 1] - 4.95) / (tail[i - 1] - tail[i]));
    return -1.0;
}

double max_difference(const std::vector<double>& a, const std::vector<double>& b) {
    double worst = 0.0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) worst = (std::max)(worst, std::abs(a[i] - b[i]));
    return worst;
}

double rms_difference(const std::vector<double>& a, const std::vector<double>& b) {
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) sum += (a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(sum / static_cast<double>((std::min)(a.size(), b.size())));
}

void test_convergence() {
    const std::vector<double> cells = {14.0, 7.0, 3.5, 1.75, 0.875};
    std::vector<Trace> traces;
    for (const double cell : cells) traces.push_back(reduction(cell, 0.8));
    const auto& reference = traces.back();
    const double reference_arrival = arrival(reference.tail);
    std::cerr << "  convergence in space (1 km, head 5.0 -> 4.5 atm, 30 s; against 0.875 m): tail arrival " << reference_arrival << " s"
              << std::endl;
    std::vector<double> errors;
    for (std::size_t i = 0; i + 1 < cells.size(); ++i) {
        const auto& t = traces[i];
        const double err_arrival = std::abs(arrival(t.tail) - reference_arrival) / reference_arrival;
        const double err_max = (std::max)({max_difference(t.head, reference.head), max_difference(t.middle, reference.middle),
                                           max_difference(t.tail, reference.tail)});
        const double err_rms = (std::max)({rms_difference(t.head, reference.head), rms_difference(t.middle, reference.middle),
                                           rms_difference(t.tail, reference.tail)});
        errors.push_back(err_rms);
        char line[256];
        std::snprintf(line, sizeof line, "    cell %6.3f m: arrival %7.4f s (%.3f %%), max %.4f atm, rms %.5f atm%s", cells[i], arrival(t.tail),
                      100.0 * err_arrival, err_max, err_rms, err_arrival < 0.01 && err_max < 0.01 ? "  <- within 1 % and 0.01 atm" : "");
        std::cerr << line << std::endl;
    }
    for (std::size_t i = 0; i + 1 < errors.size(); ++i)
        if (errors[i + 1] > 0.0) std::cerr << "    observed order " << cells[i] << " -> " << cells[i + 1] << ": " << std::log2(errors[i] / errors[i + 1]) << std::endl;
    for (std::size_t i = 0; i + 1 < errors.size(); ++i) check(errors[i + 1] < errors[i], "the error falls as the cells shrink");
    // In time, at 3.5 m.
    const auto fine = reduction(3.5, 0.1);
    std::cerr << "  convergence in time (3.5 m, against Courant 0.1):";
    for (const double courant : {0.8, 0.4, 0.2}) {
        const auto t = reduction(3.5, courant);
        const double err = (std::max)({max_difference(t.head, fine.head), max_difference(t.middle, fine.middle), max_difference(t.tail, fine.tail)});
        std::cerr << " " << courant << ": " << err << " atm;";
        check(err < 0.01, "Courant " + std::to_string(courant) + " within 0.01 atm of 0.1");
    }
    std::cerr << std::endl;
}

void test_determinism_and_state() {
    const auto a = conservation_run(false);
    const auto b = conservation_run(false);
    check(a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0, "the same run twice: bit-identical states");
    // A state taken over by a network of the same topology goes on alike.
    const auto build = [](Network& net) {
        const auto x = net.add_volume(20 * litre, from_kgf(5.0));
        const auto pipe = net.add_pipe(PipeDef{.length = 50.0}, from_kgf(2.0));
        net.add_orifice(x, pipe.cells.front(), OrificeDef::bore(0.004));
    };
    Network one, two;
    build(one);
    build(two);
    for (int i = 0; i < 100; ++i) one.advance(0.05);
    check(two.set_state(one.state()), "a state taken");
    for (int i = 0; i < 100; ++i) {
        one.advance(0.05);
        two.advance(0.05);
    }
    const auto s1 = one.state(), s2 = two.state();
    check(std::memcmp(s1.data(), s2.data(), s1.size() * sizeof(double)) == 0, "a restored state goes on bit-identically");
}

void test_sleep_and_stiffness() {
    // Two volumes level out, the network sleeps; an opening wakes it.
    Network net;
    const auto x = net.add_volume(20 * litre, from_kgf(5.0));
    const auto y = net.add_volume(10 * litre, from_kgf(3.0));
    const auto link = net.add_orifice(x, y, OrificeDef::bore(0.003));
    double slept_at = -1.0;
    for (int i = 0; i < 2000 && slept_at < 0.0; ++i) {
        net.advance(0.05);
        if (net.asleep()) slept_at = 0.05 * (i + 1);
    }
    std::cerr << "  sleep: two volumes level out and sleep at " << slept_at << " s" << std::endl;
    check(slept_at > 0.0 && std::abs(net.pressure(x) - net.pressure(y)) < 5.0, "levelled out and asleep");
    net.set_opening(link, 0.5);
    check(!net.asleep(), "an opening wakes it");
    // A small chamber behind a wide hole at the tick: no overshoot.
    Network stiff;
    const auto tank = stiff.add_volume(20 * litre, 6e5);
    const auto chamber = stiff.add_volume(0.05 * litre, standard_atmosphere);
    stiff.add_orifice(tank, chamber, OrificeDef::bore(0.005));
    double last = standard_atmosphere;
    bool monotone = true, bounded = true;
    for (int i = 0; i < 40; ++i) {
        stiff.advance(0.05);
        const double p = stiff.pressure(chamber);
        monotone = monotone && p >= last - 1e-6;
        bounded = bounded && p <= stiff.pressure(tank) + 1e-6;
        last = p;
    }
    std::cerr << "  stiff: 0.05 l behind 5 mm from 20 l: " << stiff.substeps() << " sub-steps a tick, ends "
              << stiff.pressure(tank) - stiff.pressure(chamber) << " Pa apart" << std::endl;
    check(monotone && bounded && std::abs(stiff.pressure(tank) - stiff.pressure(chamber)) < 1.0, "a stiff chamber fills without overshoot");
}

// A brake cylinder filled from a reservoir: its piston goes out to the
// shoes, the air is kept while the volume grows, the end is the closed form.
void test_cylinder() {
    Network net;
    const auto reservoir = net.add_volume(78.0 * litre, from_kgf(5.0));
    const auto air = net.add_atmosphere();
    const double area = circle_area(0.356);
    const auto cylinder = net.add_volume(0.5 * litre, standard_atmosphere);
    PistonDef def;
    def.faces = {{cylinder, area}, {air, -area}};
    def.spring_rate = 6000.0;
    def.preload = 1500.0;
    def.static_friction = 200.0;
    def.sliding_friction = 150.0;
    def.damping = 2000.0;
    def.min = 0.0;
    def.max = 0.1; // the shoes
    const auto piston = net.add_piston(def);
    net.bind_volume(cylinder, piston, area);
    net.add_orifice(reservoir, cylinder, OrificeDef::bore(2.0 * millimetre, 0.7), 1.0);
    const double before = net.air_mass();
    double last_x = 0.0, touched = -1.0;
    bool monotone = true;
    std::uint32_t most = 0;
    for (int i = 0; i < 1200; ++i) {
        net.advance(0.05);
        const double x = net.piston_position(piston);
        if (x < last_x - 1e-12) monotone = false;
        if (touched < 0.0 && x >= def.max) touched = (i + 1) * 0.05;
        last_x = x;
        most = (std::max)(most, net.substeps());
    }
    const double volume = 0.5 * litre + area * def.max;
    const double end = net.air_mass() * Gas{}.r * standard_temperature / (78.0 * litre + volume);
    std::cerr << "  cylinder 356 mm from 78 l at 5.0 through 2 mm: shoes at " << touched << " s, ends " << to_kgf(net.pressure(cylinder))
              << " kgf/cm2 (closed form " << to_kgf(end) << "), volume " << net.volume(cylinder) / litre << " l, "
              << most << " sub-steps a tick at most, drift " << net.air_mass() - before << " kg" << std::endl;
    check(monotone && touched > 0.0, "a brake cylinder's piston goes out once, to the shoes");
    check(std::abs(net.air_mass() - before) <= 1e-12 * before, "the air kept while a piston moves");
    check(near_rel(net.volume(cylinder), volume, 1e-9), "the cylinder's volume follows its piston");
    check(std::abs(net.pressure(cylinder) - end) < 2.0 && std::abs(net.pressure(reservoir) - end) < 2.0, "a cylinder and its reservoir level out at the closed form");
}

// A piston on a spring, fed from a constant pressure: x of the force
// balance; held by static friction below it; no ringing at the tick.
void test_force_balance() {
    for (const double rate : {50000.0, 500.0}) {
        Network net;
        const auto supply = net.add_atmosphere(from_kgf(0.5));
        const auto air = net.add_atmosphere();
        const double area = circle_area(0.1);
        const auto chamber = net.add_volume(0.2 * litre, standard_atmosphere);
        PistonDef def;
        def.faces = {{chamber, area}, {air, -area}};
        def.spring_rate = rate;
        def.preload = 100.0;
        def.damping = 300.0;
        def.max = 1.0;
        const auto piston = net.add_piston(def);
        net.bind_volume(chamber, piston, area);
        net.add_orifice(supply, chamber, OrificeDef::bore(3.0 * millimetre, 0.7), 1.0);
        double peak = 0.0;
        for (int i = 0; i < 2400; ++i) {
            net.advance(0.05);
            peak = (std::max)(peak, net.piston_position(piston));
        }
        const double expected = (area * 0.5 * technical_atmosphere - def.preload) / rate;
        const double x = net.piston_position(piston);
        std::cerr << "  piston 100 mm on " << rate << " N/m at 0.5 kgf/cm2: x " << x * 1000.0 << " mm (balance " << (std::min)(expected, 1.0) * 1000.0
                  << " mm), peak " << peak * 1000.0 << " mm" << std::endl;
        check(near_rel(x, (std::min)(expected, def.max), 1e-3) && peak <= (std::min)(expected, def.max) * 1.001, "a piston settles at its force balance without overshoot");
    }
    // Static friction holds it.
    Network net;
    const auto supply = net.add_atmosphere(from_kgf(0.1));
    const auto air = net.add_atmosphere();
    const double area = circle_area(0.05);
    const auto chamber = net.add_volume(0.1 * litre, standard_atmosphere);
    PistonDef def;
    def.faces = {{chamber, area}, {air, -area}};
    def.static_friction = area * 0.1 * technical_atmosphere * 1.05;
    def.sliding_friction = def.static_friction * 0.8;
    def.max = 0.01;
    const auto piston = net.add_piston(def);
    net.bind_volume(chamber, piston, area);
    net.add_orifice(supply, chamber, OrificeDef::bore(2.0 * millimetre, 0.7), 1.0);
    for (int i = 0; i < 200; ++i) net.advance(0.05);
    check(net.piston_position(piston) == 0.0, "static friction holds a piston below it");
}

// A feed valve (a reducing valve): a diaphragm against a spring opens a
// poppet from 9 kgf/cm² into a leaking 20 l. It holds its set pressure,
// less its droop. Without friction it settles; with it, it sticks and slips
// within the friction's band, 2·static friction/area, and no wider.
void test_reducing_valve() {
    for (const double friction : {0.0, 2.0}) {
        Network net;
        const auto supply = net.add_atmosphere(from_kgf(9.0));
        const auto air = net.add_atmosphere();
        const auto out = net.add_volume(20.0 * litre, standard_atmosphere);
        const auto above = net.add_volume(0.3 * litre, standard_atmosphere); // over the diaphragm, joined to the output by a choke
        const double area = circle_area(0.06);
        const double set = 5.0;
        PistonDef def;
        def.faces = {{above, -area}, {air, area}};
        def.spring_rate = 20000.0;
        def.preload = -area * set * technical_atmosphere; // the spring opens it
        def.static_friction = friction;
        def.sliding_friction = 0.75 * friction;
        def.damping = 200.0;
        def.min = 0.0;
        def.max = 0.002;
        const auto diaphragm = net.add_piston(def);
        net.add_poppet(supply, out, 3.0 * millimetre, 4.0 * millimetre, diaphragm, 0.0);
        net.add_orifice(out, above, OrificeDef::bore(1.0 * millimetre, 0.7), 1.0);
        net.add_orifice(out, air, OrificeDef::bore(0.5 * millimetre, 0.7), 1.0); // a leak
        std::vector<double> tail;
        double rise = -1.0;
        std::uint32_t most = 0;
        for (int i = 0; i < 1600; ++i) {
            net.advance(0.05);
            const double p = to_kgf(net.pressure(out));
            if (rise < 0.0 && p >= set - 0.1) rise = (i + 1) * 0.05;
            if (i >= 1400) tail.push_back(p);
            most = (std::max)(most, net.substeps());
        }
        const auto [low, high] = std::minmax_element(tail.begin(), tail.end());
        const double band = 2.0 * friction / area / technical_atmosphere;
        std::cerr << "  feed valve 9 -> 5.0 kgf/cm2 into 20 l with a 0.5 mm leak, friction " << friction << " N: 4.9 at " << rise << " s, holds " << *low
                  << ".." << *high << " kgf/cm2 (friction band " << band << "), " << most << " sub-steps a tick at most" << std::endl;
        check(rise > 0.0 && *low > set - 0.1 && *high < set + band + 0.005, "a feed valve holds its set pressure less a small droop");
        check(*high - *low <= 1.1 * band + 0.0005, friction > 0.0 ? "a feed valve sticks and slips within its friction band" : "a feed valve settles without friction");
    }
}

// A handle's channels and check valves. a joins b through a handle's
// channel; b feeds c through a check valve forwards, d (higher) through one
// backwards.
void test_selector_and_check() {
    Network net;
    const auto a = net.add_volume(10.0 * litre, from_kgf(5.0));
    const auto b = net.add_volume(10.0 * litre, from_kgf(3.0));
    const auto c = net.add_volume(10.0 * litre, from_kgf(2.0));
    const auto d = net.add_volume(10.0 * litre, from_kgf(6.0));
    const auto handle = net.add_selector(3, 0);
    net.add_channel(a, b, OrificeDef::bore(2.0 * millimetre, 0.7), handle, {0.0, 1.0, 0.5});
    const double cracking = 0.1 * technical_atmosphere;
    net.add_check_valve(b, c, OrificeDef::bore(2.0 * millimetre, 0.7), cracking);
    net.add_check_valve(b, d, OrificeDef::bore(2.0 * millimetre, 0.7), cracking);
    for (int i = 0; i < 600; ++i) net.advance(0.05);
    const double first = (net.pressure(b) - net.pressure(c)) / technical_atmosphere;
    check(near_rel(net.pressure(a), from_kgf(5.0), 1e-12), "a closed channel passes nothing");
    check(first > 0.099 && first < 0.125, "a check valve forwards stops at its cracking pressure");
    net.set_position(handle, 1);
    for (int i = 0; i < 1200; ++i) net.advance(0.05);
    const double ab = net.pressure(a) - net.pressure(b);
    const double bc = (net.pressure(b) - net.pressure(c)) / technical_atmosphere;
    std::cerr << "  handle and check valves: b over c " << first << " kgf/cm2 (cracks at 0.1), then a-b " << ab << " Pa apart, b over c " << bc
              << " kgf/cm2" << std::endl;
    check(std::abs(ab) < 50.0 && bc > 0.099 && bc < 0.125, "an open channel levels, a check valve holds its cracking pressure");
    check(near_rel(net.pressure(d), from_kgf(6.0), 1e-12), "a check valve backwards passes nothing");
}

// Pistons in the state: the same run twice and a handed state go on alike.
void test_mechanics_state() {
    const auto build = [](Network& net, PistonId& piston, SelectorId& handle) {
        const auto supply = net.add_atmosphere(from_kgf(6.0));
        const auto air = net.add_atmosphere();
        const auto chamber = net.add_volume(1.0 * litre, standard_atmosphere);
        const double area = circle_area(0.2);
        PistonDef def;
        def.faces = {{chamber, area}, {air, -area}};
        def.spring_rate = 30000.0;
        def.static_friction = 100.0;
        def.sliding_friction = 80.0;
        def.max = 0.05;
        piston = net.add_piston(def);
        net.bind_volume(chamber, piston, area);
        handle = net.add_selector(2, 0);
        net.add_channel(supply, chamber, OrificeDef::bore(2.0 * millimetre, 0.7), handle, {0.0, 1.0});
        net.add_channel(chamber, air, OrificeDef::bore(2.0 * millimetre, 0.7), handle, {1.0, 0.0});
    };
    Network one, two, three;
    PistonId p1{}, p2{}, p3{};
    SelectorId h1{}, h2{}, h3{};
    build(one, p1, h1);
    build(two, p2, h2);
    build(three, p3, h3);
    for (int i = 0; i < 400; ++i) {
        const auto pos = static_cast<std::uint32_t>((i / 60) % 2);
        one.set_position(h1, pos);
        two.set_position(h2, pos);
        one.advance(0.05);
        two.advance(0.05);
        if (i == 150) three.set_state(two.state());
        if (i > 150) {
            three.set_position(h3, pos);
            three.advance(0.05);
        }
    }
    check(one.state() == two.state(), "pistons: the same run twice, bit-identical");
    check(three.state() == two.state(), "pistons: a handed state goes on bit-identically");
}

} // namespace

// A pusher closes its gap and pushes a preloaded piston; a valve opened by
// the travel between them; a spring that engages at a travel. Each at its
// force balance in closed form.
void test_contact() {
    const double area = circle_area(0.05);
    for (const double force : {40.0, 80.0, 160.0}) {
        Network net;
        const auto supply = net.add_atmosphere(standard_atmosphere + force / area);
        const auto air = net.add_atmosphere();
        const auto box = net.add_volume(1.0 * litre, standard_atmosphere);
        PistonDef pusher;
        pusher.faces = {{supply, area}, {air, -area}};
        pusher.spring_rate = 10000.0;
        pusher.damping = 300.0;
        pusher.max = 0.02;
        PistonDef pushed;
        pushed.springs = {{.rate = 20000.0, .preload = 50.0, .from = 0.0}};
        pushed.damping = 300.0;
        pushed.max = 0.02;
        const auto a = net.add_piston(pusher);
        const auto b = net.add_piston(pushed);
        net.add_contact(a, b, 0.005);
        const auto valve = net.add_valve(box, air, OrificeDef::bore(1.0 * millimetre, 0.7), a, 0.0049, 1000.0, 1.0, b);
        PistonDef staged;
        staged.faces = {{supply, area}, {air, -area}};
        staged.spring_rate = 5000.0;
        staged.springs = {{.rate = 10000.0, .preload = 20.0, .from = 0.004}};
        staged.damping = 300.0;
        staged.max = 0.05;
        const auto c = net.add_piston(staged);
        for (int i = 0; i < 400; ++i) net.advance(0.05);
        // Alone below 50 N; against the held piston to 100 N; then both:
        // F = 10000·xa + 50 + 20000·(xa − 0.005).
        const double xa = force < 50.0 ? force / 10000.0 : force < 100.0 ? 0.005 : (force + 50.0) / 30000.0;
        const double xb = (std::max)(0.0, xa - 0.005);
        // 5000·x up to 4 mm (20 N), then 15000·x − 20.
        const double xc = force / 5000.0 < 0.004 ? force / 5000.0 : (force + 20.0) / 15000.0;
        const double open = std::clamp((xa - xb - 0.0049) * 1000.0, 0.0, 1.0);
        std::cerr << "  contact at " << force << " N: pusher " << net.piston_position(a) * 1000.0 << " mm (" << xa * 1000.0 << "), pushed "
                  << net.piston_position(b) * 1000.0 << " mm (" << xb * 1000.0 << "), valve " << net.opening(valve) << " (" << open
                  << "), staged spring " << net.piston_position(c) * 1000.0 << " mm (" << xc * 1000.0 << ")" << std::endl;
        check(std::abs(net.piston_position(a) - xa) < 2e-6 && std::abs(net.piston_position(b) - xb) < 2e-6,
              "a pusher and the piston it pushes settle at their joint balance");
        check(std::abs(net.opening(valve) - open) < 3e-3, "a valve opens by the travel between two pistons");
        check(std::abs(net.piston_position(c) - xc) < 2e-6, "a spring engages at its travel");
    }
}

// A valve the air holds on its seat (Spring::load): the piston lifts it once
// its force passes the spring's preload and the air's over the seat, on the
// other side the air's alone. In closed form; set springs keep their loads.
void test_loaded_seat() {
    const double area = circle_area(0.1), seat = circle_area(0.018);
    for (const double under : {6.0, 9.0}) {
        for (const double excess : {-0.5, 0.5}) { // N over what holds the valve
            for (const bool down : {true, false}) {
                Network net;
                const auto air = net.add_atmosphere();
                const auto main = net.add_atmosphere(from_kgf(under));
                const auto pipe = net.add_atmosphere(from_kgf(5.0));
                const double hold = down ? 100.0 + seat * (under - 5.0) * technical_atmosphere : seat * 5.0 * technical_atmosphere;
                const auto chamber = net.add_atmosphere(from_kgf(5.0) + (down ? 1.0 : -1.0) * (hold + excess) / area);
                const std::vector<Spring> springs{{.rate = 5000.0, .preload = 100.0, .load = {{main, seat}, {pipe, -seat}}},
                                                  {.rate = 5000.0, .below = true, .load = {{pipe, seat}, {air, -seat}}}};
                PistonDef def;
                def.faces = {{chamber, area}, {pipe, -area}};
                def.springs = springs;
                def.damping = 300.0;
                def.min = -0.002;
                def.max = 0.002;
                const auto piston = net.add_piston(def);
                for (int i = 0; i < 200; ++i) net.advance(0.05);
                net.set_springs(piston, springs);
                for (int i = 0; i < 200; ++i) net.advance(0.05);
                const double x = net.piston_position(piston);
                const double expected = excess > 0.0 ? (down ? excess : -excess) / 5000.0 : 0.0;
                const auto forces = net.piston_forces(piston);
                std::cerr << "  a loaded seat, " << under << " kgf/cm2 under the valve, " << (down ? "down" : "up") << ", " << excess
                          << " N over it: " << x * 1000.0 << " mm (" << expected * 1000.0 << ")" << std::endl;
                check(std::abs(x - expected) < 1e-7, "a piston lifts a valve off its seat past the spring's and the air's force on it");
                check(std::abs(forces.unbalanced) < 1e-3, "a loaded seat holds what presses into it");
            }
        }
    }
}

// A joint's obstruction (LineDef::obstruction, the hoses' wear): R·q/(1 +
// |q|/q0) holds back the small flows of leaks and gives way to big ones
// (R·q0 at most).
double obstructed_flow(const double dp, const double resistance) {
    Network net;
    const double p = from_kgf(5.0);
    const auto pipe = net.add_pipe(PipeDef{.diameter = 0.0343, .length = 2.0, .cell = 1.0}, p);
    const auto in = net.add_atmosphere(p + dp);
    const auto out = net.add_atmosphere(p);
    const auto joint = net.add_line(in, pipe.cells.front(), LineDef{.segments = {{0.5 * pipe.cell_length, 0.0343, 0.045e-3}}});
    net.add_line(pipe.cells.back(), out, LineDef{.segments = {{0.5 * pipe.cell_length, 0.0343, 0.045e-3}}});
    net.set_obstruction(joint, resistance, 2.91e-3);
    for (double time = 0.0; time < 20.0; time += 0.05) net.advance(0.05);
    return net.flow(joint);
}

void test_obstruction() {
    const double r = 84150.0;
    // A leak's 100 Pa: R·q/(1 + q/q0) = Δp gives q = Δp/(R − Δp/q0), 2.0 g/s.
    const double small_free = obstructed_flow(100.0, 0.0), small = obstructed_flow(100.0, r);
    const double expected = 100.0 / (r - 100.0 / 2.91e-3);
    std::printf("obstruction: 100 Pa %.2f g/s (%.2f expected, %.1f g/s without); ", small * 1e3, expected * 1e3, small_free * 1e3);
    check(std::abs(small - expected) < 0.15 * expected, "an obstruction holds a leak's flow to dp/(R - dp/q0)");
    check(small_free > 5.0 * small, "without it the same drop passes much more");
    // A charge's 5 kPa: it takes at most R·q0 (245 Pa) of the drop.
    const double big_free = obstructed_flow(5000.0, 0.0), big = obstructed_flow(5000.0, r);
    std::printf("5 kPa %.0f g/s (%.0f without)\n", big * 1e3, big_free * 1e3);
    check(big > 0.9 * big_free && big < big_free, "an obstruction gives way to a big flow");
    // The setter wakes the network only on a change, and only lines take one.
    Network net;
    const auto a = net.add_volume(0.01, from_kgf(5.0));
    const auto b = net.add_volume(0.01, from_kgf(4.0));
    bool threw = false;
    try {
        net.set_obstruction(net.add_orifice(a, b, OrificeDef::bore(0.001)), r, 2.91e-3);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "an obstruction only on a line");
}

int main() {
    test_orifice();
    test_obstruction();
    test_blowdown();
    conservation_run(true);
    test_wave();
    test_steady();
    test_convergence();
    test_determinism_and_state();
    test_sleep_and_stiffness();
    test_cylinder();
    test_force_balance();
    test_reducing_valve();
    test_selector_and_check();
    test_mechanics_state();
    test_contact();
    test_loaded_seat();
    if (failures) {
        std::cerr << failures << " pneumatics checks failed" << std::endl;
        return 1;
    }
    std::cerr << "pneumatics tests passed" << std::endl;
    return 0;
}
