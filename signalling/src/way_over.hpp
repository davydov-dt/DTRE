// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What a way over the graph has on it and beside it: the diamond and the level crossings, the flank switches, the
// joints that do not clear. The routes' lookups (plan.cpp, flanks.cpp) and those of the group signals' ways
// (group_signals.cpp) are found by the same few functions.

#include <openrts/signalling/infrastructure.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace openrts::signalling {

struct WayOver {
    std::array<const std::vector<std::uint32_t>*, 2> edges{}; // its path; a route's tail, or none
    const std::vector<SectionId>& sections;
    const std::vector<SwitchSetting>& switches;
    SectionId destination = SectionId::none;
};

// By edge: the diamond crossings with the side the edge is of; the level crossings.
using CrossingsAt = std::map<std::uint32_t, std::vector<std::pair<std::uint32_t, std::uint8_t>>>;
using RoadsAt = std::map<std::uint32_t, std::vector<RoadId>>;
[[nodiscard]] CrossingsAt crossings_at(const Infrastructure& in);
[[nodiscard]] RoadsAt roads_at(const Infrastructure& in);
[[nodiscard]] std::vector<CrossingPass> crossings_over(const Infrastructure& in, const CrossingsAt& at, const WayOver& way);
[[nodiscard]] std::vector<RoadPass> roads_over(const Infrastructure& in, const RoadsAt& at, const WayOver& way);

// By a switch and the way of it another track joins by: the trap switches that track is come onto through.
using TrapsAt = std::map<std::pair<SwitchId, bool>, std::vector<SwitchId>>;
[[nodiscard]] TrapsAt traps_at(const Infrastructure& in);
[[nodiscard]] std::vector<RouteGuard> guards_over(const Infrastructure& in, const TrapsAt& at, const WayOver& way);

// By a switch and the way of it a move takes: the sections past the joints that do not clear it.
using BesideAt = std::map<std::pair<SwitchId, bool>, std::vector<RouteBeside>>;
[[nodiscard]] BesideAt beside_at(const Infrastructure& in);
[[nodiscard]] std::vector<RouteBeside> beside_over(const Infrastructure& in, const BesideAt& at, const WayOver& way);

} // namespace openrts::signalling
