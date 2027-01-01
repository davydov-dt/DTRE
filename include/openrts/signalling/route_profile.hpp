// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A real route's speeds and grades for the interlocking's graph
// (docs/native-signalling-implementation.md, "The trainer on a real route";
// profile.hpp): read from the route's track database the way the game's own
// trains read them, no second reader:
// - the speed limits from the speed posts (simulation/speed_limits.hpp: a
//   post applies to the travel its sign faces and to the trains its flags
//   name, a post that ends a restriction gives the route's own limit back,
//   the route's limit holds where no post does), without the routes' +3 km/h;
// - the grades from the track's heights at the joints of its sections
//   (simulation/track_network.hpp: a section is of one grade).
// A station's side tracks are given 40 km/h where the posts leave more: RTS
// routes rarely post them, the limit there is the rules' own.
//
// openrts_signalling_route: it links the simulation.

#include <openrts/signalling/profile.hpp>
#include <openrts/signalling/route_line.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace openrts::simulation {
class TrackNetwork;
}

namespace openrts::signalling {

struct RouteProfileReport {
    std::size_t edges = 0;
    std::size_t edges_unbound = 0;   // with no place on the route's track: no limit, level
    std::size_t posts = 0;           // the route's limit posts
    std::size_t limit_steps = 0;     // places where a limit changes, both ways and both kinds of train
    std::size_t edges_unlimited = 0; // edges with no limit at all some way
    std::size_t side_capped = 0;     // side-track edges given the rules' 40 km/h
    std::size_t grade_steps = 0;
    std::size_t no_height = 0;       // edges whose track gives no height
    std::size_t steep = 0;           // grade elements past 40 per mille, cut to it
    int route_limit_kmh = 0;         // the route's own limit (0: it gives none)
    int least_kmh = 0, most_kmh = 0; // of all the limits
    double steepest = 0.0;           // per mille
    double ms = 0.0;
};

inline constexpr std::int32_t side_track_kmh = 40;

// `route_limit`: the route's SpeedLimit (m/s; 0: none), from its .trk.
[[nodiscard]] LineProfile route_profile(const simulation::TrackNetwork& network, const RouteLine& line, float route_limit, RouteProfileReport* report = nullptr);

} // namespace openrts::signalling
