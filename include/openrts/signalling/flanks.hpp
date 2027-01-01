// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The flank protection of routes (docs/native-signalling-implementation.md, "Flank switches"): wherever another track
// joins a route's way, what keeps a move of that track off it. A walk outward along the joining track finds the first
// of: a signal facing the route, a dead end, a switch that can lead away.
//
// Two of the switches it finds are always the route's: the other one of a crossover (SwitchSetting::flank) and a trap
// switch in its normal position (Infrastructure::guards_of). Any other is only offered: one more flank switch quietly
// kills routes that are set together now, so whether it should be one is for the route's author (FlankDoubt).

#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/state.hpp>

#include <cstddef>
#include <vector>

namespace openrts::signalling {

// What a walk outward comes to.
enum class FlankKind : std::uint8_t {
    border,    // the station's border, or the track's end unseen: nothing said
    signal,    // a mast facing the route: it protects
    dead_end,  // nothing comes from there
    crossover, // the other switch of the same crossover
    trap,      // a trap switch: its plus leads into its dead end
    other,     // any other switch that can lead away
};

struct FlankEnd {
    FlankKind kind = FlankKind::border;
    SwitchId sw = SwitchId::none; // of a switch
    bool minus = false;           // ... the position that leads away
    SignalId signal = SignalId::none;
};

// The ends of the walk from a switch outward by its plus or its minus way: several, where that track is itself come
// onto by more than one way.
[[nodiscard]] std::vector<FlankEnd> flank_walk(const Infrastructure& infra, SwitchId at, bool minus);

// The route that keeps switch `sw` as its flank one now (Infrastructure::guards_of, the section it protects still
// locked); null: none. `but`: not this instance.
[[nodiscard]] const RouteInstance* flank_holder(const Infrastructure& infra, const State& state, SwitchId sw, RouteInstanceId but = RouteInstanceId::none);

// Can the two be set at once by the track alone: no section of both, no switch each needs otherwise, a flank one among
// them, no two sides of one diamond crossing?
[[nodiscard]] bool stand_together(const Infrastructure& infra, RouteId a, RouteId b);

// --- What is only offered

struct FlankDoubt {
    SwitchId at = SwitchId::none; // on the way of the routes to protect
    bool at_minus = false;        // the way of it the other track joins by
    SwitchId sw = SwitchId::none; // the switch that could be their flank one
    bool minus = false;           // the position that leads away
    std::size_t routes = 0;       // the routes it would protect
    // The pairs of one of them and a route over `sw` the other way that stand together now, and would not; the first.
    std::size_t lost = 0;
    RouteId route = RouteId::none, other = RouteId::none;
};

struct FlankReport {
    std::size_t places = 0; // a switch of a route's way and the way of it another track joins by
    std::size_t border = 0, signal = 0, dead_end = 0, crossover = 0, trap = 0; // ... by what the walk comes to; one place may count in several
    std::size_t guarded_routes = 0; // routes with a trap switch for a flank one
    std::vector<FlankDoubt> doubts; // by the switches' order
};
[[nodiscard]] FlankReport flank_report(const Infrastructure& infra);

} // namespace openrts::signalling
