// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The conditions a route is locked by and its signal opens, and stays open, by. One walk of them decides and
// explains (docs/native-signalling-implementation.md, "Why a signal shows what it shows"): a walk gives its sink
// every condition as it comes to it, with its reason's code, what it is about and what stands in its way, and stops
// when the sink answers so. The World's tick takes the first one not met (FirstUnmet), a command every one not met
// (EveryUnmet), an explanation all of them (explain.cpp). So a condition is written once; there is no second text of
// what the interlocking looks at that could say another thing.

#include "model.hpp"

#include <openrts/signalling/chain.hpp>
#include <openrts/signalling/flanks.hpp>

#include <span>
#include <vector>

namespace openrts::signalling {

// What the walks look at: the line, its state and, in the World itself, the field of the tick. A console has no
// field: where a condition asks it, the walk tells the sink that it is not seen from here (Sink::unseen).
struct Scene {
    const Infrastructure& in;
    const State& st;
    const World::Impl* field = nullptr;

    [[nodiscard]] bool occupied(const SectionId id) const { return st.sections[ix(id)].occupancy != Occupancy::free; }
    [[nodiscard]] ObjectRef route_of(const RouteInstanceId id) const {
        const auto* inst = st.instance(id);
        return inst ? ref(inst->route) : ObjectRef{};
    }
    [[nodiscard]] bool semi_automatic(const StretchId stretch, const std::uint8_t track) const {
        return stretch != StretchId::none && ix(stretch) < in.stretches.size() && track < in.at(stretch).tracks.size() &&
               in.at(stretch).tracks[track].semi_automatic;
    }
    // The station trains running `dir` come to.
    [[nodiscard]] StationId receives(const StretchId stretch, const int dir) const { return dir > 0 ? in.at(stretch).b : in.at(stretch).a; }
    [[nodiscard]] SectionId past(const SignalId entry) const { return entry == SignalId::none ? SectionId::none : in.at(entry).behind; }
    // The permission «Выезд за входной» that stands over a stretch's track; null: none.
    [[nodiscard]] const RouteInstance* beyond_over(const StretchId stretch, const std::uint8_t track, const RouteInstanceId but) const {
        if (stretch == StretchId::none) return nullptr;
        for (const auto& inst : st.routes) {
            if (inst.id == but || inst.phase == Phase::waiting) continue;
            const auto& r = in.at(inst.route);
            if (!r.beyond_entry) continue;
            const auto sec = past(r.end_signal);
            if (sec != SectionId::none && in.at(sec).stretch == stretch && in.at(sec).stretch_track == track) return &inst;
        }
        return nullptr;
    }
    // Is a condition of an author's ban so now? What is not known counts as so: a section with no data, a switch that
    // is being thrown or has no control, a direction that is changing.
    [[nodiscard]] bool holds(const AuthorRules::When& w) const {
        using What = AuthorRules::When::What;
        switch (w.what) {
        case What::occupied: return occupied(w.section);
        case What::position: {
            const auto position = st.switches[ix(w.sw)].position;
            return position == (w.minus ? Position::minus : Position::plus) || position == Position::lost || position == Position::moving;
        }
        case What::route_set:
            return std::any_of(st.routes.begin(), st.routes.end(), [&](const RouteInstance& i) { return i.route == w.route && i.phase != Phase::waiting; });
        case What::direction: {
            const auto& t = st.stretches[ix(w.stretch)][w.track];
            if (semi_automatic(w.stretch, w.track)) return t.dir == w.dir && t.block != LineBlock::neutral;
            return t.dir == w.dir || t.changing_until != 0;
        }
        }
        return true;
    }
    [[nodiscard]] bool holds(const AuthorRules::Ban& ban) const {
        return std::all_of(ban.when.begin(), ban.when.end(), [&](const AuthorRules::When& w) { return holds(w); });
    }
    // Does something stand on section `sec` of a group signal's way that is not the train that leaves by it? That train
    // is one on the picked track, or, with that free, the only one on the way and wholly on it.
    [[nodiscard]] bool foreign(const GroupSignal::Way& way, const SectionId sec) const {
        if (!occupied(sec)) return false;
        const auto on = [](const TrainMark& t, const SectionId id) { return std::find(t.sections.begin(), t.sections.end(), id) != t.sections.end(); };
        const auto of_way = [&](const SectionId id) { return std::find(way.sections.begin(), way.sections.end(), id) != way.sections.end(); };
        bool told = false; // cars nobody has a mark for are somebody else's
        for (const auto& t : st.trains) {
            if (!on(t, sec)) continue;
            told = true;
            if (on(t, way.track)) continue;
            if (occupied(way.track) || !std::all_of(t.sections.begin(), t.sections.end(), of_way)) return true;
            if (std::any_of(st.trains.begin(), st.trains.end(), [&](const TrainMark& o) { return &o != &t && std::any_of(o.sections.begin(), o.sections.end(), of_way); })) return true;
        }
        return !told;
    }
    // A train stands before the signal of a set route, or, with the track picked it leaves, is on its way there.
    [[nodiscard]] bool train_before(const RouteInstance& inst, const GroupSignal::Way* const lead) const {
        const auto behind = in.at(in.at(inst.route).start).behind;
        if (behind != SectionId::none && occupied(behind)) return true;
        return lead && (occupied(lead->track) || std::any_of(lead->sections.begin(), lead->sections.end(), [&](const SectionId sec) { return occupied(sec); }));
    }
    // How many of a shunting route's sections are to be free for it, from its signal: the first one, and where
    // that is a throat's part with no switch (Section::plain) the switch's section it was cut off.
    [[nodiscard]] std::size_t first_sections(const Route& r) const {
        return r.sections.size() > 1 && in.at(r.sections.front()).plain() ? 2 : std::min<std::size_t>(r.sections.size(), 1);
    }
};

inline Scene World::Impl::scene() const { return {in, st, this}; }

struct FirstUnmet {
    static constexpr bool collects = false;
    Reason& why;
    bool operator()(const bool met, const ReasonCode code, const ObjectRef& subject, const ObjectRef& by = {}, const bool waits = false) {
        if (!met) why = Reason{code, subject, by, -1, waits};
        return met;
    }
    static bool unseen(ReasonCode, const ObjectRef&) { return true; }
};
struct EveryUnmet {
    static constexpr bool collects = false;
    std::vector<Reason>& reasons;
    bool operator()(const bool met, const ReasonCode code, const ObjectRef& subject, const ObjectRef& by = {}, const bool waits = false) {
        if (!met) reasons.push_back(Reason{code, subject, by, -1, waits});
        return true;
    }
    static bool unseen(ReasonCode, const ObjectRef&) { return true; }
};

// A move that has gone by its route: does it still keep others off the track it leads onto (commands.cpp).
[[nodiscard]] bool let_track_go(const Route& r, const RouteInstance& inst);

// What a semi-automatic block has against the departure of route `r`; `inst`: its instance, null before it is set.
template <class Sink> bool by_line_block(const Scene& c, const Route& r, const RouteInstance* const inst, Sink& sink) {
    const auto& t = c.st.stretches[ix(r.stretch)][r.stretch_track];
    const auto subject = ref(r.stretch, r.stretch_track);
    const int way = r.end_dir();
    // Its signal has opened by the consent and burns: the block is this departure's own.
    const bool own = inst && inst->signal_open && t.dir == way && (t.block == LineBlock::sent || t.block == LineBlock::running);
    if (!own) {
        if (t.taken()) return sink(false, ReasonCode::waits_arrival, subject, ref(c.receives(r.stretch, t.dir)), true);
        if (!t.consent_for(way)) return sink(false, ReasonCode::no_consent, subject, ref(c.receives(r.stretch, way)), true);
        // A train that stands there without the block (put on the track, or lost on it).
        for (const auto sec : c.in.at(r.stretch).tracks[r.stretch_track].sections)
            if (c.occupied(sec)) return sink(false, ReasonCode::stretch_occupied, subject, ref(sec), true);
    }
    return sink(true, ReasonCode::no_consent, subject, ref(c.receives(r.stretch, way)));
}

// The other side of a diamond crossing (Infrastructure::crossings) on a way, with a train on it.
template <class Sink> bool by_crossing_train(const Scene& c, const std::span<const CrossingPass> passes, Sink& sink) {
    if (passes.empty()) return true;
    if (!c.field) {
        // The state has whole sections: one that is free has no train on its part of the crossing either.
        for (const auto& p : passes)
            for (const auto e : c.in.crossings[p.crossing].sides[p.side == 0 ? 1 : 0])
                if (c.occupied(c.in.edges[e].section)) return sink.unseen(ReasonCode::section_occupied, ref(c.in.edges[e].section));
        return sink(true, ReasonCode::section_occupied, ObjectRef{});
    }
    const auto sec = c.field->crossing_train(passes);
    return sink(sec == SectionId::none, ReasonCode::section_occupied, sec == SectionId::none ? ObjectRef{} : ref(sec), ObjectRef{}, true);
}

// The flank switches off a way (Infrastructure::guards_of): each lies as it is to, or can be thrown so.
template <class Sink> bool by_guards(const Scene& c, const std::span<const RouteGuard> guards, const bool invitation, const RouteInstanceId self, Sink& sink) {
    for (const auto& g : guards) {
        const auto& s = c.st.switches[ix(g.sw)];
        const auto section = c.in.at(g.sw).section;
        if (s.position == Position::lost) {
            if (!sink(false, ReasonCode::flank_no_control, ref(g.sw))) return false;
        } else if (s.minus == g.minus) { // it is there, or going there
            if (!sink(true, ReasonCode::flank_no_control, ref(g.sw))) return false;
        } else if (s.locked_by != RouteInstanceId::none && s.locked_by != self) {
            if (!sink(false, ReasonCode::flank_locked, ref(g.sw), c.route_of(s.locked_by), true)) return false;
        } else if (s.blocked || s.local) {
            if (!sink(false, ReasonCode::flank_held, ref(g.sw))) return false;
        } else if (!sink(!c.occupied(section), ReasonCode::flank_occupied, ref(g.sw), ref(section), !invitation)) return false;
    }
    return true;
}

// The sections beside a way that do not clear it (Infrastructure::beside_of), of those of its places asked of.
template <class Asked, class Sink> bool by_beside(const Scene& c, const std::span<const RouteBeside> beside, const Asked& asked, Sink& sink) {
    for (const auto& b : beside) {
        if (!asked(b.place)) continue;
        // Its own switch leads what is on it elsewhere.
        if (b.toward != SwitchId::none && c.st.switches[ix(b.toward)].position == (b.toward_minus ? Position::plus : Position::minus)) continue;
        if (!sink(!c.occupied(b.section), ReasonCode::tight_occupied, ref(b.section), ref(b.at), true)) return false;
    }
    return true;
}

// The level crossings the signal of a set route waits for: with a train before it, those of the station that are not
// closed yet, on the route and between the train and the signal. An open signal waits for none.
template <class Sink> bool by_roads(const Scene& c, const RouteInstance& inst, Sink& sink) {
    if (c.in.road_crossings.empty()) return true;
    const auto& start = c.in.at(c.in.at(inst.route).start);
    const auto* const lead = lead_of(c.in, inst);
    const bool asks = !inst.signal_open && c.train_before(inst, lead);
    if (!asks && !Sink::collects) return true;
    const bool known = c.st.road_crossings.size() == c.in.road_crossings.size(); // an older console's state has none
    const auto closed = [&](const RoadId id) { return c.st.road_crossings[ix(id)].state == RoadState::closed; };
    const auto shut = [&](const RoadPass& pass) {
        if (c.in.at(pass.road).station == StationId::none) return true;
        return known ? sink(!asks || closed(pass.road), ReasonCode::crossing_closing, ref(pass.road), ObjectRef{}, true)
                     : sink.unseen(ReasonCode::crossing_closing, ref(pass.road));
    };
    for (const auto& pass : c.in.roads_of(inst.route))
        if (!shut(pass)) return false;
    if (lead) { // between the picked track and the signal: those the train has not left yet
        for (const auto& pass : lead->roads)
            if (inst.lead[pass.section] < 2 && !shut(pass)) return false;
        return true;
    }
    if (!asks) return true;
    // Between the train and the signal.
    for (std::size_t i = 0; i < c.in.road_crossings.size(); ++i) {
        const auto id = static_cast<RoadId>(i);
        for (const auto& p : c.in.road_crossings[i].places) {
            if (c.in.edges[p.edge].section != start.behind || c.in.at(id).station == StationId::none || (known && closed(id))) continue;
            if (!known || !c.field) {
                if (!sink.unseen(ReasonCode::crossing_closing, ref(id))) return false;
            } else if (!sink(!c.field->road_approached(c.in.road_crossings[i], p, start.dir), ReasonCode::crossing_closing, ref(id), ObjectRef{}, true)) return false;
        }
    }
    return true;
}

// The bans of the map's author (AuthorRules::Ban), after the interlocking's own conditions and beside them. An open
// signal is asked of none: a ban keeps a signal closed, it closes no signal before a train.
template <class Sink> bool by_bans(const Scene& c, const RouteInstance& inst, Sink& sink) {
    if (inst.signal_open) return true;
    for (const auto id : c.in.bans_of(inst.route)) {
        const auto& ban = c.in.at(id);
        if (!(ban.when.empty() ? sink.unseen(ReasonCode::banned, ref(ban.signal)) : sink(!c.holds(ban), ReasonCode::banned, ref(ban.signal), ref(id), true))) return false;
    }
    return true;
}

// What a hump yard has against a route of its station: cars rolling over its switches; with a ДСПГ at its console, a
// train pushed onto an approach track without his consent, or up to the signal before the hump («Подтягивание»).
template <class Sink> bool by_hump(const Scene& c, const Route& r, Sink& sink, const GroupSignal::Way* const lead = nullptr) {
    const auto over = [&](const SwitchId sw) {
        const auto has = [&](const std::vector<SectionId>& sections) { return std::find(sections.begin(), sections.end(), c.in.at(sw).section) != sections.end(); };
        return has(r.sections) || (lead && has(lead->sections));
    };
    for (std::size_t h = 0; h < c.in.humps.size() && h < c.st.humps.size(); ++h) {
        const auto& hump = c.in.humps[h];
        if (hump.station != r.station) continue;
        const auto& now = c.st.humps[h];
        for (std::size_t i = 0; i < hump.approaches.size(); ++i) {
            const auto& a = hump.approaches[i];
            if (c.st.signals[ix(a.signal)].hump != Aspect::red &&
                std::any_of(hump.tree.begin(), hump.tree.end(), over))
                if (!sink(false, ReasonCode::hump_lit, ref(a.signal))) return false;
            if (now.user == 0 || r.end_dir() != hump.dir) continue;
            if (a.pull_up != SignalId::none && (r.end_signal == a.pull_up || (r.destination != SectionId::none && r.destination == c.in.at(a.pull_up).behind))) {
                if (!sink((now.held & (1u << i)) == 0, ReasonCode::hump_pull_up, ref(a.pull_up))) return false;
            } else if (r.end_signal == a.signal || (a.section != SectionId::none && r.destination == a.section)) {
                if (!sink((now.consent & (1u << i)) != 0, ReasonCode::hump_consent, ref(a.section))) return false;
            }
        }
    }
    return true;
}

// What a route is locked by: `self`, its own instance when it waits already; an invitation's (`invitation`) looks at
// neither the occupancy nor the first block section. `lead`: the way to its group signal from the track picked, which
// the route takes with it: the train that leaves may stand on it, nothing else.
template <class Sink> bool to_lock(const Scene& c, const Route& r, const bool invitation, const RouteInstanceId self, Sink& sink, const GroupSignal::Way* const lead = nullptr) {
    const auto& in = c.in;
    const auto& st = c.st;
    if (!sink(!st.signals[ix(r.start)].blocked, ReasonCode::signal_blocked, ref(r.start))) return false;
    // A route its train has used, or one being cancelled, does not hold the signal, only the sections and
    // switches it still has: those are looked at below, one by one (rules 17).
    if (const auto* other = st.from_signal(in, r.start);
        other && other->id != self && other->phase != Phase::closed_by_train && other->phase != Phase::cancelling) {
        // Nothing else matters: its sections are that route's own.
        return sink(false, ReasonCode::route_already_set, ref(other->route), ref(r.start));
    }
    const auto unlocked = [&](const SectionId sec) {
        const auto& s = st.sections[ix(sec)];
        const bool free = s.locked_by == RouteInstanceId::none || s.locked_by == self;
        return sink(free, ReasonCode::section_locked, ref(sec), free ? ObjectRef{} : c.route_of(s.locked_by), !free) &&
               sink(!s.blocked, ReasonCode::section_blocked, ref(sec));
    };
    if (lead)
        for (const auto sec : lead->sections)
            if (!unlocked(sec) || !sink(!c.foreign(*lead, sec), ReasonCode::section_occupied, ref(sec), ObjectRef{}, true)) return false;
    for (std::size_t i = 0; i < r.sections.size(); ++i) {
        const auto sec = r.sections[i];
        const auto& s = st.sections[ix(sec)];
        if (!unlocked(sec)) return false;
        if (r.kind == RouteKind::train && !sink(!s.closed, ReasonCode::track_closed, ref(sec))) return false;
        // A train route: free to its end; a shunting one: its first section; an invitation: as it is.
        if (!invitation && (r.kind == RouteKind::train || i < c.first_sections(r)) &&
            !sink(s.occupancy == Occupancy::free, ReasonCode::section_occupied, ref(sec), ObjectRef{}, true)) return false;
    }
    // A route onto the same track from the other end, a reception onto the track a shunting move leads to.
    bool against = false;
    if (r.destination != SectionId::none) {
        if (!r.track_end) {
            const auto& d = st.sections[ix(r.destination)];
            if (d.locked_by != RouteInstanceId::none && d.locked_by != self) {
                against = true;
                if (!sink(false, ReasonCode::conflicting_route, c.route_of(d.locked_by), ObjectRef{}, true)) return false;
            }
        }
        for (const auto& other : st.routes) {
            if (other.id == self || other.phase == Phase::waiting) continue;
            const auto& o = in.at(other.route);
            if (o.destination != r.destination || o.end_dir() == r.end_dir() || st.sections[ix(r.destination)].locked_by == other.id || let_track_go(o, other)) continue;
            against = true;
            if (!sink(false, ReasonCode::conflicting_route, ref(other.route), ObjectRef{}, true)) return false;
        }
    }
    // Lies as it is to, or can be thrown so.
    const auto lies = [&](const SwitchSetting& w) {
        const auto& s = st.switches[ix(w.sw)];
        const auto& def = in.at(w.sw);
        if (s.locked_by != RouteInstanceId::none && s.locked_by != self && s.minus != w.minus)
            return sink(false, ReasonCode::switch_locked, ref(w.sw), c.route_of(s.locked_by), true);
        if (s.position == Position::lost) return sink(false, ReasonCode::switch_no_control, ref(w.sw));
        if (s.minus != w.minus) { // else it is there, or going there
            if (const auto* other = flank_holder(in, st, w.sw, self)) return sink(false, ReasonCode::flank_of, ref(w.sw), ref(other->route), true);
            // The crossover's other switch locked the other way holds this one too.
            if (def.pair != SwitchId::none) {
                const auto& p = st.switches[ix(def.pair)];
                if (p.locked_by != RouteInstanceId::none && p.locked_by != self && p.minus != w.minus)
                    return sink(false, ReasonCode::switch_locked, ref(def.pair), c.route_of(p.locked_by), true);
            }
            if (s.blocked || s.local) return sink(false, s.blocked ? ReasonCode::switch_blocked : ReasonCode::switch_local, ref(w.sw));
            if (c.occupied(def.section)) return sink(false, ReasonCode::switch_occupied, ref(w.sw), ref(def.section), !invitation);
        }
        return sink(true, ReasonCode::switch_locked, ref(w.sw));
    };
    if (lead)
        for (const auto& w : lead->switches)
            if (!lies(w)) return false;
    for (const auto& w : r.switches)
        if (!lies(w)) return false;
    // (`r` is one of the table's: a way of none has no flank switches.)
    const bool of_table = &r >= in.routes.data() && &r < in.routes.data() + in.routes.size();
    if (of_table) {
        const auto id = static_cast<RouteId>(&r - in.routes.data());
        if (lead && (!by_guards(c, lead->guards, invitation, self, sink) || !by_beside(c, lead->beside, [](std::uint32_t) { return true; }, sink))) return false;
        if (!by_guards(c, in.guards_of(id), invitation, self, sink)) return false;
        const auto places = r.kind == RouteKind::train ? r.sections.size() : c.first_sections(r);
        if (!invitation && !by_beside(c, in.beside_of(id), [&](const std::uint32_t place) { return place < places; }, sink)) return false;
    }
    // A diamond crossing is one route's at a time: a route over its other side that still locks its section there is
    // a conflicting one, as one onto the same track from the other end is; a train on the other side holds it as a
    // train on a section of the route would.
    if (of_table) {
        const auto id = static_cast<RouteId>(&r - in.routes.data());
        const auto mine = in.crossings_of(id);
        const auto before = lead ? std::span<const CrossingPass>(lead->crossings) : std::span<const CrossingPass>();
        if (!mine.empty() || !before.empty())
            for (const auto& other : st.routes) {
                if (other.id == self || other.phase == Phase::waiting) continue;
                const auto* const its_lead = lead_of(in, other);
                bool holds = false;
                for (const auto passes : {before, mine})
                    for (const auto& p : passes)
                        for (const auto theirs : {in.crossings_of(other.route), its_lead ? std::span<const CrossingPass>(its_lead->crossings) : std::span<const CrossingPass>()})
                            for (const auto& q : theirs)
                                if (q.crossing == p.crossing && q.side != p.side)
                                    for (const auto sec : q.sections) holds = holds || st.sections[ix(sec)].locked_by == other.id;
                if (!holds) continue;
                against = true;
                if (!sink(false, ReasonCode::conflicting_route, ref(other.route), ObjectRef{}, true)) return false;
            }
        if (!by_crossing_train(c, before, sink)) return false;
        if (!invitation && !by_crossing_train(c, mine, sink)) return false;
    }
    if (!against && !sink(true, ReasonCode::conflicting_route, ObjectRef{})) return false;
    if (!by_hump(c, r, sink, lead)) return false;
    if (r.cls != RouteClass::departure || r.stretch == StretchId::none) return true;
    const auto& t = st.stretches[ix(r.stretch)][r.stretch_track];
    if (c.semi_automatic(r.stretch, r.stretch_track)) {
        // A signal that has opened by its consent is opened once: `self` is looked at by to_open.
        if (!by_line_block(c, r, self == RouteInstanceId::none ? nullptr : st.instance(self), sink)) return false;
    } else if (t.changing_until != 0) {
        if (!sink(false, ReasonCode::stretch_changing, ref(r.stretch, r.stretch_track), ObjectRef{}, true)) return false;
    } else if (!sink(t.dir == r.end_dir(), ReasonCode::stretch_direction, ref(r.stretch, r.stretch_track), ObjectRef{}, true)) return false;
    // A shunting move is let out onto that track past an entry signal: no train goes there.
    if (const auto* out = c.beyond_over(r.stretch, r.stretch_track, self))
        if (!sink(false, ReasonCode::beyond_permitted, ref(in.at(out->route).end_signal), ObjectRef{}, true)) return false;
    // The first block section past the exit signal is the departure's own condition (rules 10; the
    // dispatchers among the testers: with it occupied the route «не должен замыкаться»): before, the
    // route was locked and its signal waited closed. An invitation is given as it is. The first one occupied says it.
    if (!invitation && r.kind == RouteKind::train)
        for (const auto sec : r.block) {
            const bool free = !c.occupied(sec);
            if (!sink(free, ReasonCode::block_occupied, ref(sec), ObjectRef{}, true)) return false;
            if (!free) break;
        }
    return true;
}

// ... of the way from the track picked to its group signal: what the train has not left yet of it.
template <class Sink> bool lead_to_open(const Scene& c, const RouteInstance& inst, const GroupSignal::Way& lead, Sink& sink) {
    const auto& in = c.in;
    const auto& st = c.st;
    const auto at = [&](const SectionId sec) { return static_cast<std::size_t>(std::find(lead.sections.begin(), lead.sections.end(), sec) - lead.sections.begin()); };
    const auto left = [&](const std::size_t k) { return k < inst.lead.size() && inst.lead[k] >= 2; };
    const auto ahead = [&](const std::size_t k) { return k < inst.lead.size() && inst.lead[k] == 0; }; // it has not come there
    for (const auto& w : lead.switches)
        if (!left(at(in.at(w.flank ? in.at(w.sw).pair : w.sw).section)))
            if (!sink(st.switches[ix(w.sw)].position == (w.minus ? Position::minus : Position::plus), ReasonCode::switch_no_control, ref(w.sw))) return false;
    for (const auto& g : lead.guards)
        if (!left(g.section))
            if (!sink(st.switches[ix(g.sw)].position == (g.minus ? Position::minus : Position::plus), ReasonCode::flank_no_control, ref(g.sw))) return false;
    bool behind = true; // the sections go by themselves behind the train
    for (std::size_t k = 0; k < lead.sections.size(); ++k) {
        const auto sec = lead.sections[k];
        if (left(k)) {
            if (behind && inst.lead[k] == 2) continue;
            behind = false;
            if (!sink(false, ReasonCode::not_locked, ref(sec))) return false;
            continue;
        }
        behind = false;
        if (!sink(st.sections[ix(sec)].release_at == 0, ReasonCode::release_running, ref(sec))) return false;
        // Occupied before its own train has come there: by somebody else.
        if (!sink(!ahead(k) || !c.occupied(sec), ReasonCode::section_occupied, ref(sec), ObjectRef{}, true)) return false;
    }
    if (!inst.signal_open && !by_beside(c, lead.beside, [&](const std::uint32_t place) { return ahead(place); }, sink)) return false;
    for (const auto& pass : lead.crossings)
        if (std::any_of(pass.sections.begin(), pass.sections.end(), [&](const SectionId sec) { return ahead(at(sec)); }))
            if (!by_crossing_train(c, std::span<const CrossingPass>(&pass, 1), sink)) return false;
    return true;
}

// What the signal of a locked route opens by, and is kept open by.
template <class Sink> bool to_open(const Scene& c, const RouteInstance& inst, Sink& sink) {
    const auto& in = c.in;
    const auto& st = c.st;
    const auto& r = in.at(inst.route);
    const auto& start = st.signals[ix(r.start)];
    if (!sink(!start.blocked, ReasonCode::signal_blocked, ref(r.start))) return false;
    if (!sink(start.fault != LampFault::permissive, ReasonCode::signal_fault, ref(r.start))) return false;
    for (const auto& w : r.switches)
        if (!sink(st.switches[ix(w.sw)].position == (w.minus ? Position::minus : Position::plus), ReasonCode::switch_no_control, ref(w.sw))) return false;
    for (const auto& g : in.guards_of(inst.route))
        if (g.section >= inst.progress.size() || inst.progress[g.section] < 2)
            if (!sink(st.switches[ix(g.sw)].position == (g.minus ? Position::minus : Position::plus), ReasonCode::flank_no_control, ref(g.sw))) return false;
    // The whole way before the train is locked by this route: a section the artificial release has taken out
    // of it, or is taking out, closes the signal (rules 15). Behind a shunting move the sections go by themselves.
    bool passed = r.kind == RouteKind::shunting;
    for (std::size_t k = 0; k < r.sections.size() && k < inst.progress.size(); ++k) {
        const auto sec = r.sections[k];
        if (inst.progress[k] >= 2) {
            if (passed && inst.progress[k] == 2) continue;
            passed = false;
            if (!sink(false, ReasonCode::not_locked, ref(sec))) return false;
            continue;
        }
        passed = false;
        if (!sink(st.sections[ix(sec)].release_at == 0, ReasonCode::release_running, ref(sec))) return false;
    }
    if (r.locks_destination())
        if (const auto& track = st.sections[ix(r.destination)]; track.locked_by == inst.id)
            if (!sink(track.release_at == 0, ReasonCode::release_running, ref(r.destination))) return false;
    if (const auto* const lead = lead_of(in, inst); lead && !lead_to_open(c, inst, *lead, sink)) return false;
    const bool in_use = !inst.progress.empty() && inst.progress[0] != 0;
    if (r.kind == RouteKind::train) {
        for (const auto sec : r.sections)
            if (!sink(!c.occupied(sec), ReasonCode::section_occupied, ref(sec), ObjectRef{}, true)) return false;
    } else if (!in_use) {
        for (std::size_t k = 0; k < c.first_sections(r); ++k)
            if (!sink(!c.occupied(r.sections[k]), ReasonCode::section_occupied, ref(r.sections[k]), ObjectRef{}, true)) return false;
    }
    // Beside the way, where a joint does not clear: asked for the signal to open, an open one stays so (what comes
    // there comes by a route of its own, and would stop this one's train).
    const auto places = r.kind == RouteKind::train ? r.sections.size() : c.first_sections(r);
    if (!inst.signal_open && (r.kind == RouteKind::train || !in_use) &&
        !by_beside(c, in.beside_of(inst.route), [&](const std::uint32_t place) { return place < places; }, sink)) return false;
    // A train come onto the other track of a diamond crossing on the way.
    if ((r.kind == RouteKind::train || !in_use) && !by_crossing_train(c, in.crossings_of(inst.route), sink)) return false;
    if (r.cls == RouteClass::departure && r.stretch != StretchId::none) {
        const auto& t = st.stretches[ix(r.stretch)][r.stretch_track];
        if (c.semi_automatic(r.stretch, r.stretch_track)) {
            if (!by_line_block(c, r, &inst, sink)) return false;
        } else if (t.changing_until != 0) {
            if (!sink(false, ReasonCode::stretch_changing, ref(r.stretch, r.stretch_track), ObjectRef{}, true)) return false;
        } else if (!sink(t.dir == r.end_dir(), ReasonCode::stretch_direction, ref(r.stretch, r.stretch_track), ObjectRef{}, true)) return false;
        for (const auto sec : r.block)
            if (!sink(!c.occupied(sec), ReasonCode::block_occupied, ref(sec), ObjectRef{}, true)) return false;
    }
    if (!by_bans(c, inst, sink)) return false;
    return by_roads(c, inst, sink);
}

// Its switches lie and it is locked: its signal may be open.
[[nodiscard]] inline bool standing(const RouteInstance& inst) noexcept { return inst.phase == Phase::locked_full || inst.phase == Phase::open; }
// Closed by a condition that was lost: with all of them met again it opens by «Повторное открытие» alone.
[[nodiscard]] inline bool waits_for_reopening(const RouteInstance& inst) noexcept { return inst.needs_reopen && !inst.auto_working; }
// The signals of a compound route open from the far one to the near one: the route after this one whose switches still go; null: none.
[[nodiscard]] inline const RouteInstance* goes_before(const Scene& c, const RouteInstance& inst) {
    if (inst.next == RouteInstanceId::none) return nullptr;
    for (const auto id : c.st.chain(inst.next)) {
        const auto& next = *c.st.instance(id);
        if (next.phase != Phase::throwing) continue;
        // Points that have lost their control are not waited for: the signal opens as the next one closed lets it.
        for (const auto& w : c.in.at(next.route).switches)
            if (c.st.switches[ix(w.sw)].position == Position::moving) return &next;
    }
    return nullptr;
}
// The invitation's lamp burns while the console repeats its command.
[[nodiscard]] inline bool invitation_held(const RouteInstance& inst, const Tick now, const Settings& settings) noexcept {
    return standing(inst) && inst.beat_at != 0 && now - inst.beat_at <= settings.invitation_beat;
}

} // namespace openrts::signalling
