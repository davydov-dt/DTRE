// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The session's messages (include/openrts/signalling/session.hpp): the
// changes of a tick as a message, and the console's copy kept by them.

#include <openrts/signalling/session.hpp>

#include <openrts/signalling/canonical.hpp>

#include <algorithm>

namespace openrts::signalling {

Changes make_changes(const State& state, const ChangeLog& log, Tick prev) {
    Changes c;
    c.epoch = state.epoch;
    c.prev = prev;
    c.seq = state.tick;
    for (const auto id : log.sections) c.sections.emplace_back(id, state.sections[ix(id)]);
    for (const auto id : log.switches) c.switches.emplace_back(id, state.switches[ix(id)]);
    for (const auto id : log.signals) c.signals.emplace_back(id, state.signals[ix(id)]);
    for (const auto& id : log.stretches) c.stretches.emplace_back(id, state.stretches[ix(id.first)][id.second]);
    for (const auto id : log.stations) c.stations.emplace_back(id, state.stations[ix(id)]);
    for (const auto id : log.road_crossings) c.road_crossings.emplace_back(id, state.road_crossings[ix(id)]);
    for (const auto place : log.humps) c.humps.emplace_back(place, state.humps[place]);
    for (const auto id : log.routes) {
        if (const auto* inst = state.instance(id)) c.routes.push_back(*inst);
        else c.ended.push_back(id);
    }
    if (log.trains) c.trains = state.trains;
    if (log.counters) c.responsible = state.responsible;
    if (log.flags) c.professional = state.professional;
    return c;
}

Aspect for_level(const int level, const Aspect aspect) noexcept {
    if (aspect == Aspect::three_yellow) return level >= 7 ? aspect : Aspect::two_yellow; // the same speed past it
    if (aspect == Aspect::yellow_green) return level >= 12 ? aspect : Aspect::green;     // what rules 1 to 27 showed there
    if (level >= 2) return aspect;
    switch (aspect) {
    case Aspect::yellow_flashing: return Aspect::green; // what rules 1 to 6 showed there
    case Aspect::yellow_white: return Aspect::yellow;
    case Aspect::green_white: return Aspect::green;
    case Aspect::two_yellow_white: return Aspect::two_yellow;
    case Aspect::two_yellow_flashing_white: return Aspect::two_yellow_flashing;
    default: return aspect;
    }
}

// A route of a compound one as a console below level 6 has it: a route by itself.
static void unchained(RouteInstance& r) {
    r.next = RouteInstanceId::none;
    r.why.route = RouteId::none;
}

// Why a route's signal waits for a level crossing: a console below level 9 has no word for it, its route just waits.
static void uncrossed(RouteInstance& r) {
    if (r.why.code == ReasonCode::crossing_closing) r.why = {};
}

// Why a route's signal waits for a semi-automatic block: a console below level 11 has no word for it.
static void unblocked(RouteInstance& r) {
    if (r.why.code >= ReasonCode::no_consent && r.why.code <= ReasonCode::will_arrive) r.why = {};
}

// A reason of the flank switches and the joints that do not clear (level 12) in the nearest older words.
static void unflanked(Reason& r) {
    switch (r.code) {
    case ReasonCode::flank_locked:
    case ReasonCode::flank_of: r.code = ReasonCode::switch_locked; break;
    case ReasonCode::flank_occupied: r.code = ReasonCode::switch_occupied; break;
    case ReasonCode::flank_held: r.code = ReasonCode::switch_blocked; break;
    case ReasonCode::flank_no_control: r.code = ReasonCode::switch_no_control; break;
    case ReasonCode::tight_occupied:
        r.code = ReasonCode::section_occupied;
        r.by = {};
        break;
    default: break;
    }
}

// A ban of the map's author (level 13): the signal is blocked, an older console says.
static void unbanned(Reason& r) {
    if (r.code == ReasonCode::banned) {
        r.code = ReasonCode::signal_blocked;
        r.by = {};
    } else if (r.code == ReasonCode::route_off) r = Reason{ReasonCode::not_built, {}, {}, -1, false, r.route};
}

// The hump yards (level 14): the hump signal is closed, a route the ДСПГ has set is the ДСП's.
static void unhumped(SignalState& s) {
    if (s.hump == Aspect::red) return;
    s.hump = Aspect::red;
    s.shown = Aspect::blue; // as any shunting signal's
}
static void unhumped(Reason& r) {
    switch (r.code) {
    case ReasonCode::hump_area:
        r.code = ReasonCode::not_your_station;
        r.by = r.subject;
        break;
    case ReasonCode::hump_consent: r.code = ReasonCode::section_blocked; break;
    case ReasonCode::hump_pull_up:
    case ReasonCode::hump_lit: r.code = ReasonCode::signal_blocked; break;
    case ReasonCode::hump_light: r.code = ReasonCode::not_built; break;
    default: break;
    }
}
static void unhumped(RouteInstance& r) {
    unhumped(r.why);
    r.by.role = for_level(13, r.by.role);
    // The way from a group signal's track (level 14 too): its sections are locked by the route, no more is said.
    r.from = SectionId::none;
    r.lead.clear();
}

Role for_level(const int level, const Role role) noexcept {
    return role == Role::hump && level < 14 ? Role::dsp : role;
}

void for_level(const int level, State& state) {
    if (level >= state_level) return;
    state.humps.clear();
    for (auto& s : state.signals) unhumped(s);
    for (auto& r : state.routes) unhumped(r);
    if (level >= 13) return;
    for (auto& r : state.routes) unbanned(r.why);
    if (level >= 12) return;
    for (auto& r : state.routes) unflanked(r.why);
    if (level >= 11) return;
    for (auto& stretch : state.stretches)
        for (auto& s : stretch) s.block = LineBlock::neutral;
    for (auto& r : state.routes) unblocked(r);
    if (level >= 10) return;
    for (auto& s : state.switches) s.return_at = 0;
    if (level >= 9) return;
    state.road_crossings.clear();
    for (auto& r : state.routes) uncrossed(r);
    for (auto& s : state.signals) s.shown = for_level(level, s.shown);
    if (level < 4)
        for (auto& r : state.routes) r.source.clear();
    if (level >= 6) return;
    for (auto& s : state.stations) s.compound = false;
    for (auto& r : state.routes) unchained(r);
}

void for_level(const int level, Changes& changes) {
    if (level >= state_level) return;
    changes.humps.clear();
    for (auto& [id, s] : changes.signals) unhumped(s);
    for (auto& r : changes.routes) unhumped(r);
    if (level >= 13) return;
    for (auto& r : changes.routes) unbanned(r.why);
    if (level >= 12) return;
    for (auto& r : changes.routes) unflanked(r.why);
    if (level >= 11) return;
    for (auto& [id, s] : changes.stretches) s.block = LineBlock::neutral;
    for (auto& r : changes.routes) unblocked(r);
    if (level >= 10) return;
    for (auto& [id, s] : changes.switches) s.return_at = 0;
    if (level >= 9) return;
    changes.road_crossings.clear();
    for (auto& r : changes.routes) uncrossed(r);
    for (auto& [id, s] : changes.signals) s.shown = for_level(level, s.shown);
    if (level < 4)
        for (auto& r : changes.routes) r.source.clear();
    if (level >= 6) return;
    for (auto& [id, s] : changes.stations) s.compound = false;
    for (auto& r : changes.routes) unchained(r);
}

void for_level(const int level, std::vector<Reason>& reasons) {
    if (level < 14)
        for (auto& r : reasons) unhumped(r);
    if (level < 13)
        for (auto& r : reasons) unbanned(r);
    if (level < 12)
        for (auto& r : reasons) unflanked(r);
    if (level < 11)
        for (auto& r : reasons)
            if (r.code >= ReasonCode::no_consent && r.code <= ReasonCode::will_arrive) r = Reason{ReasonCode::not_built, {}, {}, -1, false};
    if (level < 9)
        for (auto& r : reasons)
            if (r.code >= ReasonCode::crossing_closing && r.code <= ReasonCode::crossing_automatic) r = Reason{ReasonCode::not_built, {}, {}, -1, false};
    if (level >= 6) return;
    // "This is not possible here": the nearest an older console can say.
    for (auto& r : reasons) {
        // What was said before there was a word for it: not your station (the other one's command).
        if (r.code == ReasonCode::sends_already) r = Reason{ReasonCode::not_your_station, r.by, r.by, -1, false};
        r.route = RouteId::none;
        if ((level < 2 && r.code == ReasonCode::invitation_wrong_track) || (level < 3 && r.code == ReasonCode::invitation_no_block) ||
            (level < 6 && (r.code == ReasonCode::invitation_no_light || r.code == ReasonCode::compound_off)))
            r = Reason{ReasonCode::not_built, {}, {}, -1, false};
    }
}

bool for_level(const int level, const GraphMark& mark) noexcept {
    return level >= 5 || mark.kind <= GraphMark::Kind::overtime;
}

void Mirror::apply(const Snapshot& snapshot) {
    state = snapshot.state;
    seq = state.tick;
    valid = true;
}

bool Mirror::apply(const Changes& c) {
    if (!valid || c.epoch != state.epoch || c.prev != seq) {
        valid = false;
        return false;
    }
    for (const auto& [id, s] : c.sections)
        if (ix(id) < state.sections.size()) state.sections[ix(id)] = s;
    for (const auto& [id, s] : c.switches)
        if (ix(id) < state.switches.size()) state.switches[ix(id)] = s;
    for (const auto& [id, s] : c.signals)
        if (ix(id) < state.signals.size()) state.signals[ix(id)] = s;
    for (const auto& [id, s] : c.stretches)
        if (ix(id.first) < state.stretches.size() && id.second < state.stretches[ix(id.first)].size()) state.stretches[ix(id.first)][id.second] = s;
    for (const auto& [id, s] : c.stations)
        if (ix(id) < state.stations.size()) state.stations[ix(id)] = s;
    for (const auto& [id, s] : c.road_crossings)
        if (ix(id) < state.road_crossings.size()) state.road_crossings[ix(id)] = s;
    for (const auto& [place, s] : c.humps)
        if (place < state.humps.size()) state.humps[place] = s;
    for (const auto id : c.ended) std::erase_if(state.routes, [&](const RouteInstance& r) { return r.id == id; });
    for (const auto& inst : c.routes) {
        const auto at = std::lower_bound(state.routes.begin(), state.routes.end(), inst.id,
                                         [](const RouteInstance& r, RouteInstanceId id) { return r.id < id; });
        if (at != state.routes.end() && at->id == inst.id) *at = inst;
        else state.routes.insert(at, inst);
    }
    if (c.trains) state.trains = *c.trains;
    if (c.responsible) state.responsible = *c.responsible;
    if (c.professional) state.professional = *c.professional;
    state.tick = c.seq;
    seq = c.seq;
    return true;
}

bool Mirror::check(const Digest& digest) {
    if (!valid || !infra || digest.seq < seq) return true;
    state.tick = digest.seq;
    if (state_hash(state, *infra) == digest.hash) return true;
    ++mismatches;
    valid = false;
    return false;
}

} // namespace openrts::signalling
