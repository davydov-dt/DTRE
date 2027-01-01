// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The flow laws of openRTS's pneumatics (docs/pneumatics.md, "Components"):
// the gas, compressible flow through an orifice, Darcy's friction factor.

#include <cstdint>

namespace openrts::pneumatics {

// Dry air as an ideal gas (assumption A2).
struct Gas {
    double r = 287.05;          // J/(kg·K)
    double kappa = 1.4;         // cp / cv
    double viscosity = 1.81e-5; // Pa·s, at 20 °C (0: no friction, for the tests)

    [[nodiscard]] double cp() const noexcept { return kappa * r / (kappa - 1.0); }
    [[nodiscard]] double cv() const noexcept { return r / (kappa - 1.0); }
    // The isothermal speed of sound at `temperature`, m/s.
    [[nodiscard]] double isothermal_sound(double temperature) const noexcept;
    // A nozzle's critical pressure ratio (0.528 for air).
    [[nodiscard]] double critical_ratio() const noexcept;
};

enum class OrificeLaw : std::uint8_t {
    nozzle,  // Cd and the bore's area: isentropic, choked below the critical ratio
    iso6358, // sonic conductance C and critical ratio b (valve catalogues)
};

// A restriction. Near equal pressures (the downstream over the upstream
// above `laminar`) either law turns linear down to no flow (as ISO 6358-3's
// laminar region): without it the flow's slope is infinite there and small
// volumes ring.
struct OrificeDef {
    OrificeLaw law = OrificeLaw::nozzle;
    double area = 0.0;        // m², the bore's (nozzle)
    double discharge = 0.7;   // Cd (nozzle)
    double conductance = 0.0; // C, m³/(s·Pa) at the standard reference (ISO 6358)
    double critical = 0.5;    // b (ISO 6358)
    double laminar = 0.995;   // pressure ratio above which the law is linear

    // A round bore of `diameter` m with discharge coefficient `cd`.
    [[nodiscard]] static OrificeDef bore(double diameter, double cd = 0.7);
    // ISO 6358's C (m³/(s·Pa)) and b.
    [[nodiscard]] static OrificeDef iso(double conductance, double critical);
};

// ISO 6358's reference air (ISO 8778): its density and temperature.
inline constexpr double iso_reference_density = 1.185;      // kg/m³
inline constexpr double iso_reference_temperature = 293.15; // K

// The mass flow from a to b (kg/s; negative from b to a) and its slopes by
// either pressure (kg/(s·Pa)), at the upstream side's temperature.
struct FlowSlope {
    double flow = 0.0;
    double by_a = 0.0;
    double by_b = 0.0;
};
[[nodiscard]] FlowSlope orifice_flow(const OrificeDef& def, double opening, double pressure_a, double temperature_a, double pressure_b,
                                     double temperature_b, const Gas& gas) noexcept;

// Darcy's friction factor at Reynolds number `re` and the relative
// roughness: 64/Re below 2300, Haaland's above 4000, linear between.
[[nodiscard]] double darcy_factor(double re, double relative_roughness) noexcept;
// Haaland's roughness term, one for a pipe all its life, and the factor by it.
[[nodiscard]] double roughness_term(double relative_roughness) noexcept;
[[nodiscard]] double darcy_factor_with(double re, double roughness) noexcept;

} // namespace openrts::pneumatics
