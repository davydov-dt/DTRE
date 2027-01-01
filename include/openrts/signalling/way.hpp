// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A way on the game's track as the interlocking takes it
// (docs/native-signalling-implementation.md, stage 1, "one route system"):
// the server's own routes (the console's `route`, the map's, a train's hand
// route, the .rtsdb segments) are ways along the track, vector nodes and
// metres; here such a way becomes what the interlocking is asked for it: the
// routes of the table that lie along it, each from the signal the way passes,
// and the switches outside every route (before the first signal, past the
// last), thrown by themselves.

#include <openrts/signalling/route_infrastructure.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace openrts::signalling {

// A stretch of one TDB vector node, run from `from` to `to` (metres along it).
struct WaySpan {
    std::uint32_t node = 0;
    double from = 0.0, to = 0.0;
};

struct Way {
    struct Step {
        RouteId route = RouteId::none; // a route of the table, or
        SwitchId sw = SwitchId::none;  // a switch no route of the way covers: thrown by itself
        bool minus = false;
    };
    std::vector<std::uint32_t> edges; // under the way, in the order run
    std::vector<std::int8_t> dirs;    // how each is run: +1 from its a to its b
    std::vector<Step> steps;          // in the way's order
    // Of `standing`, the one the way begins inside (its first step): the
    // train runs over it already, nothing is asked for it.
    RouteId under = RouteId::none;
    // A station's signal the way passes and no route of the table leaves it
    // along the way: the way cannot be set (the steps before it are listed).
    SignalId no_route = SignalId::none;
    // The edges under it do not join (a way cut for the routes at a wye, a
    // gap in the graph): nothing to ask.
    bool broken = false;
    [[nodiscard]] bool on_line() const noexcept { return !edges.empty(); }
};

// `from_signal`: the way begins at a signal (a route without a train), so
// the signal at its first joint starts its first route; a train's way begins
// at its head, past any signal there.
// `standing`: the routes locked now. A train's way that begins inside one of
// them and keeps to it as far as both go has it for its first step: the
// signals along it (shunting ones in a station's throat) start no other.
[[nodiscard]] Way way_over(const Infrastructure& in, const RouteBinding& binding, std::span<const WaySpan> spans, RouteKind kind,
                           bool from_signal, std::span<const RouteId> standing = {});

// The routes of `standing` a way runs over, in its order, when the whole of it stands set by them
// already: every station's signal it passes and every switch on it lies in one of them, run its way
// (plain track before the first, past the last and between two of them needs none). Empty: some of
// it is not set. Whatever the way's own route of the table is: a dispatcher's may go on past the
// way's end.
[[nodiscard]] std::vector<RouteId> standing_over(const Infrastructure& in, const Way& way, std::span<const RouteId> standing);

} // namespace openrts::signalling
