// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Why a signal shows what it shows (include/openrts/signalling/explain.hpp): the walks of conditions.hpp and
// rules/block_signal.hpp with a sink that keeps every condition, and the words of what they gave. Nothing is decided
// here: a condition the interlocking does not look at is a note, not a condition.

#include "conditions.hpp"

#include "../rules/block_signal.hpp"

#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/explain.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <initializer_list>
#include <span>
#include <string_view>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

// Keeps every condition of a walk.
struct EveryOne {
    static constexpr bool collects = true;
    std::vector<Condition>& to;
    bool operator()(const bool met, const ReasonCode code, const ObjectRef& subject, const ObjectRef& by = {}, const bool waits = false) {
        to.push_back({met ? Verdict::met : Verdict::unmet, Matter::reason, Reason{code, subject, by, -1, !met && waits}});
        return true;
    }
    bool unseen(const ReasonCode code, const ObjectRef& subject) {
        to.push_back({Verdict::unseen, Matter::reason, Reason{code, subject, {}, -1, false}});
        return true;
    }
};

struct Work {
    Scene scene;
    const AspectTable& table;
    SignalId id;
    Explanation& out;
    const Infrastructure& in = scene.in;
    const State& st = scene.st;
    const Signal& s = in.at(id);
    const RouteInstance* inst = s.kind == SignalKind::block ? nullptr : st.from_signal(in, id);
    const RouteInstance* waiting = nullptr; // a route from it in the queue
    const RouteInstance* led = nullptr;     // of a depot's signal: a shunting route from further back leads past it

    void matter(const Matter what, const bool met, Reason reason = {}) { out.conditions.push_back({met ? Verdict::met : Verdict::unmet, what, reason}); }

    void conditions();
    void block_signal();
    void queued();
    void depot_signal();
    void route_signal(const RouteInstance& i);
    void what_is_unseen(const RouteInstance& i, std::size_t from);

    // --- The words
    void line(const Verdict verdict, const WhyPart part, std::string text, const ObjectRef object = {}) {
        if (!text.empty()) out.lines.push_back({verdict, part, std::move(text), object});
    }
    [[nodiscard]] std::string said(const Condition& c) const;
    void words();
    void route_lines();
    void condition_lines(const std::vector<Condition>& list, const RouteInstance* of);
    void queue_lines();
    void line_block_lines();
    void ban_lines();
    void hump_lines();
    void lamp_line();
    void next_line();
    void rule_line();
    [[nodiscard]] std::string facts_text(std::uint32_t mask, const Situation& now) const;
    void summary();
};

[[nodiscard]] std::string joined(const std::vector<std::string>& list) {
    std::string text;
    for (const auto& one : list) text += (text.empty() ? "" : ", ") + one;
    return text;
}

[[nodiscard]] bool permissive(const Aspect a) { return train_aspect(a) || a == Aspect::white; }

// --- The conditions

void Work::conditions() {
    if (s.kind == SignalKind::block) return block_signal();
    for (const auto& r : st.routes)
        if (r.phase == Phase::waiting && in.at(r.route).start == id) {
            waiting = &r;
            break;
        }
    if (waiting) queued();
    if (s.inward) depot_signal();
    else if (inst) route_signal(*inst);
    else out.conditions.push_back({Verdict::unmet, Matter::reason, Reason{ReasonCode::no_route_from, ref(id)}});
}

void Work::block_signal() {
    if (s.stretch == StretchId::none || s.through) return matter(Matter::no_block, false, Reason{ReasonCode::none, ref(id)});
    EveryOne every{out.conditions};
    past_block_signal(in, st, id, every);
    // A border without a mast lets past with a burnt lamp, there being none; its lights are still the table's.
    if (s.als_only && st.signals[ix(id)].fault == LampFault::permissive) every(false, ReasonCode::signal_fault, ref(id));
    // The rest is the table's: it may show a red where the interlocking has nothing against a train.
    if (out.open || !out.all_met()) return;
    const auto n = s.block_next;
    const bool moved = n != SignalId::none && in.at(n).kind == SignalKind::block && !in.at(n).als_only && st.signals[ix(n)].fault == LampFault::red;
    matter(moved ? Matter::red_moved : Matter::table, false, Reason{ReasonCode::none, moved ? ref(n) : ref(id)});
}

void Work::depot_signal() {
    if (inst && inst->signal_open) return route_signal(*inst);
    for (const auto& r : st.routes)
        if (leads_onto(in, r, id)) {
            led = &r;
            break;
        }
    if (inst && !led) route_signal(*inst);
    matter(Matter::depot, led != nullptr, Reason{ReasonCode::none, led ? ref(led->route) : ref(id)});
}

void Work::queued() {
    EveryOne every{out.queue};
    if (waiting->consent_wanted) every(false, waiting->why.code, waiting->why.subject, waiting->why.by, true);
    else {
        to_lock(scene, in.at(waiting->route), false, waiting->id, every, lead_of(in, *waiting));
        // Of a compound route: it waits whole, for the conditions of each of its routes.
        const auto of_chain = [&](const RouteInstance& i) {
            const auto from = out.queue.size();
            to_lock(scene, in.at(i.route), false, i.id, every, lead_of(in, i));
            for (auto k = from; k < out.queue.size(); ++k) out.queue[k].reason.route = i.route;
        };
        for (const auto* before = st.before(waiting->id); before; before = st.before(before->id)) of_chain(*before);
        for (auto next = waiting->next; next != RouteInstanceId::none;) {
            const auto* after = st.instance(next);
            if (!after) break;
            of_chain(*after);
            next = after->next;
        }
    }
}

void Work::route_signal(const RouteInstance& i) {
    const auto route = Reason{ReasonCode::none, ref(i.route)};
    if (i.invitation) return matter(Matter::invitation, false, route);
    if (i.phase == Phase::closed_by_train) return matter(Matter::passed, i.signal_open, route);
    if (i.phase == Phase::cancelling) return matter(Matter::cancelling, false, route);
    if (!standing(i)) matter(Matter::locking, false, route);
    const auto from = out.conditions.size();
    EveryOne every{out.conditions};
    to_open(scene, i, every);
    if (!standing(i)) return what_is_unseen(i, from);
    if (!i.signal_open) {
        if (waits_for_reopening(i)) matter(Matter::reopening, false, route);
        else if (const auto* next = goes_before(scene, i)) matter(Matter::next_first, false, Reason{ReasonCode::none, ref(next->route)});
    }
    what_is_unseen(i, from);
}

// A console does not know the field. An open signal has every condition met; a closed one's instance has the first
// condition not met beside it (RouteInstance::why), and where no condition the console sees is it, it is one of these.
void Work::what_is_unseen(const RouteInstance& i, const std::size_t from) {
    const auto unseen = [&](const Condition& c) { return c.verdict == Verdict::unseen; };
    if (std::none_of(out.conditions.begin() + static_cast<std::ptrdiff_t>(from), out.conditions.end(), unseen)) return;
    bool told = false;
    const auto closed_now = standing(i) && !i.signal_open && !i.needs_reopen && i.why.code != ReasonCode::none;
    for (std::size_t k = from; k < out.conditions.size(); ++k) {
        auto& c = out.conditions[k];
        if (c.verdict != Verdict::unseen) continue;
        if (i.signal_open) c.verdict = Verdict::met;
        else if (closed_now && !told && c.reason.code == i.why.code && (c.reason.subject.kind == ObjectRef::section || c.reason.subject == i.why.subject)) {
            // A section of the way itself is a condition of its own, seen by the console.
            const auto& r = in.at(i.route);
            const bool on_way = i.why.subject.kind == ObjectRef::section &&
                                (std::any_of(r.sections.begin(), r.sections.end(), [&](const SectionId sec) { return ref(sec) == i.why.subject; }) ||
                                 (lead_of(in, i) && std::any_of(lead_of(in, i)->sections.begin(), lead_of(in, i)->sections.end(), [&](const SectionId sec) { return ref(sec) == i.why.subject; })));
            if (on_way) continue;
            c.verdict = Verdict::unmet;
            c.reason = i.why;
            told = true;
        }
    }
}

// --- The words

[[nodiscard]] std::string stretch_text(const Infrastructure& in, const ObjectRef& object) {
    const auto& s = in.stretches[object.id];
    return trf("%s, track %s", s.name.c_str(), object.track < s.tracks.size() ? s.tracks[object.track].name.c_str() : "?");
}
[[nodiscard]] std::string switch_text(const Infrastructure& in, const SwitchSetting& w) {
    return in.at(w.sw).number + " " + (w.minus ? tr("minus") : tr("plus"));
}

[[nodiscard]] ObjectRef object_of(const AuthorRules::When& w) {
    using What = AuthorRules::When::What;
    return w.what == What::occupied ? ref(w.section) : w.what == What::position ? ref(w.sw) : w.what == What::route_set ? ref(w.route) : ref(w.stretch, w.track);
}

std::string Work::said(const Condition& c) const {
    const auto& r = c.reason;
    const auto name = [&](const ObjectRef& object) { return name_of(object, in, &st); };
    const auto left = [&](const Tick until) { return span_text(until > st.tick ? static_cast<std::int64_t>(until - st.tick) : 0); };
    switch (c.matter) {
    case Matter::locking: return trf("the switches of route %s are being thrown", name(r.subject).c_str());
    case Matter::passed: {
        const TrainMark* train = nullptr;
        const auto& way = in.at(static_cast<RouteId>(r.subject.id));
        for (const auto sec : way.sections)
            if (!train) train = st.train_in(sec);
        if (!train && way.beyond != SectionId::none) train = st.train_in(way.beyond);
        return train ? trf("train %s has gone past it by route %s", train->number.c_str(), way.name.c_str()) : trf("a train has gone past it by route %s", way.name.c_str());
    }
    case Matter::cancelling: return trf("route %s is being cancelled, %s left", name(r.subject).c_str(), left(inst ? inst->timer_until : 0).c_str());
    case Matter::reopening: return tr("it was closed by a lost condition and opens again by the command «Reopen» alone");
    case Matter::next_first: return trf("the signal of route %s, the next one of the compound route, opens first", name(r.subject).c_str());
    case Matter::invitation: return trf("route %s is by the invitation signal: the signal itself stays closed", name(r.subject).c_str());
    case Matter::depot: return tr("no shunting route leads past it");
    case Matter::no_block: return s.through ? tr("no block begins at it: the block runs on past it") : tr("it is on no stretch");
    case Matter::red_moved: return trf("the red lamp of the next one, %s, has burnt out: its red is shown here", name(r.subject).c_str());
    case Matter::table: return tr("the aspect table keeps it closed");
    default: break;
    }
    if (r.code == ReasonCode::banned && r.by.kind == ObjectRef::ban) {
        // In the author's words, and what of the line is so.
        std::vector<std::string> so;
        for (const auto& w : in.at(static_cast<BanId>(r.by.id)).when) so.push_back(condition_text(w, in));
        return so.empty() ? name(r.by) : trf("%s (%s)", name(r.by).c_str(), joined(so).c_str());
    }
    if (c.verdict == Verdict::unseen && r.code == ReasonCode::banned) return tr("a ban of the map's author that this program does not know");
    if (c.verdict == Verdict::unseen)
        return r.code == ReasonCode::crossing_closing ? trf("level crossing %s: whether it is waited for is not seen from here", in.at(static_cast<RoadId>(r.subject.id)).name.c_str())
                                                      : trf("the crossing of tracks on the way: section %s is occupied, whether the train is on the crossing itself is not seen from here", name(r.subject).c_str());
    // Said fuller than a refusal says it: what the state itself has of it.
    if (r.subject.kind == ObjectRef::section && r.code == ReasonCode::section_occupied && st.sections[r.subject.id].occupancy == Occupancy::unknown)
        return trf("section %s: no data of its occupancy", name(r.subject).c_str());
    if (r.code == ReasonCode::no_path && s.kind == SignalKind::block) return tr("the line ends behind it: there is no block section");
    if (r.code == ReasonCode::block_occupied)
        if (const auto* train = st.train_in(static_cast<SectionId>(r.subject.id))) return trf("the first block section %s is occupied (train %s)", name(r.subject).c_str(), train->number.c_str());
    if (r.code == ReasonCode::release_running && st.sections[r.subject.id].release_at != 0)
        return trf("section %s is being released artificially, %s left", name(r.subject).c_str(), left(st.sections[r.subject.id].release_at).c_str());
    if (r.code == ReasonCode::flank_no_control && st.switches[r.subject.id].position != Position::lost) {
        const auto& w = st.switches[r.subject.id];
        const auto& number = in.switches[r.subject.id].number;
        if (w.position == Position::moving) return w.minus ? trf("flank switch %s is going to minus", number.c_str()) : trf("flank switch %s is going to plus", number.c_str());
        return w.minus ? trf("flank switch %s lies in minus, the route needs plus", number.c_str()) : trf("flank switch %s lies in plus, the route needs minus", number.c_str());
    }
    if (r.code == ReasonCode::switch_no_control) {
        const auto& w = st.switches[r.subject.id];
        const auto& number = in.switches[r.subject.id].number;
        if (w.position == Position::moving) return w.minus ? trf("switch %s is going to minus", number.c_str()) : trf("switch %s is going to plus", number.c_str());
        if (w.position != Position::lost) return w.minus ? trf("switch %s lies in minus, the route needs plus", number.c_str()) : trf("switch %s lies in plus, the route needs minus", number.c_str());
    }
    if (r.code == ReasonCode::stretch_changing) {
        const auto& t = st.stretches[r.subject.id][r.subject.track];
        if (t.changing_until != 0) return trf("the stretch's direction is changing, %s left (%s)", left(t.changing_until).c_str(), name(r.subject).c_str());
    }
    if (r.code == ReasonCode::no_consent && st.stretches[r.subject.id][r.subject.track].asked != 0)
        return trf("the consent of station %s is asked and not given yet (%s)", name(r.by).c_str(), name(r.subject).c_str());
    if (r.code == ReasonCode::crossing_closing && r.subject.id < st.road_crossings.size() && st.road_crossings[r.subject.id].closed_at != 0)
        return trf("level crossing %s is closing, %s left", in.road_crossings[r.subject.id].name.c_str(), left(st.road_crossings[r.subject.id].closed_at).c_str());
    return describe(r, in, &st);
}

void Work::route_lines() {
    const auto* i = led ? led : inst;
    if (s.kind == SignalKind::block) return;
    if (!i) return line(Verdict::unmet, WhyPart::route, waiting ? trf("%s is not locked: it waits in the queue", title_of(in, waiting->route, waiting->from).c_str()) : std::string(tr("none is set from it")),
                        waiting ? ref(waiting->route) : ObjectRef{});
    const auto& r = in.at(i->route);
    const auto name = trf("%s (%s)", title_of(in, i->route, i->from).c_str(), r.kind == RouteKind::shunting ? tr("shunting (a route's kind)") : r.cls == RouteClass::departure ? tr("a departure") : tr("a reception"));
    const auto left = span_text(i->timer_until > st.tick ? static_cast<std::int64_t>(i->timer_until - st.tick) : 0);
    std::string how;
    auto verdict = Verdict::met;
    if (led) how = tr("leads past this signal");
    else if (i->invitation) how = i->lit ? tr("by the invitation signal, it burns") : tr("by the invitation signal, it does not burn"), verdict = Verdict::unmet;
    else if (i->phase == Phase::closed_by_train) {
        // What it still holds.
        std::vector<std::string> held;
        if (const auto* const lead = lead_of(in, *i))
            for (std::size_t k = 0; k < lead->sections.size(); ++k)
                if (i->lead[k] < 2) held.push_back(in.at(lead->sections[k]).name);
        for (std::size_t k = 0; k < r.sections.size() && k < i->progress.size(); ++k)
            if (i->progress[k] < 2) held.push_back(in.at(r.sections[k]).name);
        how = held.empty() ? std::string(tr("the train is on it")) : trf("the train is on it, still locked: %s", joined(held).c_str());
        verdict = Verdict::unmet;
    } else if (i->phase == Phase::cancelling) how = trf("is being cancelled, %s left", left.c_str()), verdict = Verdict::unmet;
    else if (!standing(*i)) how = tr("locked, its switches are being thrown"), verdict = Verdict::unmet;
    else how = tr("locked, its switches lie");
    line(verdict, WhyPart::route, name + ": " + how, ref(i->route));
    if (led || i->signal_open) return;
    for (const auto& c : out.conditions)
        if (c.matter == Matter::reopening || c.matter == Matter::next_first) line(Verdict::unmet, WhyPart::route, said(c), c.reason.subject);
}

// The conditions of a route: each not met by itself, those met of one part together.
void Work::condition_lines(const std::vector<Condition>& list, const RouteInstance* const of) {
    const Route* r = of ? &in.at(of->route) : nullptr;
    const auto* const lead = of ? lead_of(in, *of) : nullptr; // the way from the picked track to the group signal
    const auto part_of = [&](const Condition& c) {
        switch (c.reason.code) {
        case ReasonCode::signal_blocked:
        case ReasonCode::hump_lit:
        case ReasonCode::hump_consent:
        case ReasonCode::hump_pull_up:
        case ReasonCode::section_blocked:
        case ReasonCode::banned:
        case ReasonCode::track_closed: return WhyPart::bans;
        case ReasonCode::signal_fault: return WhyPart::lamps;
        case ReasonCode::switch_locked:
        case ReasonCode::switch_blocked:
        case ReasonCode::switch_local:
        case ReasonCode::switch_no_control:
        case ReasonCode::switch_occupied:
        case ReasonCode::flank_locked:
        case ReasonCode::flank_occupied:
        case ReasonCode::flank_held:
        case ReasonCode::flank_no_control:
        case ReasonCode::flank_of: return WhyPart::switches;
        case ReasonCode::conflicting_route: return WhyPart::conflicts;
        case ReasonCode::stretch_direction:
        case ReasonCode::stretch_changing:
        case ReasonCode::stretch_occupied:
        case ReasonCode::no_consent:
        case ReasonCode::waits_arrival:
        case ReasonCode::beyond_permitted: return WhyPart::stretch;
        case ReasonCode::block_occupied: return WhyPart::block;
        case ReasonCode::crossing_closing: return WhyPart::crossings;
        default: return s.kind == SignalKind::block ? WhyPart::block : WhyPart::sections;
        }
    };
    for (const auto part : {WhyPart::switches, WhyPart::sections, WhyPart::conflicts, WhyPart::stretch, WhyPart::block, WhyPart::crossings, WhyPart::bans}) {
        std::vector<std::string> sections, before, occupancy_not_asked, beside, flank;
        bool nothing_against = false, crossing_free = false, any = false, bad = false;
        for (const auto& c : list) {
            if (c.matter != Matter::reason || part_of(c) != part || c.reason.code == ReasonCode::no_route_from) continue; // (the route's line says it)
            any = true;
            if (c.verdict != Verdict::met) {
                bad = true;
                // (Of a ban: what of the line it is about, not the signal itself.)
                const auto* ban = c.reason.code == ReasonCode::banned && c.reason.by.kind == ObjectRef::ban ? &in.at(static_cast<BanId>(c.reason.by.id)) : nullptr;
                line(c.verdict, part, said(c), ban && !ban->when.empty() ? object_of(ban->when.front()) : c.reason.subject.kind == ObjectRef::none ? c.reason.by : c.reason.subject);
                continue;
            }
            const auto& what = c.reason.subject;
            if (what.kind == ObjectRef::none) (part == WhyPart::conflicts ? nothing_against : crossing_free) = true;
            else if (c.reason.code == ReasonCode::tight_occupied) {
                if (const auto& name = in.sections[what.id].name; std::find(beside.begin(), beside.end(), name) == beside.end()) beside.push_back(name);
            } else if (c.reason.code == ReasonCode::flank_no_control)
                flank.push_back(switch_text(in, {static_cast<SwitchId>(what.id), st.switches[what.id].minus}));
            else if (what.kind == ObjectRef::section) {
                // Met by all it is asked: a section with another condition not met is said there.
                const auto same = [&](const Condition& o) { return o.reason.subject == what && o.verdict == Verdict::unmet && part_of(o) == part; };
                if (std::any_of(list.begin(), list.end(), same)) continue;
                const bool asked = std::any_of(list.begin(), list.end(), [&](const Condition& o) { return o.reason.subject == what && (o.reason.code == ReasonCode::section_occupied || o.reason.code == ReasonCode::block_occupied); });
                const bool of_lead = lead && part == WhyPart::sections && std::find(lead->sections.begin(), lead->sections.end(), static_cast<SectionId>(what.id)) != lead->sections.end();
                auto& to = of_lead ? before : asked ? sections : occupancy_not_asked;
                const auto& name = in.sections[what.id].name;
                if (std::find(to.begin(), to.end(), name) == to.end()) to.push_back(name);
            }
        }
        if (!any) continue;
        switch (part) {
        case WhyPart::switches: {
            std::vector<std::string> lie;
            for (const auto& c : list)
                if (c.matter == Matter::reason && c.verdict == Verdict::met && part_of(c) == part && r)
                    for (const auto* switches : {lead ? &lead->switches : nullptr, &r->switches})
                        for (std::size_t k = 0; switches && k < switches->size(); ++k)
                            if (ref((*switches)[k].sw) == c.reason.subject) lie.push_back(switch_text(in, (*switches)[k]));
            if (!lie.empty()) line(Verdict::met, part, trf("they lie by the route, with control: %s", joined(lie).c_str()));
            if (!flank.empty()) line(Verdict::met, part, trf("the flank ones lead away from the route: %s", joined(flank).c_str()));
            break;
        }
        case WhyPart::sections: {
            // The track a reception comes onto is said by itself.
            std::string track;
            if (r && r->cls == RouteClass::reception && r->track_end && r->destination != SectionId::none)
                if (const auto at = std::find(sections.begin(), sections.end(), in.at(r->destination).name); at != sections.end()) {
                    track = *at;
                    sections.erase(at);
                }
            if (!before.empty()) line(Verdict::met, part, trf("from track %s to the signal, locked in the route, no other train there: %s", in.at(lead->track).track.c_str(), joined(before).c_str()));
            if (!sections.empty()) line(Verdict::met, part, trf("locked in the route and free: %s", joined(sections).c_str()));
            if (!occupancy_not_asked.empty()) line(Verdict::met, part, trf("locked in the route: %s", joined(occupancy_not_asked).c_str()));
            if (!track.empty()) line(Verdict::met, part, trf("the track of the reception, %s, is free", track.c_str()), ref(r->destination));
            if (!beside.empty()) line(Verdict::met, part, trf("beside the way, not clearing it, and free: %s", joined(beside).c_str()));
            if (crossing_free) line(Verdict::met, part, tr("the other track of the crossing of tracks on the way is free"));
            break;
        }
        case WhyPart::conflicts:
            if (nothing_against) line(Verdict::met, part, tr("there are none"));
            break;
        case WhyPart::stretch:
            for (const auto& c : list) {
                if (c.matter != Matter::reason || c.verdict != Verdict::met || part_of(c) != part) continue;
                const auto name = stretch_text(in, c.reason.subject);
                if (c.reason.code == ReasonCode::no_consent)
                    line(Verdict::met, part, of && of->signal_open ? trf("%s: opened by the consent of station %s", name.c_str(), name_of(c.reason.by, in, &st).c_str())
                                                                  : trf("%s: the consent of station %s is given", name.c_str(), name_of(c.reason.by, in, &st).c_str()),
                         c.reason.subject);
                else if (in.stretches[c.reason.subject.id].tracks[c.reason.subject.track].semi_automatic) line(Verdict::met, part, trf("%s: a semi-automatic block, the signal burns whatever way the consent is for", name.c_str()), c.reason.subject);
                else line(Verdict::met, part, s.kind == SignalKind::block ? trf("%s: its direction is the signal's", name.c_str()) : trf("%s: its direction is for the departure", name.c_str()), c.reason.subject);
            }
            break;
        case WhyPart::block:
            if (!sections.empty() && !bad)
                line(Verdict::met, part, trf("free (%s)", joined(sections).c_str()));
            break;
        case WhyPart::crossings:
            for (const auto& c : list) {
                if (c.matter != Matter::reason || c.verdict != Verdict::met || part_of(c) != part || c.reason.subject.id >= st.road_crossings.size()) continue;
                const auto& name = in.road_crossings[c.reason.subject.id].name;
                const auto state = st.road_crossings[c.reason.subject.id].state;
                line(Verdict::met, part, state == RoadState::closed ? trf("%s is closed for the road", name.c_str()) : trf("%s closes when a train comes to it: nothing to wait for now", name.c_str()), c.reason.subject);
            }
            break;
        case WhyPart::bans:
            if (!bad && s.kind != SignalKind::block) line(Verdict::met, part, tr("none: neither the signal nor the way is blocked"));
            break;
        default: break;
        }
    }
}

void Work::queue_lines() {
    if (!waiting) return;
    // One more, asked while the signal has another route.
    if (inst) line(Verdict::note, WhyPart::queue, trf("route %s waits in the queue", title_of(in, waiting->route, waiting->from).c_str()), ref(waiting->route));
    bool any = false;
    for (const auto& c : out.queue)
        if (c.verdict != Verdict::met) {
            auto text = said(c);
            // Another route of the compound one: its own name first.
            if (c.reason.route != RouteId::none) text = trf("route %s: ", in.at(c.reason.route).name.c_str()) + text;
            line(c.verdict, WhyPart::queue, std::move(text), c.reason.subject);
            any = any || c.verdict == Verdict::unmet;
        }
    if (!any) line(Verdict::met, WhyPart::queue, tr("nothing stands against it any more: it is locked in a moment"));
}

// No route yet, and its departures are by a semi-automatic block: whether the neighbour lets them go now, as the same
// walk finds it. It closes nothing by itself.
void Work::line_block_lines() {
    if (inst || waiting || led || s.kind == SignalKind::block) return;
    std::vector<ObjectRef> told;
    for (const auto way : in.routes_from(id)) {
        const auto& r = in.at(way);
        if (r.stretch == StretchId::none || !in.at(r.stretch).tracks[r.stretch_track].semi_automatic) continue;
        const auto track = ref(r.stretch, r.stretch_track);
        if (std::find(told.begin(), told.end(), track) != told.end()) continue;
        told.push_back(track);
        std::vector<Condition> found;
        EveryOne every{found};
        (void)by_line_block(scene, r, nullptr, every);
        for (const auto& c : found)
            line(Verdict::note, WhyPart::stretch,
                 c.verdict == Verdict::met ? trf("%s: the consent of station %s is given", stretch_text(in, track).c_str(), name_of(c.reason.by, in, &st).c_str()) : said(c), track);
    }
}

// No route yet: the author's bans that would keep the signal closed now, of all its routes. They close nothing by themselves.
void Work::ban_lines() {
    if (inst || waiting || led || s.kind == SignalKind::block) return;
    for (std::size_t i = 0; i < in.author.bans.size(); ++i) {
        const auto& ban = in.author.bans[i];
        if (ban.signal != id || ban.when.empty() || !scene.holds(ban)) continue;
        const auto text = said({Verdict::unmet, Matter::reason, Reason{ReasonCode::banned, ref(id), ref(static_cast<BanId>(i))}});
        line(Verdict::note, WhyPart::bans, ban.route == RouteId::none ? text : trf("route %s: ", in.at(ban.route).name.c_str()) + text, object_of(ban.when.front()));
    }
}

// The hump yard's: what its signal is lit with; with no route yet, what keeps the routes to its approach tracks from
// being set.
void Work::hump_lines() {
    const auto lit = st.signals[ix(id)].hump;
    if (lit != Aspect::red) line(Verdict::note, WhyPart::route, trf("lit from the hump's console: %s", hump_aspect_text(lit)));
    if (inst || led || s.kind == SignalKind::block) return;
    std::vector<Reason> told;
    for (const auto way : in.routes_from(id)) {
        std::vector<Reason> found;
        EveryUnmet every{found};
        (void)by_hump(scene, in.at(way), every);
        for (const auto& r : found)
            if (std::find(told.begin(), told.end(), r) == told.end()) told.push_back(r);
    }
    for (const auto& r : told) line(Verdict::note, WhyPart::bans, describe(r, in, &st), r.subject);
}

void Work::lamp_line() {
    if (s.als_only) return line(Verdict::note, WhyPart::lamps, tr("it has no mast: the block's border for the cab signal"));
    const auto fault = st.signals[ix(id)].fault;
    if (fault == LampFault::permissive) return line(Verdict::unmet, WhyPart::lamps, tr("a permissive lamp has burnt out"), ref(id));
    if (fault == LampFault::red) return line(Verdict::note, WhyPart::lamps, tr("the red lamp has burnt out: closed, it stands dark"), ref(id));
    line(Verdict::met, WhyPart::lamps, tr("none has burnt out"));
}

void Work::next_line() {
    auto next = SignalId::none;
    bool known = false;
    if (s.kind == SignalKind::block) next = s.block_next, known = s.stretch != StretchId::none && !s.through;
    else if (const auto* i = inst ? inst : waiting; i && in.at(i->route).kind == RouteKind::train) next = in.at(i->route).block_signal, known = true;
    if (!known) return;
    if (next == SignalId::none) return line(Verdict::note, WhyPart::next, tr("there is none on this line"));
    const auto& n = in.at(next);
    const std::string own = n.name.empty() ? std::string(tr("no name")) : n.name;
    const auto name = n.station != StationId::none ? trf("%s (%s)", own.c_str(), in.at(n.station).name.c_str()) : own;
    std::string shown = aspect_text(st.signals[ix(next)].shown);
    // Past the border of a zone the map lights it: of the two words the stricter counts (State::seen).
    for (const auto& [signal, seen] : st.seen)
        if (signal == next) shown += trf(" · by the lamps the map lights: %s", words_of(seen));
    line(Verdict::note, WhyPart::next, name + ": " + shown, ref(next));
}

// A rule's own conditions in the interface's words, as the situation meets them.
std::string Work::facts_text(const std::uint32_t mask, const Situation& now) const {
    const auto asks = [&](const Fact f) { return (mask & (1u << static_cast<unsigned>(f))) != 0; };
    std::vector<std::string> list;
    const auto say = [&](const Fact f, const std::initializer_list<const char*> words) {
        if (!asks(f)) return;
        const auto word = static_cast<std::size_t>(now[f]);
        if (word < words.size() && *(words.begin() + word) != 0) list.push_back(*(words.begin() + word));
    };
    if (asks(Fact::border) && now[Fact::border] != 0) list.push_back(now[Fact::border] == 1 ? tr("no block begins at it") : tr("it is on no stretch"));
    say(Fact::direction, {"", tr("the stretch runs against it"), tr("the stretch's direction is changing")});
    say(Fact::block, {tr("the block is free"), tr("the block is occupied"), tr("no data of the block")});
    say(Fact::invitation, {"", tr("the invitation burns")});
    if (asks(Fact::route)) {
        const auto route = now[Fact::route];
        const auto* r = inst ? &in.at(inst->route) : nullptr;
        list.push_back(route == 0   ? tr("no route is open")
                       : route == 1 ? tr("a shunting route is open")
                       : r && r->cls == RouteClass::departure ? tr("a departure")
                       : s.kind == SignalKind::entry          ? tr("a reception")
                                                              : tr("a route for trains"));
    }
    say(Fact::move, {"", tr("a shunting route leads past it")});
    say(Fact::part, {"", tr("onto a part of the track")});
    say(Fact::cab, {"", tr("onto the wrong track, by the cab signal")});
    say(Fact::diverging, {tr("straight on"), tr("over a switch's minus")});
    say(Fact::side_track, {tr("from a main track"), tr("from a side track")});
    say(Fact::lamp_out, {"", tr("a permissive lamp has burnt out"), tr("the red lamp has burnt out")});
    if (asks(Fact::next)) {
        const bool last = asks(Fact::next_last) && now[Fact::next_last] != 0;
        const bool reduced = asks(Fact::next_reduced) && now[Fact::next_reduced] != 0, out_red = asks(Fact::next_red_out) && now[Fact::next_red_out] != 0;
        list.push_back(now[Fact::next] == 0 ? tr("there is no next signal")
                       : out_red            ? tr("the next signal's red lamp has burnt out")
                       : reduced            ? tr("the next signal is open with a reduced speed")
                       : last               ? tr("two blocks are free, the third signal is closed")
                       : now[Fact::next] == 1 ? tr("the next signal is closed")
                                              : tr("the next signal is open"));
    }
    say(Fact::yellow, {tr("no yellow lens"), tr("one yellow lens"), tr("two yellow lenses")});
    say(Fact::green, {tr("no green lens"), tr("a green lens")});
    say(Fact::blue, {tr("no blue lens"), tr("a blue lens")});
    say(Fact::white, {tr("no white lens"), tr("a white lens")});
    return joined(list);
}

void Work::rule_line() {
    const auto now = signalling::indication(table, in, st, id);
    if (now.aspect != out.shown) {
        // A console's own table is not the server's (another one is given there): its rules would be a guess.
        out.rule.clear();
        out.mast.clear();
        return line(Verdict::note, WhyPart::rule, trf("%s: by another aspect table, its rule is not known here", aspect_text(out.shown).c_str()));
    }
    const auto facts = situation(table, in, st, id);
    const auto by_rule = table.meaning(now).aspect;
    auto words = facts_text(table.rule_facts(now), facts);
    if (words.empty()) words = s.kind == SignalKind::shunt || s.inward ? tr("no shunting route is open") : tr("for every other case");
    const auto named = [&](std::string text, const std::string& name) { line(Verdict::note, WhyPart::rule, std::move(text) + " (" + name + ")"); };
    named(trf("%s → %s", words.c_str(), aspect_text(by_rule).c_str()), out.rule);
    if (now.mast != RuleId::none)
        named(trf("this mast: %s → %s", facts_text(table.mast_facts(now) & ~(1u << static_cast<unsigned>(Fact::route)) & ~(1u << static_cast<unsigned>(Fact::way)), facts).c_str(),
                  aspect_text(now.aspect).c_str()),
              out.mast);
}

void Work::summary() {
    const auto* route = led ? led : inst;
    if (out.open) {
        out.summary = route ? trf("Open by route %s: %s", title_of(in, route->route, route->from).c_str(), aspect_text(out.shown).c_str()) : trf("Open: %s", aspect_text(out.shown).c_str());
        return;
    }
    if (out.shown == Aspect::invitation && inst) {
        out.summary = trf("The invitation burns: route %s", in.at(inst->route).name.c_str());
        return;
    }
    // The first condition not met, in the interlocking's own order; the queue's own when a route waits there.
    const auto unmet = [](const std::vector<Condition>& list) {
        return static_cast<std::size_t>(std::count_if(list.begin(), list.end(), [](const Condition& c) { return c.verdict == Verdict::unmet; }));
    };
    std::string why;
    std::size_t more = 0;
    const bool queued = waiting && !inst;
    if (queued) {
        const auto first = std::find_if(out.queue.begin(), out.queue.end(), [](const Condition& c) { return c.verdict == Verdict::unmet; });
        why = first == out.queue.end() ? trf("route %s waits in the queue", title_of(in, waiting->route, waiting->from).c_str())
                                       : trf("route %s waits: %s", title_of(in, waiting->route, waiting->from).c_str(), said(*first).c_str());
        more = unmet(out.queue);
    } else if (const auto* first = out.first_unmet()) {
        // While the switches go, the switches say it.
        why = first->matter == Matter::reason && first->reason.code == ReasonCode::no_route_from ? std::string(tr("no route is set from it")) : said(*first);
        more = unmet(out.conditions);
        if (first->matter == Matter::locking) more = 0;
        // Closed by a lost condition that is back: what had closed it stands beside the route.
        if (first->matter == Matter::reopening && inst && inst->why.code != ReasonCode::none) why += trf(" (had closed: %s)", describe(inst->why, in, &st).c_str());
    }
    out.summary = out.shown == Aspect::off ? trf("Dark: %s", why.c_str()) : trf("Closed: %s", why.c_str());
    if (more > 1) out.summary += trf(" (and more against it: %zu)", more - 1);
}

void Work::words() {
    route_lines();
    if (led) {
        // Its own conditions are those of the signal it is set from.
    } else {
        condition_lines(out.conditions, inst);
        // What else stands on the way of a route that is locked: nothing may, the interlocking keeps it so.
        if (inst && !inst->invitation && (standing(*inst) || inst->phase == Phase::throwing)) {
            std::vector<Condition> now;
            EveryOne every{now};
            to_lock(scene, in.at(inst->route), false, inst->id, every, lead_of(in, *inst));
            std::erase_if(now, [](const Condition& c) { return c.reason.code != ReasonCode::conflicting_route; });
            const auto at = std::find_if(out.lines.begin(), out.lines.end(), [](const WhyLine& l) { return l.part > WhyPart::conflicts; });
            const auto place = at - out.lines.begin(), size = static_cast<std::ptrdiff_t>(out.lines.size());
            condition_lines(now, inst);
            std::rotate(out.lines.begin() + place, out.lines.begin() + size, out.lines.end());
        }
    }
    queue_lines();
    line_block_lines();
    ban_lines();
    if (!in.humps.empty()) hump_lines();
    for (const auto& c : out.conditions)
        if (c.matter == Matter::depot) {
            if (c.verdict == Verdict::unmet && !inst) out.lines.clear(), line(Verdict::unmet, WhyPart::route, said(c));
        } else if (c.matter == Matter::no_block || c.matter == Matter::red_moved || c.matter == Matter::table)
            line(Verdict::unmet, c.matter == Matter::no_block ? WhyPart::stretch : WhyPart::next, said(c), c.matter == Matter::red_moved ? c.reason.subject : ObjectRef{});
    if (s.kind != SignalKind::block || (s.stretch != StretchId::none && !s.through)) lamp_line();
    next_line();
    rule_line();
    summary();
}

[[nodiscard]] Explanation worked_out(const Scene& scene, const AspectTable& table, const SignalId signal, const bool words) {
    Explanation e;
    e.signal = signal;
    if (signal == SignalId::none || ix(signal) >= scene.in.signals.size() || ix(signal) >= scene.st.signals.size()) return e;
    e.shown = scene.st.signals[ix(signal)].shown;
    e.open = permissive(e.shown);
    Work w{scene, table, signal, e};
    w.conditions();
    if (!words) return e;
    const auto now = signalling::indication(table, scene.in, scene.st, signal);
    e.rule = table.rule(now);
    e.mast = table.mast(now);
    w.words();
    return e;
}

} // namespace

bool Explanation::all_met() const {
    return std::all_of(conditions.begin(), conditions.end(), [](const Condition& c) { return c.verdict == Verdict::met; });
}
const Condition* Explanation::first_unmet() const {
    const auto at = std::find_if(conditions.begin(), conditions.end(), [](const Condition& c) { return c.verdict == Verdict::unmet; });
    return at == conditions.end() ? nullptr : &*at;
}

Explanation explain(const Infrastructure& in, const State& state, const SignalId signal, const ExplainHow& how) {
    return worked_out({in, state}, how.table ? *how.table : *AspectTable::built_in(), signal, how.words);
}
Explanation World::explain(const SignalId signal, const bool words) const { return worked_out(impl_->scene(), impl_->aspects.table(), signal, words); }

const char* part_text(const WhyPart part) {
    switch (part) {
    case WhyPart::route: return tr("Route");
    case WhyPart::queue: return tr("Waits for");
    case WhyPart::switches: return tr("The switches");
    case WhyPart::sections: return tr("Sections");
    case WhyPart::conflicts: return tr("Conflicting routes");
    case WhyPart::stretch: return tr("Stretch");
    case WhyPart::block: return tr("Block section");
    case WhyPart::crossings: return tr("Level crossings");
    case WhyPart::bans: return tr("Bans");
    case WhyPart::lamps: return tr("Signal lamps");
    case WhyPart::next: return tr("Next signal");
    case WhyPart::rule: return tr("Rule");
    }
    return "";
}

namespace {

[[nodiscard]] std::string lines_text(const std::string& summary, const std::vector<WhyLine>& lines) {
    std::string text = summary;
    for (const auto& l : lines) {
        const char* mark = l.verdict == Verdict::met ? "[+] " : l.verdict == Verdict::unmet ? "[-] " : l.verdict == Verdict::unseen ? "[?] " : "    ";
        text += '\n';
        text += mark;
        text += part_text(l.part);
        text += ": ";
        text += l.text;
    }
    return text;
}

} // namespace

std::string explain_text(const Explanation& e) { return lines_text(e.summary, e.lines); }
std::string explain_text(const GameExplanation& e) { return lines_text(e.summary, e.lines); }

const char* game_aspect_text(const std::uint8_t aspect) {
    switch (aspect) { // formats::SignalAspect's order: MSTS's words of a signal's state
    case 0: return "STOP";
    case 1: return "STOP_AND_PROCEED";
    case 2: return "RESTRICTING";
    case 3: return "APPROACH_1";
    case 4: return "APPROACH_2";
    case 5: return "APPROACH_3";
    case 6: return "CLEAR_1";
    case 7: return "CLEAR_2";
    default: return "-";
    }
}

GameExplanation explain(const GameSignal& g) {
    GameExplanation e;
    const auto line = [&](const Verdict verdict, const WhyPart part, std::string text) { e.lines.push_back({verdict, part, std::move(text), {}}); };
    if ((g.mode & 16) != 0) {
        e.summary = tr("The route's script does not run: openRTS lights this signal (a zone of the map)");
        return e;
    }
    const bool held = (g.mode & 4) != 0, pinned = (g.mode & 8) != 0;
    if (held || pinned) line(Verdict::note, WhyPart::route, pinned ? tr("its aspect is the dispatcher's own") : tr("its aspect is held: its script does not run"));
    else if ((g.mode & 3) == 0) line(Verdict::unmet, WhyPart::route, tr("manual: a route or the command opens it"));
    else if ((g.mode & 3) == 1) line(Verdict::met, WhyPart::route, tr("opened by a route or by hand, until a train passes it"));
    else line(Verdict::met, WhyPart::route, tr("the automatic block: it opens by itself"));
    if (g.route_set >= 0) line(g.route_set != 0 ? Verdict::met : Verdict::unmet, WhyPart::switches, g.route_set != 0 ? tr("the way past it leads on") : tr("the switches lead nowhere"));
    if (g.block_state >= 0)
        line(g.block_state == 0 ? Verdict::met : Verdict::unmet, WhyPart::block, g.block_state == 0 ? tr("free up to the next signal") : g.block_state == 1 ? tr("its block is taken") : tr("a joint is taken"));
    const auto words = [](const std::uint8_t aspect) { return std::string(aspect <= 1 ? tr("closed (a signal)") : aspect == 2 ? tr("restricting") : tr("open (a signal)")) + ", " + game_aspect_text(aspect); };
    line(Verdict::note, WhyPart::next, g.next == GameSignal::no_next ? std::string(tr("the script sees none")) : words(g.next));
    line(Verdict::note, WhyPart::rule, tr("the route's own script: which lights it lights is not known here"));
    const auto first = std::find_if(e.lines.begin(), e.lines.end(), [](const WhyLine& l) { return l.verdict == Verdict::unmet; });
    if (g.aspect > 1) e.summary = trf("The route's script: open, %s", game_aspect_text(g.aspect));
    else if (held || pinned) e.summary = trf("The route's script: closed (%s)", e.lines.front().text.c_str());
    else if (first != e.lines.end()) e.summary = trf("The route's script: closed (%s)", first->text.c_str());
    else e.summary = tr("The route's script: closed, though the way leads on and the block is free");
    return e;
}

} // namespace openrts::signalling
