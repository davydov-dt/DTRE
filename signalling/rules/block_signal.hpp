// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What lets a train past a block signal (no route: the block, the stretch's way, the lamp). One walk of
// the conditions decides (situation.cpp, lets_past), asked at every tick, and explains (src/explain.cpp): a sink
// takes each condition with what it is about, and answers whether to go on.

#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/state.hpp>

#include <cstdint>

namespace openrts::signalling {

// The way of the signal's track of its stretch, by the signal: Fact::direction's words. The distant signals of a
// semi-automatic block burn whatever way the consent is given for.
[[nodiscard]] inline std::uint8_t direction_at(const Infrastructure& in, const State& st, const Signal& s) {
    if (s.stretch == StretchId::none || in.at(s.stretch).tracks[s.stretch_track].semi_automatic) return 0;
    const auto& t = st.stretches[ix(s.stretch)][s.stretch_track];
    return t.changing_until != 0 ? 2 : t.dir != s.dir ? 1 : 0;
}

// The block past a block signal, up to the next one a block ends at: 0 free, 1 occupied, 2 not known.
[[nodiscard]] inline std::uint8_t block_past(const State& st, const Signal& s) {
    bool all = !s.block.empty();
    for (const auto sec : s.block) {
        const auto o = st.sections[ix(sec)].occupancy;
        if (o == Occupancy::occupied) return 1;
        all = all && o == Occupancy::free;
    }
    return all ? 0 : 2;
}

// Every condition of it. `sink(met, code, subject, by, waits)`: false stops the walk. True: gone through to its end.
template <class Sink> bool past_block_signal(const Infrastructure& in, const State& st, const SignalId id, Sink&& sink) {
    const auto& s = in.at(id);
    if (!sink(st.signals[ix(id)].fault != LampFault::permissive || s.als_only, ReasonCode::signal_fault, ref(id), ObjectRef{}, false)) return false;
    if (s.stretch == StretchId::none) return sink(false, ReasonCode::not_built, ref(id), ObjectRef{}, false); // no block of a stretch begins there
    const auto way = direction_at(in, st, s);
    if (!sink(way == 0, way == 2 ? ReasonCode::stretch_changing : ReasonCode::stretch_direction, ref(s.stretch, s.stretch_track), ObjectRef{}, true)) return false;
    if (s.block.empty()) return sink(false, ReasonCode::no_path, ref(id), ObjectRef{}, false); // the line ends behind it: nothing to look at
    for (const auto sec : s.block)
        if (!sink(st.sections[ix(sec)].occupancy == Occupancy::free, ReasonCode::section_occupied, ref(sec), ObjectRef{}, true)) return false;
    return true;
}

// A shunting route that leads onto the track past signal `id` (Signal::inward) keeps it open till its move is on
// that track (rules 21).
[[nodiscard]] inline bool leads_onto(const Infrastructure& in, const RouteInstance& i, const SignalId id) {
    const auto& r = in.at(i.route);
    return r.kind == RouteKind::shunting && !r.beyond_entry && r.next_signal == id && i.opened && !i.invitation &&
           (i.phase == Phase::open ? i.signal_open : i.phase == Phase::closed_by_train);
}

} // namespace openrts::signalling
