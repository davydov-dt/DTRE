// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The semi-automatic block (StretchTrack::semi_automatic; state.hpp, LineBlock): one train between two
// stations, let out by the neighbour's consent and followed by his «Дача прибытия» (rules 27, from the
// dispatchers among the testers: 2026-11-22, 2026-12-10, 2026-12-11, 2026-12-18).

#include "conditions.hpp"

#include <openrts/ui/text.hpp>

#include <algorithm>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

Reason reason(ReasonCode code, ObjectRef subject = {}, ObjectRef by = {}, bool waits = false) { return Reason{code, subject, by, -1, waits}; }

} // namespace

bool World::Impl::semi_automatic(const StretchId stretch, const std::uint8_t track) const { return scene().semi_automatic(stretch, track); }

bool World::Impl::unattended(const StationId station) const {
    const auto& s = st.stations[ix(station)];
    return s.control == Control::nobody || (s.control == Control::dc && !s.dnc);
}

StationId World::Impl::receives(const StretchId stretch, const int dir) const { return scene().receives(stretch, dir); }

bool World::Impl::leaves_onto(const RouteInstance& inst, const StretchId stretch, const std::uint8_t track) const {
    const auto& r = in.at(inst.route);
    return inst.phase != Phase::waiting && r.cls == RouteClass::departure && r.stretch == stretch && r.stretch_track == track;
}

void World::Impl::block_conditions(const SendBlockSignal& c, std::vector<Reason>& reasons, std::vector<Reason>& effects) const {
    const auto known = c.stretch != StretchId::none && ix(c.stretch) < in.stretches.size() && c.track < in.at(c.stretch).tracks.size();
    if (!known || !semi_automatic(c.stretch, c.track) || c.station == StationId::none || (c.station != in.at(c.stretch).a && c.station != in.at(c.stretch).b)) {
        reasons.push_back(reason(ReasonCode::not_built));
        return;
    }
    const auto& t = st.stretches[ix(c.stretch)][c.track];
    const auto subject = ref(c.stretch, c.track);
    const int out = c.station == in.at(c.stretch).a ? +1 : -1; // the way this station sends
    const auto taken = [&] { reasons.push_back(reason(ReasonCode::waits_arrival, subject, ref(receives(c.stretch, t.dir)))); };
    const auto departure = [&](const bool yielding) {
        for (const auto& inst : st.routes)
            if (leaves_onto(inst, c.stretch, c.track) && (yielding || !yields(inst))) {
                reasons.push_back(reason(ReasonCode::stretch_departure, subject, ref(inst.route)));
                return true;
            }
        return false;
    };
    switch (c.signal) {
    case BlockSignal::ask:
        if (t.taken()) taken();
        else if (t.asked == out || t.consent_for(out)) reasons.push_back(reason(ReasonCode::already_so));
        else direction_obstacles(c.stretch, c.track, reasons);
        break;
    case BlockSignal::consent:
        if (t.taken()) taken();
        else if (t.consent_for(-out)) reasons.push_back(reason(ReasonCode::already_so));
        else if (t.consent_for(out)) reasons.push_back(reason(ReasonCode::consent_stands, subject, ref(receives(c.stretch, out))));
        else direction_obstacles(c.stretch, c.track, reasons);
        break;
    case BlockSignal::withdraw:
        if (t.asked != 0) break; // the neighbour is refused, or this station asks no more
        if (t.taken()) taken();
        else if (!t.consent_for(-out)) reasons.push_back(reason(ReasonCode::already_so));
        else (void)departure(false);
        break;
    case BlockSignal::arrival:
    case BlockSignal::artificial_arrival:
        if (!t.taken()) {
            reasons.push_back(reason(ReasonCode::already_so));
        } else if (t.dir == out) {
            taken(); // it sends: the other one receives
        } else if (c.signal == BlockSignal::artificial_arrival) {
            if (departure(true)) break;
            effects.push_back(reason(ReasonCode::will_arrive, subject));
            for (const auto sec : in.at(c.stretch).tracks[c.track].sections)
                if (occupied(sec)) {
                    effects.push_back(reason(ReasonCode::stretch_occupied, subject, ref(sec)));
                    break;
                }
        } else if (t.block == LineBlock::sent) {
            if (!departure(true)) reasons.push_back(reason(ReasonCode::no_train_arrived, subject));
        } else if (t.block == LineBlock::running) {
            for (const auto sec : in.at(c.stretch).tracks[c.track].sections)
                if (occupied(sec)) {
                    reasons.push_back(reason(ReasonCode::stretch_occupied, subject, ref(sec)));
                    break;
                }
        }
        break;
    }
}

void World::Impl::give_consent(const StretchId stretch, const std::uint8_t track, const int way) {
    cancel_yielding(stretch, track);
    auto& t = st.stretches[ix(stretch)][track];
    t.block = LineBlock::consent;
    t.dir = static_cast<std::int8_t>(way);
    t.asked = 0;
    touch(stretch, track);
}

void World::Impl::block_neutral(const StretchId stretch, const std::uint8_t track) {
    auto& t = st.stretches[ix(stretch)][track];
    t.block = LineBlock::neutral;
    touch(stretch, track);
}

void World::Impl::block_signal(const SendBlockSignal& c, const Command& command) {
    auto& t = st.stretches[ix(c.stretch)][c.track];
    const Actor* const by = &command.actor;
    const int out = c.station == in.at(c.stretch).a ? +1 : -1;
    const auto name = name_of(ref(c.stretch, c.track), in, &st);
    const auto& own = in.at(c.station).name;
    const auto neighbour = receives(c.stretch, out);
    switch (c.signal) {
    case BlockSignal::ask: {
        // Its own consent to the neighbour goes back first.
        if (t.consent_for(-out)) {
            cancel_yielding(c.stretch, c.track);
            t.block = LineBlock::neutral;
            say(JournalKind::command, StationId::none, trf("Station %s takes its consent back: %s", own.c_str(), name.c_str()), by);
        }
        // Who holds both stations asks himself; a server's or a mod's word is not the dispatcher's.
        const bool same_hand = command.actor.role != Role::server && command.actor.role != Role::admin && controls(command.actor, neighbour);
        if (unattended(neighbour) || same_hand) {
            give_consent(c.stretch, c.track, out);
            say(JournalKind::command, StationId::none,
                trf("Station %s asks for the consent, station %s gives it: %s", own.c_str(), in.at(neighbour).name.c_str(), name.c_str()), by);
        } else {
            t.asked = static_cast<std::int8_t>(out);
            say(JournalKind::command, StationId::none,
                trf("Station %s asks for the consent of station %s: %s", own.c_str(), in.at(neighbour).name.c_str(), name.c_str()), by);
            touch(c.stretch, c.track);
        }
        break;
    }
    case BlockSignal::consent:
        give_consent(c.stretch, c.track, -out);
        say(JournalKind::command, StationId::none,
            trf("Station %s gives its consent to station %s: %s", own.c_str(), in.at(neighbour).name.c_str(), name.c_str()), by);
        break;
    case BlockSignal::withdraw:
        if (t.asked != 0) {
            if (t.asked == out) say(JournalKind::command, StationId::none, trf("Station %s asks for the consent no more: %s", own.c_str(), name.c_str()), by);
            else say(JournalKind::command, StationId::none, trf("Station %s refuses its consent: %s", own.c_str(), name.c_str()), by);
            t.asked = 0;
            touch(c.stretch, c.track);
            break;
        }
        cancel_yielding(c.stretch, c.track);
        block_neutral(c.stretch, c.track);
        say(JournalKind::command, StationId::none, trf("Station %s takes its consent back: %s", own.c_str(), name.c_str()), by);
        break;
    case BlockSignal::arrival:
        block_neutral(c.stretch, c.track);
        say(JournalKind::command, StationId::none, trf("Station %s gives the arrival, the stretch is free: %s", own.c_str(), name.c_str()), by);
        break;
    case BlockSignal::artificial_arrival:
        block_neutral(c.stretch, c.track);
        say(JournalKind::responsible, c.station,
            trf("Artificial arrival by station %s, the stretch is free: %s. Reason: %s", own.c_str(), name.c_str(), command.reason.c_str()), by);
        break;
    }
}

// The exit signal has opened by the consent: the stretch is closed until the arrival.
void World::Impl::block_sent(const RouteInstance& inst) {
    const auto& r = in.at(inst.route);
    if (r.cls != RouteClass::departure || !semi_automatic(r.stretch, r.stretch_track)) return;
    auto& t = st.stretches[ix(r.stretch)][r.stretch_track];
    if (!t.consent_for(r.end_dir())) return;
    t.block = LineBlock::sent;
    touch(r.stretch, r.stretch_track);
}

// Each tick, before the queue looks at the stretches: the train on its way, and what the server answers for a station
// where nobody sits.
void World::Impl::line_blocks() {
    for (const auto& [stretch, track] : semi) {
        auto& t = st.stretches[ix(stretch)][track];
        if (t.block == LineBlock::neutral && t.asked == 0) continue;
        const auto& sections = in.at(stretch).tracks[track].sections;
        const bool busy = std::any_of(sections.begin(), sections.end(), [&](const SectionId s) { return occupied(s); });
        const auto name = [&] { return name_of(ref(stretch, track), in, &st); };
        const auto before = t.block;
        if (busy && (t.block == LineBlock::sent || t.block == LineBlock::arrived)) {
            t.block = LineBlock::running;
        } else if (!busy && t.block == LineBlock::running) {
            t.block = LineBlock::arrived;
        }
        if (t.block != before) touch(stretch, track);
        const auto receiver = receives(stretch, t.asked != 0 && !t.taken() ? t.asked : t.dir);
        const bool nobody = unattended(receiver);
        if (t.block == LineBlock::arrived && before != LineBlock::arrived && !nobody)
            say(JournalKind::bell, receiver, trf("The train has arrived, give the arrival: %s", name().c_str()));
        if (!nobody) continue;
        if (t.asked != 0 && !t.taken()) {
            // The dispatcher who was asked has gone.
            std::vector<Reason> against;
            direction_obstacles(stretch, track, against);
            if (!against.empty()) continue;
            give_consent(stretch, track, t.asked);
            say(JournalKind::event, StationId::none, trf("Nobody holds station %s: the server gives its consent: %s", in.at(receiver).name.c_str(), name().c_str()));
        } else if (t.block == LineBlock::arrived) {
            block_neutral(stretch, track);
            say(JournalKind::event, StationId::none, trf("Nobody holds station %s: the server gives the arrival: %s", in.at(receiver).name.c_str(), name().c_str()));
        } else if (t.block == LineBlock::sent &&
                   std::none_of(st.routes.begin(), st.routes.end(), [&](const RouteInstance& inst) { return leaves_onto(inst, stretch, track); })) {
            block_neutral(stretch, track);
            say(JournalKind::event, StationId::none,
                trf("No train has gone, nobody holds station %s: the server gives the artificial arrival: %s", in.at(receiver).name.c_str(), name().c_str()));
        }
    }
}

} // namespace openrts::signalling
