// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The reasons' words (include/openrts/signalling/reasons.hpp).

#include <openrts/signalling/reasons.hpp>
#include <openrts/signalling/state.hpp>

#include <openrts/ui/text.hpp>

#include <cstdio>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

std::string name_of(const ObjectRef& object, const Infrastructure& in, const State* state) {
    switch (object.kind) {
    case ObjectRef::section:
        return object.id < in.sections.size() ? in.sections[object.id].name : std::string("?");
    case ObjectRef::sw:
        return object.id < in.switches.size() ? trf("switch %s", in.switches[object.id].number.c_str()) : std::string("?");
    case ObjectRef::signal:
        return object.id < in.signals.size() ? trf("signal %s", in.signals[object.id].name.c_str()) : std::string("?");
    case ObjectRef::route:
        return object.id < in.routes.size() ? in.routes[object.id].name : std::string("?");
    case ObjectRef::station:
        return object.id < in.stations.size() ? in.stations[object.id].name : std::string("?");
    case ObjectRef::stretch: {
        if (object.id >= in.stretches.size()) return "?";
        const auto& s = in.stretches[object.id];
        return trf("stretch %s, track %s", s.name.c_str(), object.track < s.tracks.size() ? s.tracks[object.track].name.c_str() : "?");
    }
    case ObjectRef::train:
        if (state)
            for (const auto& t : state->trains)
                if (static_cast<std::uint64_t>(t.id) == object.id) return t.number;
        return std::to_string(object.id);
    case ObjectRef::instance:
        if (state)
            if (const auto* inst = state->instance(static_cast<RouteInstanceId>(object.id))) return in.at(inst->route).name;
        return std::to_string(object.id);
    case ObjectRef::road:
        return object.id < in.road_crossings.size() ? trf("level crossing %s", in.road_crossings[object.id].name.c_str()) : std::string("?");
    case ObjectRef::ban:
        return object.id < in.author.bans.size() ? in.author.bans[object.id].text : std::string("?");
    default:
        return {};
    }
}

namespace {

// A plain name where the sentence already says what the object is.
std::string bare(const ObjectRef& object, const Infrastructure& in, const State* state) {
    if (object.kind == ObjectRef::sw) return object.id < in.switches.size() ? in.switches[object.id].number : std::string("?");
    if (object.kind == ObjectRef::signal) return object.id < in.signals.size() ? in.signals[object.id].name : std::string("?");
    if (object.kind == ObjectRef::road) return object.id < in.road_crossings.size() ? in.road_crossings[object.id].name : std::string("?");
    if (object.kind == ObjectRef::stretch && object.id < in.stretches.size()) {
        const auto& s = in.stretches[object.id];
        return trf("%s, track %s", s.name.c_str(), object.track < s.tracks.size() ? s.tracks[object.track].name.c_str() : "?");
    }
    return name_of(object, in, state);
}

std::string controller(const ObjectRef& station, const State* state) {
    if (!state || station.kind != ObjectRef::station || station.id >= state->stations.size()) return tr("someone else");
    switch (state->stations[station.id].control) {
    case Control::dsp: return tr("its DSP");
    case Control::dc: return tr("the DNC");
    default: return tr("nobody: the automation");
    }
}

} // namespace

std::string condition_text(const AuthorRules::When& w, const Infrastructure& in) {
    using What = AuthorRules::When::What;
    const auto name = [&](const ObjectRef& object) { return bare(object, in, nullptr); };
    switch (w.what) {
    case What::occupied: return trf("section %s is occupied", name(ref(w.section)).c_str());
    case What::position: return w.minus ? trf("switch %s lies in minus", name(ref(w.sw)).c_str()) : trf("switch %s lies in plus", name(ref(w.sw)).c_str());
    case What::route_set: return trf("route %s is set", name(ref(w.route)).c_str());
    case What::direction: {
        const auto to = ix(w.stretch) < in.stretches.size() ? (w.dir > 0 ? in.at(w.stretch).b : in.at(w.stretch).a) : StationId::none;
        const auto where = name(ref(w.stretch, w.track));
        return to == StationId::none ? trf("%s runs out of the line", where.c_str()) : trf("%s runs toward %s", where.c_str(), in.at(to).name.c_str());
    }
    }
    return {};
}

std::string span_text(std::int64_t ticks) {
    const auto seconds = (ticks + ticks_per_second - 1) / ticks_per_second;
    if (seconds < 60) return trf("%d s", static_cast<int>(seconds));
    if (seconds % 60 == 0) return trf("%d min", static_cast<int>(seconds / 60));
    return trf("%d min %d s", static_cast<int>(seconds / 60), static_cast<int>(seconds % 60));
}

std::string clock_text(Tick tick, std::int64_t start_s, bool tenths) {
    const auto total = start_s + static_cast<std::int64_t>(tick / ticks_per_second);
    const int h = static_cast<int>((total / 3600) % 24);
    const int m = static_cast<int>((total / 60) % 60);
    const int s = static_cast<int>(total % 60);
    char buffer[24];
    if (tenths) std::snprintf(buffer, sizeof buffer, "%02d:%02d:%02d.%d", h, m, s, static_cast<int>(tick % ticks_per_second));
    else std::snprintf(buffer, sizeof buffer, "%02d:%02d:%02d", h, m, s);
    return buffer;
}

static std::string words(const Reason& r, const Infrastructure& in, const State* st) {
    const auto s = bare(r.subject, in, st);
    const auto b = bare(r.by, in, st);
    switch (r.code) {
    case ReasonCode::none: return {};
    case ReasonCode::no_path: return trf("no route from %s to %s", s.c_str(), b.c_str());
    case ReasonCode::section_locked:
        return b.empty() ? trf("section %s is locked", s.c_str()) : trf("section %s is locked in route %s", s.c_str(), b.c_str());
    case ReasonCode::section_occupied: {
        const auto* train = st && r.subject.kind == ObjectRef::section ? st->train_in(static_cast<SectionId>(r.subject.id)) : nullptr;
        return train ? trf("section %s is occupied (train %s)", s.c_str(), train->number.c_str()) : trf("section %s is occupied", s.c_str());
    }
    case ReasonCode::section_blocked: return trf("section %s is blocked", s.c_str());
    case ReasonCode::track_closed: return trf("track %s is closed for traffic", s.c_str());
    case ReasonCode::switch_locked:
        return b.empty() ? trf("switch %s is locked", s.c_str()) : trf("switch %s is locked in route %s", s.c_str(), b.c_str());
    case ReasonCode::switch_blocked: return trf("switch %s is blocked in the other position", s.c_str());
    case ReasonCode::switch_local: return trf("switch %s is under local control", s.c_str());
    case ReasonCode::switch_no_control: return trf("switch %s has no control of its position", s.c_str());
    case ReasonCode::switch_occupied: return trf("switch %s cannot be thrown: section %s is occupied", s.c_str(), b.c_str());
    case ReasonCode::conflicting_route: return trf("conflicting route %s", s.c_str());
    // A console's route is refused with it and the server's own waits with it (rules 11): the words fit both.
    case ReasonCode::stretch_direction: return trf("the stretch runs the other way (%s)", s.c_str());
    case ReasonCode::stretch_occupied: return trf("the stretch is occupied (%s)", s.c_str());
    case ReasonCode::stretch_departure: return trf("a departure onto the stretch is set (%s)", s.c_str());
    case ReasonCode::stretch_changing: return trf("the stretch's direction is changing (%s)", s.c_str());
    case ReasonCode::block_occupied: return trf("the first block section %s is occupied", s.c_str());
    case ReasonCode::signal_blocked: return trf("signal %s is blocked", s.c_str());
    case ReasonCode::signal_fault: return trf("signal %s: a permissive lamp has burnt out", s.c_str());
    case ReasonCode::route_already_set: return trf("route %s is already set from signal %s", s.c_str(), b.c_str());
    case ReasonCode::route_ended: return tr("the route has already ended");
    case ReasonCode::route_in_use: return tr("the route is used by a train: only an artificial release frees it");
    case ReasonCode::route_not_closed: return trf("signal %s needs no reopening", s.c_str());
    case ReasonCode::no_route_from: return trf("no route is set from signal %s", s.c_str());
    case ReasonCode::not_locked: return s.empty() ? std::string(tr("no locked section is chosen")) : trf("section %s is not locked", s.c_str());
    case ReasonCode::already_so: return tr("it is so already");
    case ReasonCode::release_running: return trf("section %s is being released already", s.c_str());
    case ReasonCode::not_your_station:
        return s.empty() ? std::string(tr("not your station")) : trf("not your station: %s (controlled by %s)", s.c_str(), controller(r.by, st).c_str());
    case ReasonCode::not_your_section: return trf("station %s is of another dispatch section", s.c_str());
    case ReasonCode::route_already_queued: return trf("route %s is in the queue already", s.c_str());
    case ReasonCode::too_many_commands: return tr("too many commands in a row: the server takes about 20 a second from one console; give it again in a moment");
    case ReasonCode::not_addressed: return trf("there is no directive for you at station %s", s.c_str());
    case ReasonCode::request_pending: return trf("station %s: the request is with the DNC already", s.c_str());
    case ReasonCode::already_yours: return trf("station %s is yours already", s.c_str());
    case ReasonCode::needs_reason: return tr("a responsible command needs its reason");
    case ReasonCode::token_invalid: return tr("the confirmation is out of date: give the command again");
    case ReasonCode::state_changed: return tr("the state has changed: confirm again");
    case ReasonCode::not_built: return tr("this is not possible here");
    case ReasonCode::will_release: return trf("section %s will be released after %s", s.c_str(), span_text(r.eta_ticks).c_str());
    case ReasonCode::will_throw: return trf("switch %s will be thrown without the check of its section", s.c_str());
    case ReasonCode::will_invite: return trf("the invitation at %s will burn while you hold the right button", s.c_str());
    case ReasonCode::will_open_track: return trf("track %s will be opened for traffic", s.c_str());
    case ReasonCode::beyond_consent: return tr("waits for the consent of the neighbouring station's DSP and of the DNC");
    case ReasonCode::beyond_permitted: return trf("shunting beyond entry signal %s is permitted: no train goes onto that track of the stretch", s.c_str());
    case ReasonCode::beyond_not_back: return trf("the move is still beyond entry signal %s: section %s is occupied", s.c_str(), b.c_str());
    case ReasonCode::will_permit_beyond:
        return trf("the way to entry signal %s will be locked and the white lit; no train goes onto that track of the stretch until the move is back", s.c_str());
    case ReasonCode::will_take_staff:
        return trf("the key-staff of %s will be withdrawn and handed to the driver: the stretch is locked from both ends until it is put back", s.c_str());
    case ReasonCode::beyond_phone:
        return tr("by the wrong track with a one-way automatic block a move goes out by the telephone means of communication and a ДУ-50 form; this is not done yet");
    case ReasonCode::stretch_one_way: return trf("%s has a one-way automatic block: its direction is not changed", s.c_str());
    case ReasonCode::invitation_wrong_track:
        return trf("no invitation at %s for a departure onto the wrong track: the train leaves by the exit signal or by a written permission", s.c_str());
    case ReasonCode::invitation_no_block:
        return trf("no invitation at exit signal %s: it is given only onto a double-track stretch with an automatic block; here the train leaves "
                   "by the exit signal or by a written permission",
                   s.c_str());
    case ReasonCode::invitation_no_light: return trf("signal %s has no invitation light", s.c_str());
    case ReasonCode::sends_already: return trf("you send on this track already; its direction is changed by station %s, when it is to send", b.c_str());
    case ReasonCode::compound_off: return trf("station %s: routes to a far signal are off", s.c_str());
    case ReasonCode::crossing_closing: return trf("level crossing %s is closing: the signal opens when it is closed", s.c_str());
    case ReasonCode::crossing_in_route: return trf("cancel route %s first: a train goes by it over level crossing %s", s.c_str(), b.c_str());
    case ReasonCode::crossing_train: return trf("a train is on level crossing %s or runs to it", s.c_str());
    case ReasonCode::crossing_automatic: return trf("level crossing %s is on a stretch: it closes and opens by itself", s.c_str());
    case ReasonCode::no_consent: return trf("no consent of station %s (%s)", b.c_str(), s.c_str());
    case ReasonCode::waits_arrival: return trf("the stretch is closed until station %s gives the arrival (%s)", b.c_str(), s.c_str());
    case ReasonCode::consent_stands: return trf("the consent of station %s stands (%s)", b.c_str(), s.c_str());
    case ReasonCode::no_train_arrived: return trf("no train has arrived: only the artificial arrival frees the stretch (%s)", s.c_str());
    case ReasonCode::semi_automatic: return trf("the block is semi-automatic: ask the neighbouring station's consent (%s)", s.c_str());
    case ReasonCode::flank_locked: return trf("flank switch %s is locked the other way in route %s", s.c_str(), b.c_str());
    case ReasonCode::flank_occupied: return trf("flank switch %s cannot be thrown: section %s is occupied", s.c_str(), b.c_str());
    case ReasonCode::flank_held: return trf("flank switch %s is blocked in the other position or under local control", s.c_str());
    case ReasonCode::flank_no_control: return trf("flank switch %s has no control of its position", s.c_str());
    case ReasonCode::flank_of: return trf("switch %s is a flank one of route %s: it cannot be thrown", s.c_str(), b.c_str());
    case ReasonCode::tight_occupied: return trf("section %s is occupied: it does not clear the way at switch %s", s.c_str(), b.c_str());
    case ReasonCode::route_off: return trf("route %s is switched off by the map's author", s.c_str());
    case ReasonCode::banned: return trf("a ban of the map's author: %s", b.c_str());
    case ReasonCode::hump_lit: return trf("hump signal %s is lit: cars are humped", s.c_str());
    case ReasonCode::hump_area: return trf("it is on the console of the hump of station %s", s.c_str());
    case ReasonCode::hump_consent: return trf("the hump has not given its consent to pushing onto %s", s.c_str());
    case ReasonCode::hump_pull_up: return trf("pulling up to signal %s is not allowed by the hump", s.c_str());
    case ReasonCode::hump_light: return trf("signal %s has no such light", s.c_str());
    case ReasonCode::will_arrive: return trf("the stretch will be freed with no train arrived; make sure that it is free (%s)", s.c_str());
    }
    return {};
}

std::string describe(const Reason& r, const Infrastructure& in, const State* st) {
    return describe(std::vector<Reason>{r}, in, st);
}

std::string describe(const std::vector<Reason>& reasons, const Infrastructure& in, const State* st) {
    std::string text;
    auto route = RouteId::none;
    for (const auto& r : reasons) {
        if (!text.empty()) text += "; ";
        // Of a compound route: which of its routes, once for the reasons that follow; not where the reason names it itself.
        const bool known = ix(r.route) < in.routes.size();
        const bool named = known && r.subject.kind == ObjectRef::route && bare(r.subject, in, st) == in.at(r.route).name;
        if (r.route != route && known && !named) text += trf("route %s: ", in.at(r.route).name.c_str());
        if (!named) route = r.route;
        text += words(r, in, st);
    }
    return text;
}

} // namespace openrts::signalling
