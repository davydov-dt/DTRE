// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's pneumatics (docs/pneumatics.md): SI inside, gauge units only at
// the boundary. Pressures are absolute Pa; the "atm" of Russian gauges and
// of the old model is the technical atmosphere, kgf/cm², gauge.

namespace openrts::pneumatics {

inline constexpr double standard_atmosphere = 101325.0; // Pa
inline constexpr double technical_atmosphere = 98066.5; // Pa, 1 kgf/cm²
inline constexpr double bar = 100000.0;                 // Pa
inline constexpr double psi = 6894.757293168;           // Pa
inline constexpr double standard_temperature = 293.15;  // K, 20 °C
inline constexpr double litre = 1e-3;                   // m³
inline constexpr double millimetre = 1e-3;              // m
inline constexpr double pi = 3.14159265358979323846;

// Gauge kgf/cm² (the gauges' "atm") <-> absolute Pa.
[[nodiscard]] constexpr double from_kgf(const double gauge, const double atmosphere = standard_atmosphere) noexcept {
    return atmosphere + gauge * technical_atmosphere;
}
[[nodiscard]] constexpr double to_kgf(const double absolute, const double atmosphere = standard_atmosphere) noexcept {
    return (absolute - atmosphere) / technical_atmosphere;
}
// Gauge bar <-> absolute Pa.
[[nodiscard]] constexpr double from_bar(const double gauge, const double atmosphere = standard_atmosphere) noexcept {
    return atmosphere + gauge * bar;
}
[[nodiscard]] constexpr double to_bar(const double absolute, const double atmosphere = standard_atmosphere) noexcept {
    return (absolute - atmosphere) / bar;
}
// Gauge psi <-> absolute Pa.
[[nodiscard]] constexpr double from_psi(const double gauge, const double atmosphere = standard_atmosphere) noexcept {
    return atmosphere + gauge * psi;
}
[[nodiscard]] constexpr double to_psi(const double absolute, const double atmosphere = standard_atmosphere) noexcept {
    return (absolute - atmosphere) / psi;
}
// A circle's area from its diameter.
[[nodiscard]] constexpr double circle_area(const double diameter) noexcept { return 0.25 * pi * diameter * diameter; }

} // namespace openrts::pneumatics
