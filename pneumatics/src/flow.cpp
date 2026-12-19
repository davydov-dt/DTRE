#include <openrts/pneumatics/flow.hpp>

#include <algorithm>
#include <cmath>

#include <openrts/pneumatics/units.hpp>

namespace openrts::pneumatics {
namespace {

// The law's shape Ψ(r) of the pressure ratio r = downstream / upstream and
// its slope dΨ/dr: flow = K · p_up · Ψ(r).
struct Shape {
    double value = 0.0;
    double slope = 0.0;
};

Shape nozzle_raw(const double r, const double kappa) noexcept {
    const double a = 2.0 / kappa, b = (kappa + 1.0) / kappa;
    const double g = kappa / (kappa - 1.0) * (std::pow(r, a) - std::pow(r, b));
    if (g <= 0.0) return {};
    const double value = std::sqrt(g);
    const double dg = kappa / (kappa - 1.0) * (a * std::pow(r, a - 1.0) - b * std::pow(r, b - 1.0));
    return {value, dg / (2.0 * value)};
}

Shape nozzle_shape(const double r, const double kappa, const double critical, const double laminar) noexcept {
    if (r <= critical) return {nozzle_raw(critical, kappa).value, 0.0};
    if (r >= laminar) {
        const double at = nozzle_raw(laminar, kappa).value;
        const double slope = -at / (1.0 - laminar);
        return {at + slope * (r - laminar), slope};
    }
    return nozzle_raw(r, kappa);
}

Shape iso_raw(const double r, const double b) noexcept {
    const double x = (r - b) / (1.0 - b);
    const double g = 1.0 - x * x;
    if (g <= 0.0) return {};
    const double value = std::sqrt(g);
    return {value, -x / ((1.0 - b) * value)};
}

Shape iso_shape(const double r, const double b, const double laminar) noexcept {
    if (r <= b) return {1.0, 0.0};
    if (r >= laminar) {
        const double at = iso_raw(laminar, b).value;
        const double slope = -at / (1.0 - laminar);
        return {at + slope * (r - laminar), slope};
    }
    return iso_raw(r, b);
}

} // namespace

double Gas::isothermal_sound(const double temperature) const noexcept { return std::sqrt(r * temperature); }

double Gas::critical_ratio() const noexcept { return std::pow(2.0 / (kappa + 1.0), kappa / (kappa - 1.0)); }

OrificeDef OrificeDef::bore(const double diameter, const double cd) {
    return {.law = OrificeLaw::nozzle, .area = circle_area(diameter), .discharge = cd};
}

OrificeDef OrificeDef::iso(const double conductance, const double critical) {
    return {.law = OrificeLaw::iso6358, .conductance = conductance, .critical = critical, .laminar = 0.999};
}

FlowSlope orifice_flow(const OrificeDef& def, const double opening, const double pressure_a, const double temperature_a,
                       const double pressure_b, const double temperature_b, const Gas& gas) noexcept {
    if (opening <= 0.0) return {};
    const bool forward = pressure_a >= pressure_b;
    const double up = forward ? pressure_a : pressure_b;
    const double down = forward ? pressure_b : pressure_a;
    const double temperature = forward ? temperature_a : temperature_b;
    if (up <= 0.0 || temperature <= 0.0) return {};
    const double r = down / up;
    double k = 0.0;
    Shape shape;
    if (def.law == OrificeLaw::nozzle) {
        k = def.discharge * def.area * opening * std::sqrt(2.0 / (gas.r * temperature));
        shape = nozzle_shape(r, gas.kappa, gas.critical_ratio(), def.laminar);
    } else {
        k = def.conductance * opening * iso_reference_density * std::sqrt(iso_reference_temperature / temperature);
        shape = iso_shape(r, def.critical, def.laminar);
    }
    // flow = k · up · Ψ(down / up): its slopes by up and down.
    const double flow = k * up * shape.value;
    const double by_up = k * (shape.value - r * shape.slope);
    const double by_down = k * shape.slope;
    if (forward) return {flow, by_up, by_down};
    return {-flow, -by_down, -by_up};
}

double darcy_factor(const double re, const double relative_roughness) noexcept {
    const auto haaland = [relative_roughness](const double at) {
        const double x = -1.8 * std::log10(std::pow(relative_roughness / 3.7, 1.11) + 6.9 / at);
        return 1.0 / (x * x);
    };
    if (re <= 0.0) return 0.0;
    if (re < 2300.0) return 64.0 / re;
    if (re > 4000.0) return haaland(re);
    const double t = (re - 2300.0) / 1700.0;
    return (1.0 - t) * (64.0 / 2300.0) + t * haaland(4000.0);
}

} // namespace openrts::pneumatics
