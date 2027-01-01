// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What does not hold together in a car's data (docs/car-editor.md): the
// numbers against each other and against what a wheel on a rail can hold,
// each in a sentence with the field it is about. Nothing here is a matter
// of taste: a car the physics cannot run as its file says. And the curves
// its data give: the shoes' force against the speed, the traction where no
// DLL works it out. No ImGui here: the inspector, MCP and the tests ask it.

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/simulation/train.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

enum class CarIssueKind : std::uint8_t {
    no_mass,        // nothing to move
    below_tare,     // lighter than when empty
    over_load,      // heavier than with its full load
    axle_load,      // more on an axle than any rail bears
    no_length,
    wheel_radius,   // no wheel of a railway
    brake_grip,     // the full brake holds more than the wheels do: they slide
    handbrake_grip, // the same by the handbrake
    traction_grip,  // pulls harder than the wheels hold, sanded (run by openRTS itself)
    continuous_force, // the hour-long force over the greatest
    coupler_traction, // its own pull breaks its coupler
    compressor,     // starts at no less than it stops at: the game takes a pressure of its own
    voltage,        // a range from above to below
};
inline constexpr std::size_t car_issue_kinds = 13;

struct CarIssue {
    CarIssueKind kind{};
    std::string path; // the field to look at ("mass")
    std::string text; // translated
};

// In a train of these settings: the player's own brakes (Bridge::train_settings).
[[nodiscard]] std::vector<CarIssue> check_car(const formats::WagonDefinition& car, const simulation::TrainSettings& settings);

// A DLL or a train plugin works its traction out: the file's force and
// power are not what it pulls with.
[[nodiscard]] bool drives_itself(const formats::WagonDefinition& car) noexcept;

// How many axles it has: as the game counts them for its weight
// (simulation::car_axles), an engine's own NumAxles if there are more.
[[nodiscard]] int axles_of(const formats::WagonDefinition& car) noexcept;

// A force against the speed: {km/h, N}, evenly spaced from 0.
struct CarCurve {
    std::vector<std::array<float, 2>> force;
    std::vector<std::array<float, 2>> grip; // what its wheels hold on a dry rail
    // The brake's: the speed the car's own force is said for, that force,
    // what the game takes of it (less with its limit to real stock's), what
    // it multiplies that by, and the two lines there.
    struct Stated {
        float speed{}, own{}, taken{}, factor{}, force{}, grip{};
    };
    std::optional<Stated> stated;
};
// The full brake on a dry rail in a train of these settings: the shoes'
// force as the train works it out (docs/train.md), before the wheels slide.
// None for a car without a brake force or mass.
[[nodiscard]] std::optional<CarCurve> braking_curve(const formats::WagonDefinition& car, const simulation::TrainSettings& settings);
// The full traction of an engine run by openRTS itself. None for one a DLL
// or a train plugin runs: they work it out by themselves.
[[nodiscard]] std::optional<CarCurve> traction_curve(const formats::WagonDefinition& car);

} // namespace openrts::editor
