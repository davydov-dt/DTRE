// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The hump yards of a line (Hump, infrastructure.hpp; docs/native-signalling-implementation.md, "The hump"): found on
// its graph, only at the stations openRTS's file of the route names (route_corrections.hpp, `humps`). By one rule:
//
//  - the hump signals: the station's shunting signals named «Г» with a number whose mast has a yellow and a green
//    lens; the track before each is an approach track;
//  - from each the ways lead on over the switches to the station's tracks. The head switch is the first one every
//    hump signal leads to that the most tracks lie behind; those are the yard's tracks, the tree behind it theirs;
//  - the section before the head switch's is the gate: a cut on it has gone;
//  - the retarders are the map's that lie on these ways; those one after another with no switch between are one
//    position. The ones in the far half of a track are those the cuts come to rest on (Hump::Brake::rest);
//  - the hump's console has the switches and the signals from the approach tracks to the first signals past the tracks.
//
// What a map has otherwise the file says: an empty object leaves all of it to the rule.

#include <openrts/signalling/infrastructure.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace openrts::core::json5 {
struct Value;
}

namespace openrts::signalling {

// A hump as the file has it; what is empty is found by the rule.
struct HumpFile {
    std::vector<std::string> signals;           // the hump signals' names
    std::string head;                           // the head switch's number
    std::string gate;                           // the gate section's name
    std::vector<std::string> tracks;            // the yard's tracks by their numbers
    std::map<std::string, std::string> pull_up; // by an approach track's number: the signal before the hump
    std::optional<std::int32_t> force;          // of every position, % of the retarders' greatest
    std::map<int, std::int32_t> force_at;       // ... of one position
    std::optional<bool> held;                   // Hump::Brake::held
    std::map<int, std::int32_t> exit;           // Hump::Brake::exit by position
    Hump::Join join;
    std::array<std::int32_t, 3> push{};         // Hump::push ...
    bool push_even = false;
    std::optional<std::int32_t> interval;       // Hump::interval
    Hump::Air air;
};

// `humps` of the file read; what is wrong with it is said in `error`.
[[nodiscard]] bool parse_humps(const core::json5::Value& value, std::map<std::string, HumpFile>& out, std::string& error);

// A retarder of the game on the line's graph: a point of one, those of the same retarder one after another.
struct RetarderPlace {
    std::uint32_t id = 0; // simulation::Retarders'
    std::uint32_t edge = no_edge;
    std::int32_t at_mm = 0;    // along the edge, from its a
    std::int32_t reach_mm = 0; // a car's centre so near it is braked, ...
    std::int32_t full_mm = 0;  // ... so near with all its force
    float force = 0.0f;        // its greatest, N
};

// The hump yards on the line; what the file names and the line has not is said in `notes`, one line each.
[[nodiscard]] std::vector<Hump> derive_humps(const std::map<std::string, HumpFile>& files, const Infrastructure& in,
                                             std::span<const RetarderPlace> retarders, std::vector<std::string>* notes = nullptr);

} // namespace openrts::signalling
