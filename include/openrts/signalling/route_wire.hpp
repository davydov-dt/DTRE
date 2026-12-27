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

[[nodiscard]] RouteWire route_wire(const RouteTrack& track, const simulation::Electrification& line);

} // namespace openrts::signalling
