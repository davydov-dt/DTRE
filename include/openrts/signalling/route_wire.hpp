// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where a route's tracks have no overhead wire, for the station diagrams' blue
// hatching (docs/native-signalling-implementation.md, "The diagram"; a tester
// 2026-12-27: a console must show the tracks that are not electrified, hatched
// blue along the whole track or part of it). The wire is what the engines have
// under it: the .electrodb's Catenary pieces by the track's vector nodes
// (simulation/electrification.hpp, docs/electrification.md).

#include <openrts/diagram/layout.hpp>
#include <openrts/signalling/derive_stations.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace openrts::simulation {
class Electrification;
}

namespace openrts::signalling {

struct RouteWire {
    diagram::WireCover cover = diagram::WireCover::unknown; // whole: an electrified route with no .electrodb
    // WireCover::parts: by the TDB vector node, the metres along it with no wire, in order; a node not
    // here has its wire over its whole length.
    std::map<std::uint32_t, std::vector<std::array<double, 2>>> bare;
};

// A gap of the wire shorter than this, metres, is no track without one: the data's gap at a switch,
// the wire's end before a buffer stop. And a wire shorter than this at a switch of a track without one,
// or alone among such tracks, is a wire's end.
inline constexpr double shortest_bare = 60.0;

// The pieces' metres with no wire (by RouteTrack::pieces, each list in order) with the scraps out:
// a gap shorter than shortest_bare, over the switches together, is closed, unless it is a whole dead end
// of its own from its switch; a wire shorter than that is taken for none where the track goes on without.
void smooth_bare(const RouteTrack& track, std::vector<std::vector<std::array<double, 2>>>& bare);

// Adds to `bare` the wire past the last fed one: `idle` are the pieces' metres under a wire in no
// electrosection. Between two fed wires that is a neutral insert, and stays a wire; one that a fed wire
// touches at one place only is how a route's author ends the wire there (Pavlovsk's Немцово: the wire of
// the track past М6 ends behind switch 8; a dispatcher among the testers, 2026-12-30), and so is one that
// none touches. One shorter than shortest_bare is the wire's end before a buffer stop.
void add_unfed(const RouteTrack& track, const std::vector<std::vector<std::array<double, 2>>>& idle, std::vector<std::vector<std::array<double, 2>>>& bare);

[[nodiscard]] RouteWire route_wire(const RouteTrack& track, const simulation::Electrification& line);

} // namespace openrts::signalling
