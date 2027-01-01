// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The route's level crossings between the game and the interlocking
// (docs/native-signalling-implementation.md, "Level crossings"; a dispatcher
// among the testers, 2026-12-28). road_crossings() puts them on the graph with
// their approach sections, as long as the game's own rule has them
// (simulation/crossings.hpp): the interlocking closes and opens those
// (signalling/src/road_crossings.cpp). One off the graph stays the game's;
// CrossingWatch asks its rule for the trains' places a server knows, so that a
// console tells what stands on the road.
//
// openrts_signalling_route: it links the simulation.

#include <openrts/diagram/layout.hpp>
#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/state.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace openrts::formats {
struct WorldObjectPlacement;
}
namespace openrts::simulation {
struct CrossingTrain;
class TrackNetwork;
} // namespace openrts::simulation

namespace openrts::signalling {

class CrossingWatch {
public:
    // `crossings`: the line's (RouteLine::crossings), made of `world`'s objects; `route_limit`: the
    // route's own speed limit (its .trk), m/s: the approach sections are as long as the speeds there
    // ask. The network outlives it.
    CrossingWatch(const simulation::TrackNetwork& network, std::span<const RouteCrossing> crossings, std::span<const formats::WorldObjectPlacement> world,
                  float route_limit);
    ~CrossingWatch();
    CrossingWatch(const CrossingWatch&) = delete;
    CrossingWatch& operator=(const CrossingWatch&) = delete;

    // The trains as they are now, `elapsed` seconds of the game's time after the last call.
    void step(std::span<const simulation::CrossingTrain> trains, double elapsed);
    // Those not open, by their place in `crossings` (diagram::LevelCrossing::id).
    [[nodiscard]] const diagram::CrossingStates& states() const noexcept;
    // How far before a crossing its approach section begins, metres.
    [[nodiscard]] double notice(std::size_t crossing) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The same crossings for the interlocking (Infrastructure::road_crossings), in their order. A place is the graph's edge
// under it; one with no place on the graph has none, and stays the game's own to close. A crossing with a track of a
// station is that station's.
[[nodiscard]] std::vector<RoadCrossing> road_crossings(const simulation::TrackNetwork& network, std::span<const RouteCrossing> crossings,
                                                       std::span<const formats::WorldObjectPlacement> world, const Infrastructure& infra,
                                                       const RouteBinding& binding, float route_limit);

// The branches of a switch's junction for its plus and its minus (RouteBinding::switch_ways); nothing: the
// junction does not tell the two apart.
[[nodiscard]] std::optional<std::array<std::uint32_t, 2>> switch_branches(const simulation::TrackNetwork& network, const RouteBinding& binding, std::size_t sw);

} // namespace openrts::signalling
