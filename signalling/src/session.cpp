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

void for_level(const int level, State& state) {
    if (level >= state_level) return;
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
