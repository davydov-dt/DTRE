// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Diamond crossings (глухие пересечения): two tracks crossing at grade with
// no switch between them. RTS routes' track databases rarely mark them (no
// CrossoverItem), so they are found by the geometry: two TDB vector nodes
// whose centre lines cross in plan, not by a junction they share (two
// nodes off one junction that meet within the fouling distance of it are
// that switch's legs, covered by its section), at the same height (a flyover or a bridge over a track is not a diamond), both
// joined to the rest of the track (a turntable's diameters cross at its
// centre, but no route runs over them). Where a route has CrossoverItems,
// their pairs are diamonds too.
//
// Over a diamond only one train may go at a time. Each side's span is the
// part of its track that fouls the other: as far as the other track's axis
// is nearer than 4.1 m (the fouling rule of turnouts, track/turnout.hpp
// `spacing`: two vehicles of the 3.4 m CIS gauge on axes 4.1 m apart keep
// 0.7 m between them). For straight tracks crossing at an angle θ that is
// 4.1 / sin θ either way of the crossing point: 37 m for a 1/9 diamond,
// 4.1 m for a square one. The interlocking cuts its edges at the spans'
// ends and keeps the two spans' edges as a crossing: a route over one side
// is not set while a route holds or a train stands on the other
// (signalling/route_infrastructure.cpp, Infrastructure::crossings); the
// server's own routes and the paths' reservations refuse a way over one span
// while the other is held or under a train (server/game_server.cpp,
// simulation/dispatcher.cpp).
// See docs/native-signalling-implementation.md, "Diamonds".

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace openrts::simulation {

class TrackNetwork;

struct DiamondOptions {
    // The centre lines within this of height where they cross in plan: one level. A bridge or a flyover
    // over a track stands 6 m and more above it; at a real diamond the database's heights agree within
    // centimetres.
    double height_m = 1.5;
    // The fouling rule: two tracks' axes nearer than this foul each other (4.1 m in the CIS).
    double spacing_m = 4.1;
    // Lines crossing at less than this are two tracks drawn over one another, not a diamond.
    double min_angle_deg = 1.0;
    // The longest a span runs either way of the crossing point.
    double max_half_m = 150.0;
    // The lines' step for the search.
    double sample_m = 4.0;
};

// One track of a diamond: its TDB vector node, where the other track's centre line crosses it, and the
// span of it that fouls the other track (metres along the node, cut at its ends).
struct DiamondSide {
    std::uint32_t node = 0;
    double at = 0.0;
    double from = 0.0, to = 0.0;
};

struct Diamond {
    DiamondSide side[2]; // side[0].node < side[1].node
    double angle_deg = 0.0; // between the centre lines, 0..90
    double height_m = 0.0;  // side[1]'s centre line above side[0]'s at the crossing
    // Where (side[0]'s point), MSTS tile and metres.
    std::int32_t tile_x = 0, tile_z = 0;
    double x = 0.0, y = 0.0, z = 0.0;
    bool items = false;   // the track database's CrossoverItems name it
    bool crossing = true; // the centre lines cross there (false: only the items say so)

    // 0 or 1: the side on `node`; -1 when it is neither.
    [[nodiscard]] int side_of(const std::uint32_t node) const noexcept {
        return side[0].node == node ? 0 : side[1].node == node ? 1 : -1;
    }
};

struct DiamondSearch {
    std::vector<Diamond> diamonds;
    // Crossing in plan with more than DiamondOptions::height_m between them: bridges and flyovers.
    std::vector<Diamond> flyovers;
    std::size_t shallow = 0;         // crossing at less than min_angle_deg: left out
    std::size_t item_pairs = 0;      // CrossoverItem pairs in the database
    std::size_t items_unmatched = 0; // of them, where the geometry found no crossing (taken as diamonds)
    std::size_t islands = 0;         // crossings of a track no junction joins (turntables): left out
    std::size_t switch_legs = 0;     // two nodes off one junction crossing past it, within the fouling distance (a switch's legs): left out
};

// Every diamond of the network, ordered by its first side's node and place.
[[nodiscard]] DiamondSearch find_diamonds(const TrackNetwork& network, const DiamondOptions& options = {});

// A diamond's side whose span on `node` overlaps [lo, hi] m (lo <= hi).
struct DiamondHit {
    std::size_t diamond = 0;
    int side = 0;
};
[[nodiscard]] std::vector<DiamondHit> diamonds_on(std::span<const Diamond> diamonds, std::uint32_t node, double lo, double hi);

} // namespace openrts::simulation
