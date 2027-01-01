// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The author's edits on a line (include/openrts/signalling/author_rules.hpp).

#include <openrts/signalling/author_rules.hpp>

#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/coding.hpp>
#include <openrts/signalling/flanks.hpp>
#include <openrts/signalling/lights.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <set>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

constexpr std::string_view track_dash = " — ";
// ИСИ-2021, 1.3 and ПТЭ: a reduced speed where no other is set, and a shunting move past its signal.
constexpr int reduced_speed = 40, shunting_speed = 25;

std::string station_in(const std::string_view key) { return std::string(key.substr(0, std::min(key.find(':'), key.size()))); }

struct Finder {
    const AuthorEdits& edits;
    const Infrastructure& in;
    AuthorOnLine out;

    void say(const AuthorProblem::Kind kind, const std::string& name, std::string text, const StationId station = StationId::none, const RouteId route = RouteId::none, const SectionId section = SectionId::none, const std::int32_t ban = -1) {
        // One of an edit: its texts together.
        for (auto& p : out.problems)
            if (p.kind == kind && p.name == name && p.ban == ban) {
                p.text += "; " + text;
                return;
            }
        out.problems.push_back({kind, name, std::move(text), ban, station, route, section});
    }

    [[nodiscard]] SwitchId switch_of(const StationId station, const std::string& name) const {
        if (const auto id = in.sw(in.at(station).name + ":" + name); id != SwitchId::none) return id;
        return in.sw(name);
    }

    void routes() {
        for (const auto& [key, e] : edits.routes) {
            const auto id = named_route(in, key, e.way);
            const auto station = in.station(station_in(key));
            if (id == RouteId::none) {
                say(AuthorProblem::Kind::route_gone, key, e.way.empty() || in.route(key) == RouteId::none ? tr("there is no such route any more") : trf("it goes another way now: %s", way_text(in, in.route(key)).c_str()), station, in.route(key));
                continue;
            }
            const auto& r = in.at(id);
            const auto changed = [&](std::string text) { say(AuthorProblem::Kind::route_changed, key, std::move(text), r.station, id); };
            AuthorRules::OfRoute of;
            of.route = id;
            of.off = e.enabled && !e.enabled->set;
            if (e.speed) {
                const auto now = derived_speed(in, id);
                if (e.speed->was != now && e.speed->was && e.speed->set != now)
                    changed(now ? trf("%d km/h over %d, and now it is %d", e.speed->set, *e.speed->was, *now) : trf("%d km/h over %d, and now there is no limit", e.speed->set, *e.speed->was));
                else of.speed_kmh = e.speed->set;
            }
            const auto guards = in.guards_of(id);
            const auto guard = [&](const SwitchId sw) { return std::find_if(guards.begin(), guards.end(), [&](const RouteGuard& g) { return g.sw == sw; }); };
            for (const auto& w : e.add) {
                const auto sw = switch_of(r.station, w.sw);
                const auto own = std::find_if(r.switches.begin(), r.switches.end(), [&](const SwitchSetting& s) { return s.sw == sw; });
                if (sw == SwitchId::none) changed(trf("there is no switch %s", w.sw.c_str()));
                else if (own != r.switches.end()) changed(own->flank ? trf("switch %s is thrown with the route's own one", w.sw.c_str()) : trf("switch %s is on the route itself", w.sw.c_str()));
                else if (const auto g = guard(sw); g != guards.end() && g->minus != w.minus) changed(trf("flank switch %s is found the other way", w.sw.c_str()));
                else of.add.push_back({sw, w.minus, true});
            }
            for (const auto& w : e.remove) {
                const auto sw = switch_of(r.station, w.sw);
                if (sw == SwitchId::none || guard(sw) == guards.end()) changed(trf("switch %s is no flank one of it any more", w.sw.c_str()));
                else of.remove.push_back(sw);
            }
            if (of.off || of.speed_kmh != 0 || !of.add.empty() || !of.remove.empty()) out.rules.routes.push_back(std::move(of));
        }
    }

    void tracks(const bool side_tracks) {
        std::optional<Coding> coding;
        for (const auto& [name, list] : edits.tracks) {
            const auto station = in.station(name);
            for (const auto& [number, e] : list) {
                const auto key = name + ":" + number;
                bool found = false, changed = false;
                if (station != StationId::none)
                    for (const auto id : in.at(station).sections) {
                        if (in.at(id).track != number) continue;
                        if (e.coded && !coding) coding.emplace(in, *AspectTable::built_in());
                        if (e.coded && !changed && changed_under(e.coded, side_tracks || coding->main_track(id))) {
                            changed = true;
                            say(AuthorProblem::Kind::track_changed, key, e.coded->set ? tr("you set it coded, and what openRTS finds has changed") : tr("you set it not coded, and what openRTS finds has changed"), station, RouteId::none, id);
                        }
                        if (e.use) out.rules.tracks.push_back({id, *e.use});
                        found = true;
                    }
                if (!found) say(AuthorProblem::Kind::track_gone, key, station == StationId::none ? trf("there is no station «%s» on this map", name.c_str()) : trf("station «%s» has no track «%s»", name.c_str(), number.c_str()), station);
            }
        }
    }

    // What is wrong with it; empty: `into` is the condition.
    [[nodiscard]] std::string condition(const AuthorEdits::When& w, const SignalId signal, AuthorRules::When& into) const {
        using What = AuthorRules::When::What;
        into.what = w.what;
        into.minus = w.minus;
        switch (w.what) {
        case What::occupied:
            into.section = in.section(w.object);
            return into.section == SectionId::none ? trf("there is no section «%s»", w.object.c_str()) : std::string();
        case What::position:
            into.sw = in.sw(w.object);
            return into.sw == SwitchId::none ? trf("there is no switch «%s»", w.object.c_str()) : std::string();
        case What::route_set:
            into.route = named_route(in, w.object, w.way);
            if (into.route == RouteId::none) return trf("there is no route «%s»", w.object.c_str());
            // A signal has one route at a time: with this one set it would never open by it, and by another it is not set.
            return in.at(into.route).start == signal ? trf("route «%s» is from the same signal", w.object.c_str()) : std::string();
        case What::direction: break;
        }
        const auto colon = w.object.rfind(':');
        const auto name = w.object.substr(0, colon), number = colon == std::string::npos ? std::string() : w.object.substr(colon + 1);
        const auto dash = name.find(track_dash);
        auto id = in.stretch(name);
        if (id == StretchId::none && dash != std::string::npos) id = in.stretch(name.substr(dash + track_dash.size()) + std::string(track_dash) + name.substr(0, dash));
        if (id == StretchId::none) return trf("there is no stretch «%s» on this map", name.c_str());
        const auto& s = in.at(id);
        const auto at = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const StretchTrack& t) { return t.name == number; });
        if (at == s.tracks.end()) return trf("the stretch «%s» has no track «%s»", name.c_str(), number.c_str());
        const auto to = s.name.find(track_dash);
        const auto a = s.name.substr(0, to), b = to == std::string::npos ? std::string() : s.name.substr(to + track_dash.size());
        if (w.toward != a && w.toward != b) return trf("the stretch «%s» does not lead to «%s»", name.c_str(), w.toward.c_str());
        into.stretch = id;
        into.track = static_cast<std::uint8_t>(at - s.tracks.begin());
        into.dir = w.toward == b ? std::int8_t{+1} : std::int8_t{-1};
        return {};
    }

    void bans() {
        for (std::size_t i = 0; i < edits.bans.size(); ++i) {
            const auto& e = edits.bans[i];
            const auto& of = e.route.empty() ? e.signal : e.route;
            AuthorRules::Ban ban;
            ban.text = e.text;
            const auto gone = [&](std::string text) { say(AuthorProblem::Kind::ban_gone, e.text, std::move(text), in.station(station_in(of)), RouteId::none, SectionId::none, static_cast<std::int32_t>(i)); };
            std::string wrong;
            if (e.route.empty()) {
                ban.signal = in.signal(e.signal);
                if (ban.signal == SignalId::none) wrong = trf("there is no signal «%s»", e.signal.c_str());
                else if (in.at(ban.signal).kind == SignalKind::block) wrong = trf("signal «%s» is a block one: a train opens and closes it, not a route", e.signal.c_str());
            } else {
                ban.route = named_route(in, e.route, e.way);
                if (ban.route == RouteId::none) wrong = trf("there is no route «%s»", e.route.c_str());
                else ban.signal = in.at(ban.route).start;
            }
            for (const auto& w : e.when) {
                AuthorRules::When when;
                if (wrong.empty()) wrong = condition(w, ban.signal, when);
                ban.when.push_back(when);
            }
            // (A ban of half its conditions would be stricter than he said: it is left out whole.)
            if (!wrong.empty()) gone(std::move(wrong));
            else out.rules.bans.push_back(std::move(ban));
        }
    }
};

} // namespace

AuthorOnLine author_rules(const AuthorEdits& edits, const Infrastructure& in, const bool side_tracks) {
    Finder f{edits, in, {}};
    f.routes();
    f.tracks(side_tracks);
    f.bans();
    return std::move(f.out);
}

std::vector<std::string> stations_named(const AuthorEdits& edits) {
    std::set<std::string> names;
    for (const auto& [key, route] : edits.routes) {
        names.insert(station_in(key));
        for (const auto* list : {&route.add, &route.remove})
            for (const auto& w : *list)
                if (w.sw.find(':') != std::string::npos) names.insert(station_in(w.sw));
    }
    for (const auto& ban : edits.bans) {
        names.insert(station_in(ban.route.empty() ? ban.signal : ban.route));
        for (const auto& w : ban.when)
            if (w.what != AuthorRules::When::What::direction) names.insert(station_in(w.object));
    }
    return {names.begin(), names.end()};
}

std::string way_text(const Infrastructure& in, const RouteId route) {
    if (route == RouteId::none) return {};
    std::string text;
    for (const auto& w : in.at(route).switches)
        if (!w.flank) text += (text.empty() ? "" : " ") + in.at(w.sw).number + (w.minus ? "-" : "+");
    return text;
}

std::string way_needed(const Infrastructure& in, const RouteId route) {
    const auto& r = in.at(route);
    for (const auto id : in.at(r.station).routes) {
        const auto& o = in.at(id);
        if (id != route && o.start == r.start && o.kind == r.kind && o.destination == r.destination && o.beyond == r.beyond && o.end_signal == r.end_signal && o.next_signal == r.next_signal) return way_text(in, route);
    }
    return {};
}

RouteId named_route(const Infrastructure& in, const std::string_view key, const std::string_view way) {
    const auto id = in.route(key);
    if (id != RouteId::none && (ix(id) >= in.table_routes() || way.empty() || way_text(in, id) == way)) return ix(id) < in.table_routes() ? id : RouteId::none;
    if (way.empty()) return RouteId::none;
    const auto station = in.station(station_in(key));
    if (station == StationId::none) return RouteId::none;
    std::vector<RouteId> found;
    for (const auto other : in.at(station).routes) {
        const auto& r = in.at(other);
        const auto from = in.at(station).name + ":" + in.at(r.start).name + "-";
        if (!key.starts_with(from)) continue;
        if (way_text(in, other) == way) found.push_back(other);
    }
    // A train route and a shunting one may go the same way: « м» ends the latter's name, before its number.
    const bool shunting = key.find(" м") != std::string_view::npos;
    for (const auto other : found)
        if (found.size() == 1 || shunting == (in.at(other).kind == RouteKind::shunting)) return other;
    return RouteId::none;
}

std::optional<int> derived_speed(const Infrastructure& in, const RouteId route) {
    const auto& r = in.at(route);
    if (r.kind == RouteKind::shunting) return shunting_speed;
    return two_yellows(in, r) ? std::optional(reduced_speed) : std::nullopt;
}

} // namespace openrts::signalling
