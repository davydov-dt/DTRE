// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The scene's contact lines (track/catenary.hpp) as the game's
// electrification (docs/electrification.md): the build writes them as
// <route>.electrotype and <route>.electrodb. Each stretch that carries a
// current is a section of its own with its own substation (its voltage the
// same all along), the wire on the track nodes under it from its first mast
// to its last: an electric locomotive runs under it and stops past its end.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/electrification.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/network.hpp>

namespace openrts::project {

struct Project;
struct TrackInputs;

// How they are made (part of the track scene's key when it has such lines).
inline constexpr std::uint32_t catenary_power_rule_version = 1;

struct CatenaryPower {
    formats::ElectricTypes types;
    formats::ElectroDatabase database; // no section: no line carries a current
    std::vector<std::string> notes;    // "<line's name>: <why>"
    [[nodiscard]] bool any() const noexcept { return !database.sections.empty(); }
};
[[nodiscard]] CatenaryPower catenary_power(const scene::Scene& scene, const TrackInputs& inputs, const track::BuiltTrack& built);

[[nodiscard]] bool has_catenary_power(const scene::Scene& scene);

// Why a project's build does not write them ("": it does): its own
// .electrotype or .electrodb stays as it is; a route marked Electrified
// with neither has its whole line live, and a database would leave the
// track without one dead.
[[nodiscard]] std::string catenary_power_barred(const Project& project);
// A source (as in the route: "Scenes/route.scene.json5", "x.trk") that
// may change that.
[[nodiscard]] bool catenary_power_source(std::string_view in_route);

} // namespace openrts::project
