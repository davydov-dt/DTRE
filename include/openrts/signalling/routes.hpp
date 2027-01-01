// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The route table of a finished track graph
// (docs/native-signalling-implementation.md, "The derivation", step 8): the
// signals' links (the sections before and past each, the next signal), the
// crossovers' pairs of switches, and every route found by walking the track
// from each signal. One function and one set of rules for a line drawn by
// hand (plan.hpp) and for a real route's stations (route_infrastructure.hpp):
// the graph is all it reads.
//
// The rules, as the versions of canonical.hpp name them:
// - a train route runs from an entry, exit or route signal to the next exit
//   or route signal the same way, its last section a track (a reception), or
//   to the station's border (a departure);
// - a shunting route runs from an exit, route or shunting signal to the next
//   shunting signal the same way, onto a track, or to a track's end;
// - toward a stretch a shunting route ends behind the shunting signal of the
//   throat's boundary; where none stands there is no route (rules 5);
// - the station's border is a block section, or a section of another station.
//
// Several ways between the same two ends are variants: the main one (the
// fewest switches on the minus, then the shortest) comes first and keeps the
// plain name, the others are numbered. A walk is dropped once it has taken
// more diverging switches than the best way to the place it has reached,
// by more than `variant_slack`: a big yard's ladders give thousands of ways
// between two signals, and no dispatcher sets the thousandth.

#include <openrts/signalling/infrastructure.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace openrts::signalling {

struct RouteSearch {
    std::uint32_t max_edges = 64;       // a route's path
    std::uint32_t max_variants = 3;     // between two ends: the main way and the next best
    std::uint32_t variant_slack = 2;    // diverging switches a walk may take over the best way to where it is
    std::uint32_t max_visits = 64;      // of one piece of track from one signal (a guard against a runaway walk)
    std::int64_t max_crossover_mm = 0;  // two switches joined minus to minus by no more track are a crossover; 0: any
    // A reception onto a track trains leave the other way only (a signal for trains at its near end and none
    // at its far one), to that far end: where a shunting signal with a red light or a buffer stands, and
    // elsewhere where the route's database has such a route (Infrastructure::open_tracks). The installed
    // routes have such tracks, a yard's or a terminus's (a dispatcher among the testers, 2026-12-27: no
    // route from НМ32 onto tracks 14 to 26). Off for the lines made by hand and in the texts of before.
    bool open_ends = false;
};

struct RouteSearchReport {
    struct Station {
        std::size_t receptions = 0, departures = 0, shunting = 0;
        std::size_t variants = 0;         // of them, beyond the main ways
        std::size_t variants_dropped = 0; // found and not kept (past max_variants)
        std::size_t walks_dropped = 0;    // walks cut by the slack or the guard
        std::size_t most_ways = 0;        // the most ways found between one pair of ends
        std::string most_ways_route;      // its name
    };
    std::vector<Station> stations; // by StationId
    std::size_t pairs = 0;         // crossovers
};

// Fills the signals' links, the switches' pairs and the routes (in.routes and
// each station's list) of a graph whose nodes, edges, sections, switches,
// signals, stations and stretches stand. Returns what is wrong, or nothing.
// Infrastructure::finish() is the caller's to call after it.
[[nodiscard]] std::string find_routes(Infrastructure& infra, const RouteSearch& search = {}, RouteSearchReport* report = nullptr);

} // namespace openrts::signalling
