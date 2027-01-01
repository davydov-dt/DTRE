// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The devices' parameters as data (docs/pneumatics.md, "Parameters and
// their origin", "Device data"): every number of the definitions the
// physical air builds trains with, under a key, in the unit a file gives
// it, with its origin class and source. The definitions keep SI; a
// parameter's get and set work in its file unit. The JSON5 files that
// override them are read by openrts_simulation (pneumatic_devices.hpp).

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/pneumatics/car.hpp>
#include <openrts/pneumatics/distributor_292.hpp>
#include <openrts/pneumatics/distributor_483.hpp>
#include <openrts/pneumatics/driver_valve_395.hpp>
#include <openrts/pneumatics/epk_150.hpp>
#include <openrts/pneumatics/evr_305.hpp>

namespace openrts::pneumatics {

// The five classes of "Parameters and their origin".
enum class Origin : std::uint8_t {
    passport = 1,    // a passport or drawing (the book's drawings and data)
    textbook = 2,    // a textbook or norm, with its page or clause
    tester = 3,      // a tester's estimate
    old_model = 4,   // the old openRTS model's (a fit), kept for comparison
    calibration = 5, // needs calibration: the source names what calibrates it
};

// A unit in the files: its name and the factor from its number to SI.
struct Unit {
    std::string_view name;
    double si = 1.0;
};
namespace unit {
inline constexpr Unit none{"", 1.0};
inline constexpr Unit litre{"l", 1e-3};
inline constexpr Unit millimetre{"mm", 1e-3};
inline constexpr Unit square_millimetre{"mm2", 1e-6};
inline constexpr Unit metre{"m", 1.0};
inline constexpr Unit newton{"N", 1.0};
inline constexpr Unit newton_per_metre{"N/m", 1.0};
inline constexpr Unit damping{"N*s/m", 1.0};
inline constexpr Unit kilopascal{"kPa", 1e3};
inline constexpr Unit kgf{"kgf/cm2", 1.0}; // kept as kgf/cm² (a gauge's setting)
inline constexpr Unit watt_per_kelvin{"W/K", 1.0};
inline constexpr Unit kilopascal_second_per_kilogram{"kPa*s/kg", 1e3};
inline constexpr Unit gram_per_second{"g/s", 1e-3};
inline constexpr Unit per_leak_squared{"(atm/min)^-2", 1.0};
} // namespace unit

struct Param {
    std::string key; // "vr483.holes_27.bore": the section, the device's names, dots between
    Unit unit;
    Origin origin = Origin::calibration;
    std::string_view source;
    std::function<double()> get;     // in `unit`
    std::function<void(double)> set; // in `unit`
};

// The car's parts beside its distributor (the adapter's orifices).
struct CarPartsDef {
    OrificeDef end_cock = OrificeDef::bore(33.0 * millimetre, 0.7);    // an open end cock on a free hose
    OrificeDef stop_valve = OrificeDef::bore(25.0 * millimetre, 0.7);  // a stop valve pulled
    OrificeDef release_valve = OrificeDef::bore(2.0 * millimetre, 0.7); // a 483's release valve pulled: РК to the air
    OrificeDef accelerator = OrificeDef::bore(11.0 * millimetre, 0.7); // a 292's (a 305's) accelerator
    ValveWayDef valve_way;                                             // an engine's, to its driver's valve and from it
};

// Every device the physical air builds, as one set: the built-in values,
// which files may override.
struct DeviceSet {
    CarDef car; // its distributor_483 unused: vr483 below
    CarPartsDef parts;
    Distributor483Def vr483;
    Distributor292Def vr292;
    Evr305Def evr305;
    DriverValve395Def valve395;
    Epk150Def epk150; // an engine's
};

// The sections' names, in the files' order.
inline constexpr std::string_view device_sections[] = {"car", "parts", "vr483", "vr292", "evr305", "valve395", "epk150"};

// Every parameter of `set`, pointing into it (valid while it lives), in
// the files' order.
[[nodiscard]] std::vector<Param> parameters(DeviceSet& set);

} // namespace openrts::pneumatics
