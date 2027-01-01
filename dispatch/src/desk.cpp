// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// АРМ ДСП in work (desk.hpp): the console filled from the mirrored state
// each frame, and the dispatcher's clicks made into commands.

#include <openrts/dispatch/desk.hpp>

#include "line_block.hpp"
#include <openrts/dispatch/sounds.hpp>
#include <openrts/dispatch/why_block.hpp>

#include <openrts/signalling/flanks.hpp>
#include <openrts/signalling/reasons.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <span>
#include <tuple>
#include <utility>
#include <variant>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

namespace sg = signalling;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

template <class... Ts> struct overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts> overloaded(Ts...) -> overloaded<Ts...>;

constexpr sg::Tick hold_beat = 2; // an invitation's hold is repeated every 0.2 s of game time

diagram::Aspect aspect_of(const sg::Aspect a) {
    switch (a) {
    case sg::Aspect::red: return diagram::Aspect::red;
    case sg::Aspect::yellow: return diagram::Aspect::yellow;
    case sg::Aspect::two_yellow: return diagram::Aspect::two_yellow;
    case sg::Aspect::two_yellow_flashing: return diagram::Aspect::yellow_flashing_yellow;
    case sg::Aspect::green: return diagram::Aspect::green;
    case sg::Aspect::white: return diagram::Aspect::white;
    case sg::Aspect::blue: return diagram::Aspect::blue;
    case sg::Aspect::invitation: return diagram::Aspect::invitation;
    case sg::Aspect::off: return diagram::Aspect::off;
    case sg::Aspect::yellow_flashing: return diagram::Aspect::yellow_flashing;
    case sg::Aspect::yellow_white: return diagram::Aspect::yellow_white;
    case sg::Aspect::green_white: return diagram::Aspect::green_white;
    case sg::Aspect::two_yellow_white: return diagram::Aspect::two_yellow_white;
    case sg::Aspect::two_yellow_flashing_white: return diagram::Aspect::yellow_flashing_yellow_white;
    case sg::Aspect::three_yellow: return diagram::Aspect::three_yellow;
    case sg::Aspect::yellow_green: return diagram::Aspect::yellow_green;
    }
    return diagram::Aspect::red;
}

const char* aspect_text(const sg::Aspect a) {
    switch (a) {
    case sg::Aspect::red: return tr("red (a signal's light)");
    case sg::Aspect::yellow: return tr("one yellow");
    case sg::Aspect::two_yellow: return tr("two yellows");
    case sg::Aspect::two_yellow_flashing: return tr("two yellows, the upper one flashing");
    case sg::Aspect::green: return tr("green (a signal's light)");
    case sg::Aspect::white: return tr("lunar white");
    case sg::Aspect::blue: return tr("blue (a signal's light)");
    case sg::Aspect::invitation: return tr("invitation: red and flashing lunar white");
    case sg::Aspect::off: return tr("dark: the lamp has burnt out");
    case sg::Aspect::yellow_flashing: return tr("one yellow flashing");
    case sg::Aspect::yellow_white: return tr("one yellow and the lunar white");
    case sg::Aspect::green_white: return tr("green and the lunar white");
    case sg::Aspect::two_yellow_white: return tr("two yellows and the lunar white");
    case sg::Aspect::two_yellow_flashing_white: return tr("two yellows, the upper one flashing, and the lunar white");
    case sg::Aspect::three_yellow: return tr("three yellows");
    case sg::Aspect::yellow_green: return tr("one yellow and one green");
    }
    return "";
}

// What the mast shows: a closed shunting signal with a red lens for the blue one is red.
const char* shown_text(const sg::Signal& mast, const sg::Aspect a) {
    const auto has = [&](const std::string_view lens) { return mast.lenses.find(lens) != std::string::npos; };
    return aspect_text(a == sg::Aspect::blue && !has("С") && has("К") ? sg::Aspect::red : a);
}

bool permissive(const sg::Aspect a) {
    return sg::train_aspect(a) || a == sg::Aspect::white;
}

const char* signal_kind_text(const sg::Signal& s) {
    if (s.inward) return tr("signal onto a depot's track");
    switch (s.kind) {
    case sg::SignalKind::entry: return s.wrong_track ? tr("entry signal from the wrong track") : tr("entry signal");
    case sg::SignalKind::exit: return tr("exit signal");
    case sg::SignalKind::block: return tr("block signal");
    case sg::SignalKind::shunt: return tr("shunting signal");
    case sg::SignalKind::route: return tr("route signal");
    }
    return "";
}

// The interlocking's crossing under a pick; none: the line has none of that number (an older server's).
sg::RoadId road_of(const sg::Infrastructure& in, const diagram::Pick& pick) {
    if (pick.kind != diagram::PickKind::crossing) return sg::RoadId::none;
    const int n = std::atoi(pick.key.c_str());
    return n >= 0 && static_cast<std::size_t>(n) < in.road_crossings.size() && !in.road_crossings[static_cast<std::size_t>(n)].places.empty()
               ? static_cast<sg::RoadId>(n) : sg::RoadId::none;
}

std::string countdown(const sg::Tick until, const sg::Tick now) {
    const auto left = until > now ? (until - now + sg::ticks_per_second - 1) / sg::ticks_per_second : 0;
    char text[32];
    std::snprintf(text, sizeof text, "%d:%02d", static_cast<int>(left / 60), static_cast<int>(left % 60));
    return text;
}

// How long something has lasted, "0:47".
std::string elapsed(const sg::Tick since, const sg::Tick now) {
    const auto passed = now > since ? (now - since) / sg::ticks_per_second : 0;
    char text[32];
    std::snprintf(text, sizeof text, "%d:%02d", static_cast<int>(passed / 60), static_cast<int>(passed % 60));
    return text;
}

const char* directive_label(const Directive d) {
    switch (d) {
    case Directive::train_route: return tr("Train route");
    case Directive::shunting_route: return tr("Shunting (a directive)");
    case Directive::cancel: return tr("Cancel a route");
    case Directive::invitation: return tr("Invitation (a directive)");
    case Directive::switches: return tr("Points (a directive)");
    case Directive::release: return tr("Artificial release");
    case Directive::close_track: return tr("Close a track");
    case Directive::direction: return tr("Change of direction");
    case Directive::auto_working: return tr("Auto working");
    case Directive::other: return tr("An object's command");
    case Directive::beyond_entry: return tr("Out past the entry signal");
    }
    return "";
}

const char* directive_hint(const Directive d) {
    switch (d) {
    case Directive::train_route:
    case Directive::shunting_route: return tr("LMB: the start signal, LMB: the end, RMB: confirm; Esc drops it");
    case Directive::cancel: return tr("LMB: the start signal of a set route, RMB: confirm; Esc drops it");
    case Directive::invitation:
        return tr("LMB: the start signal, LMB: the end, RMB, the responsible command's window; then hold RMB on the diagram: the light burns while it is held");
    case Directive::switches: return tr("LMB: a switch, RMB: throw it to its other position; Esc drops it");
    case Directive::release: return tr("LMB: the locked sections to release, RMB, the responsible command's window; Esc drops it");
    case Directive::close_track: return tr("LMB: a track, RMB: close it (opening it again is a responsible command); Esc drops it");
    case Directive::direction: return tr("LMB: a track of a stretch (or its button under the diagram), RMB: confirm; Esc drops it");
    case Directive::auto_working: return tr("LMB: the start signal of a set route, RMB: switch its auto working on or off; Esc drops it");
    case Directive::other: return tr("RMB on the diagram: confirm; Esc drops it");
    case Directive::beyond_entry:
        return tr("LMB: the signal the move starts from, LMB: the entry signal it goes out past, RMB: confirm (with a key-staff: the responsible command's window); Esc drops it");
    }
    return "";
}

// «Выезд за входной»: the entry signals a move from `start` may be let out past.
std::vector<sg::SignalId> beyond_entries(const sg::Infrastructure& in, const sg::SignalId start) {
    std::vector<sg::SignalId> entries;
    for (std::size_t i = in.table_routes(); i < in.routes.size(); ++i)
        if (in.routes[i].start == start) entries.push_back(in.routes[i].end_signal);
    return entries;
}

// ... and its row in the queue: «Выезд за Н: Ч5, путь II».
std::string beyond_title(const sg::Infrastructure& in, const sg::Route& r) {
    const auto& entry = in.at(r.end_signal);
    const auto& start = in.at(r.start).name;
    if (entry.behind != sg::SectionId::none)
        if (const auto& past = in.at(entry.behind); past.stretch != sg::StretchId::none)
            return trf("Out past %s: %s, track %s", entry.name.c_str(), start.c_str(), in.at(past.stretch).tracks[past.stretch_track].name.c_str());
    return trf("Out past %s: %s", entry.name.c_str(), start.c_str());
}

const sg::Route* find_route(const sg::Infrastructure& in, const sg::SignalId start, const sg::RouteEnd& end, const sg::RouteKind kind,
                            const std::span<const sg::VariantId> through = {}) {
    // The interlocking's own search (a move toward a stretch is picked by the shunting signal it ends behind).
    return sg::find_route(in, start, through, end.signal, end.section, kind);
}

bool any_route_from(const sg::Infrastructure& in, const sg::SignalId start, const sg::RouteKind kind) {
    const auto from = in.routes_from(start);
    return std::any_of(from.begin(), from.end(), [&](const sg::RouteId id) { return in.at(id).kind == kind; });
}

// A band on the diagram: its edges' ends in the train's order (`dir_at`: the way it runs over each), in
// runs of the edges kept (`keep` empty: all of them).
template <class DirAt>
std::vector<std::vector<diagram::Point>> band_runs(const sg::Infrastructure& in, const std::vector<std::uint32_t>& edges, const DirAt& dir_at,
                                                   const std::function<bool(sg::SectionId)>& keep, const std::map<std::uint32_t, std::vector<diagram::Point>>* shapes) {
    std::vector<std::vector<diagram::Point>> runs;
    std::vector<diagram::Point> run;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto e = edges[i];
        const int dir = dir_at(i);
        const auto& edge = in.edges[e];
        if (keep && !keep(edge.section)) {
            if (run.size() > 1) runs.push_back(run);
            run.clear();
            continue;
        }
        if (shapes) {
            // A real route's line: the edge as the diagram has it, in the train's order; one that is not on this
            // diagram breaks the band.
            const auto it = shapes->find(e);
            if (it == shapes->end()) {
                if (run.size() > 1) runs.push_back(run);
                run.clear();
                continue;
            }
            auto points = it->second;
            if (dir < 0) std::reverse(points.begin(), points.end());
            const auto apart = [](const diagram::Point& p, const diagram::Point& q) { return std::abs(p.x - q.x) > 0.05f || std::abs(p.y - q.y) > 0.05f; };
            if (!run.empty() && apart(run.back(), points.front())) {
                if (run.size() > 1) runs.push_back(run);
                run.clear();
            }
            for (const auto& point : points)
                if (run.empty() || apart(run.back(), point)) run.push_back(point);
            continue;
        }
        const auto& from = in.nodes[dir > 0 ? edge.a : edge.b];
        const auto& to = in.nodes[dir > 0 ? edge.b : edge.a];
        if (run.empty()) run.push_back({from.x, from.y});
        run.push_back({to.x, to.y});
    }
    if (run.size() > 1) runs.push_back(run);
    return runs;
}

// A route's.
std::vector<std::vector<diagram::Point>> route_runs(const sg::Infrastructure& in, const sg::Route& r, const std::function<bool(sg::SectionId)>& keep,
                                                    const std::map<std::uint32_t, std::vector<diagram::Point>>* shapes = nullptr) {
    // A route that stands: with the dead-end track it has locked (Route::tail), by `keep`.
    auto edges = r.path;
    if (keep) edges.insert(edges.end(), r.tail.begin(), r.tail.end());
    return band_runs(in, edges, [&](const std::size_t i) { return r.dir_at(i); }, keep, shapes);
}

// ... and of the way to its group signal from the track picked; null: it has none.
std::vector<std::vector<diagram::Point>> lead_runs(const sg::Infrastructure& in, const sg::GroupSignal::Way* const way, const std::function<bool(sg::SectionId)>& keep,
                                                   const std::map<std::uint32_t, std::vector<diagram::Point>>* shapes = nullptr) {
    if (!way) return {};
    std::vector<int> dirs;
    int dir = way->dir;
    for (const auto e : way->path) {
        dirs.push_back(dir);
        if (in.nodes[in.far_node(e, dir)].turns) dir = -dir; // Node::turns
    }
    return band_runs(in, way->path, [&](const std::size_t i) { return dirs[i]; }, keep, shapes);
}

Item button(std::string text, std::string action, const bool responsible = false) {
    Item it;
    it.kind = "button";
    it.text = std::move(text);
    it.action = std::move(action);
    it.responsible = responsible;
    return it;
}

} // namespace

Desk::Desk(Client& client, const sg::StationId station, const diagram::Layout& layout) : client_(client), station_(station), layout_(layout) {
    console.layout = &layout_;
    take_lenses();
    const auto& in = client.infra();
    const auto stub_of = [&](const std::string& name) {
        Stub s;
        s.name = name;
        s.section = in.section(key(name));
        if (s.section != sg::SectionId::none) {
            s.stretch = in.at(s.section).stretch;
            s.track = in.at(s.section).stretch_track;
        }
        return s;
    };
    for (const auto& p : layout_.pieces) {
        if (p.stretch_dir == 0 || std::any_of(stubs_.begin(), stubs_.end(), [&](const Stub& s) { return s.name == p.section; })) continue;
        auto stub = stub_of(p.section);
        // "Ч-2" of a stretch with one block: the track its nearer arrow, "Ч-1", stands on.
        if (const auto dash = p.section.rfind('-'); stub.stretch == sg::StretchId::none && dash != std::string::npos) {
            const auto nearer = stub_of(p.section.substr(0, dash) + "-1");
            stub.stretch = nearer.stretch;
            stub.track = nearer.track;
        }
        stubs_.push_back(std::move(stub));
    }
    for (auto& s : stubs_) {
        const auto dash = s.name.rfind('-');
        const auto base = s.name.substr(0, dash);
        s.farther = dash == std::string::npos || std::none_of(stubs_.begin(), stubs_.end(), [&](const Stub& o) {
            return o.name.size() == s.name.size() && o.name.starts_with(base + "-") && o.name > s.name;
        });
    }
    // Which way each of them leads off the station. A real route's diagram may lie turned about to the line's odd
    // direction, whole or one of its parts (slice.cpp), so the direction alone does not say it (found 2026-12-29:
    // both arrows of Березовский pointed off it while its tracks were set to receive).
    // Two entry signals of one name (Новокузнецк-Северный's «Н» at both ends): their arrows cannot be told apart, and
    // run by the line as ever.
    const auto middle = [&](const std::string& name) -> std::optional<double> {
        std::optional<double> x;
        for (const auto& p : layout_.pieces) {
            if (p.stretch_dir == 0 || p.section != name) continue;
            if (x) return std::nullopt;
            x = (p.a.x + p.b.x) / 2;
        }
        return x;
    };
    for (auto& s : stubs_) {
        const auto base = s.name.substr(0, s.name.rfind('-'));
        const auto nearer = middle(base + "-1"), farther = middle(base + "-2");
        if (nearer && farther && *nearer != *farther) s.out = *farther > *nearer ? +1 : -1;
        if (s.out == 0 || s.stretch == sg::StretchId::none) continue;
        const auto& stretch = in.at(s.stretch);
        if ((stretch.a == station_) != (stretch.b == station_)) s.odd = stretch.a == station_ ? s.out : -s.out;
    }
    console.live = true;
    console.yscale = 1.22f;
    console.station_tabs = {{trf("Station %s", client.infra().at(station).name.c_str()), "station"}};
}

void Desk::take_lenses() {
    for (auto& g : layout_.signals) {
        const auto id = client_.infra().signal(key(g.name));
        if (id != sg::SignalId::none) g.lenses = sg::lenses_shown(client_.infra(), id);
    }
}

void Desk::show_layout(const diagram::Layout& layout, const std::map<std::uint32_t, std::vector<diagram::Point>>* on) {
    layout_ = layout;
    take_lenses();
    shapes = on;
    // Scrolled and scaled anew.
    console.scrolled_layout = nullptr;
    console.zoom_unit = 0.0f;
    console.zoom_anchor.reset();
}

void Desk::for_hump(const sg::Hump& hump) {
    hump_ = &hump;
    directive_ = usual();
    console.station_tabs = {{trf("Hump yard of %s", client_.infra().at(station_).name.c_str()), "station"}};
}

const std::string* Desk::drawn_as(const sg::SectionId section) const {
    const auto& info = client_.infra().at(section);
    if (info.station == station_) return layout_.section_middle(info.name) ? &info.name : nullptr;
    for (const auto& s : stubs_)
        if (s.section == section) return &s.name;
    return nullptr;
}

int Desk::odd_on_diagram(const sg::SectionId section) const {
    // A block past the entry signal is this station's section or the other one's: its arrow says it either way, and
    // no shape does (dispatchers 2026-12-31: the plate of 2501 turned round as it left Ильичёвск-I for Березовский).
    for (const auto& s : stubs_)
        if (s.section == section) return s.odd;
    const auto& info = client_.infra().at(section);
    if (info.station != station_ || !shapes) return +1;
    double along = 0.0;
    for (const auto e : info.edges)
        if (const auto it = shapes->find(e); it != shapes->end() && it->second.size() > 1) along += it->second.back().x - it->second.front().x;
    return along < 0.0 ? -1 : +1;
}

std::string Desk::key(const std::string_view name) const {
    std::string k = client_.infra().at(station_).name;
    k += ':';
    k += name;
    return k;
}

const sg::RouteInstance* Desk::instance_from(const sg::SignalId signal, const bool waiting_too) const {
    const auto& in = client_.infra();
    const sg::RouteInstance* waiting = nullptr;
    const sg::RouteInstance* out = nullptr; // a permission that stands past an entry signal: no route of the signal's now
    for (const auto& inst : client_.state().routes) {
        if (in.at(inst.route).start != signal) continue;
        if (inst.phase == sg::Phase::beyond) {
            out = &inst;
            continue;
        }
        if (inst.phase != sg::Phase::waiting) return &inst;
        if (!waiting) waiting = &inst;
    }
    if (waiting_too && waiting) return waiting;
    return waiting_too ? out : nullptr;
}

bool Desk::consent_asked(const sg::RouteInstance& inst) const {
    if (!inst.consent_wanted) return false;
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto& me = client_.hello().you;
    const auto& way = in.at(inst.route);
    const auto neighbour = sg::beyond_neighbour(in, way.end_signal);
    // The ДНЦ's, at the station that asks or at the one the stretch leads to; the ДСП's of the latter, who holds it.
    if (me.role == sg::Role::dnc) return (inst.consent_missing & 1) != 0 && (way.station == station_ || neighbour == station_);
    if (me.role != sg::Role::dsp || neighbour != station_ || (inst.consent_missing & 2) == 0) return false;
    const auto& s = st.stations[ix(station_)];
    return s.control == sg::Control::dsp && s.user == me.user;
}

const sg::RouteInstance* Desk::beyond_past(const sg::SignalId entry) const {
    if (entry == sg::SignalId::none) return nullptr;
    const auto& in = client_.infra();
    for (const auto& inst : client_.state().routes)
        if (const auto& r = in.at(inst.route); r.beyond_entry && r.end_signal == entry) return &inst;
    return nullptr;
}

std::optional<diagram::Pick> Desk::pick_of(const sg::ObjectRef& object) const {
    const auto& in = client_.infra();
    switch (object.kind) {
    case sg::ObjectRef::section:
        if (object.id < in.sections.size() && in.sections[object.id].station == station_) return diagram::Pick{diagram::PickKind::section, in.sections[object.id].name};
        break;
    case sg::ObjectRef::sw:
        if (object.id < in.switches.size() && in.switches[object.id].station == station_) return diagram::Pick{diagram::PickKind::switch_, in.switches[object.id].number};
        break;
    case sg::ObjectRef::signal:
        if (object.id < in.signals.size() && in.signals[object.id].station == station_) return diagram::Pick{diagram::PickKind::signal, in.signals[object.id].name};
        break;
    case sg::ObjectRef::route:
        if (object.id < in.routes.size() && in.routes[object.id].station == station_)
            return diagram::Pick{diagram::PickKind::signal, in.at(in.routes[object.id].start).name};
        break;
    case sg::ObjectRef::road:
        if (object.id < in.road_crossings.size() && in.road_crossings[object.id].station == station_)
            return diagram::Pick{diagram::PickKind::crossing, std::to_string(object.id)};
        break;
    default: break;
    }
    return std::nullopt;
}

bool Desk::can_show(const sg::ObjectRef& object) const {
    const auto& in = client_.infra();
    if (object.kind == sg::ObjectRef::route) return object.id < in.routes.size() && in.routes[object.id].station == station_;
    return pick_of(object).has_value();
}

void Desk::show_object(const sg::ObjectRef& object) {
    if (!selected_ || !can_show(object)) return;
    if (why_shown_ && why_shown_->first == *selected_ && why_shown_->second == object) why_shown_.reset();
    else why_shown_ = std::pair{*selected_, object};
}

std::optional<sg::ObjectRef> Desk::object_shown() const {
    if (!why_shown_ || !selected_ || !(why_shown_->first == *selected_)) return std::nullopt;
    return why_shown_->second;
}

// ------------------------------------------------------------ the answers

void Desk::send(sg::CommandBody body, std::string reason, const std::uint64_t token, const bool quiet) {
    Sent sent;
    sent.body = body;
    sent.text = sg::describe(body, client_.infra(), client_.state());
    sent.quiet = quiet;
    sent.id = client_.session.send(std::move(body), std::move(reason), token);
    if (sent.id == 0) {
        notice_ = Notice{tr("No link to the server:"), trf("%s is not sent", sent.text.c_str()), Tone::error, {}, 0.0};
        return;
    }
    sent_.push_back(std::move(sent));
}

// A command given while the time stands (the simulator's pause, a paused line) is answered only when it runs
// again: until then its place says so, or the pause looks like a button that does nothing.
const Desk::Sent* Desk::waits_for_clock() const {
    if (!client_.link || !client_.clock.paused) return nullptr;
    for (auto it = sent_.rbegin(); it != sent_.rend(); ++it)
        if (!it->quiet) return &*it;
    return nullptr;
}

void Desk::answer(const Sent& sent, const sg::Reply& reply) {
    const auto& in = client_.infra();
    const auto words = sg::describe(reply.reasons, in, &client_.state());
    switch (reply.outcome) {
    case sg::Outcome::needs_confirmation: {
        const bool again = confirm_.open && confirm_.body.index() == sent.body.index();
        confirm_.open = true;
        confirm_.appearing = !again;
        confirm_.body = sent.body;
        confirm_.what = sent.text;
        confirm_.token = reply.confirm_token;
        confirm_.asked = client_.clock.tick;
        confirm_.changed = false;
        confirm_.effects.clear();
        for (const auto& r : reply.reasons) {
            if (r.code == sg::ReasonCode::state_changed) confirm_.changed = true;
            else confirm_.effects.push_back(r);
        }
        if (!again) {
            confirm_.reason = 0;
            confirm_.other[0] = 0;
        }
        break;
    }
    case sg::Outcome::refused: {
        confirm_.open = false;
        Notice n{tr("Refused:"), sent.text + ": " + words, Tone::error, {}, 0.0};
        for (const auto& r : reply.reasons) {
            if (r.subject.kind != sg::ObjectRef::none) n.objects.push_back(r.subject);
            if (r.by.kind != sg::ObjectRef::none) n.objects.push_back(r.by);
        }
        if (const auto* asked = std::get_if<sg::SetRoute>(&sent.body); asked && !asked->compound) {
            n.from = asked->from;
            n.route = asked->route;
            if (n.route == sg::RouteId::none)
                if (const auto* r = find_route(in, asked->start, asked->end, asked->kind)) n.route = static_cast<sg::RouteId>(r - in.routes.data());
        }
        notice_ = std::move(n);
        show_blockers_ = false;
        if (std::holds_alternative<sg::Invitation>(sent.body) && std::get<sg::Invitation>(sent.body).held && hold_) hold_->pressed = false;
        break;
    }
    case sg::Outcome::waiting:
    case sg::Outcome::queued:
        if (sent.quiet) break;
        notice_ = Notice{tr("In the queue:"), sent.text + ": " + words, Tone::info, {}, time_ + 8.0};
        for (const auto& r : reply.reasons)
            if (r.subject.kind != sg::ObjectRef::none) notice_->objects.push_back(r.subject);
        show_blockers_ = false;
        break;
    case sg::Outcome::done:
        if (confirm_.open && confirm_.body.index() == sent.body.index()) confirm_.open = false;
        if (const auto* inv = std::get_if<sg::Invitation>(&sent.body); inv && !inv->held) {
            // The route stands locked: now the light burns while the right button is held.
            hold_ = Hold{inv->signal, inv->end, 0, false};
            directive_ = Directive::invitation;
        }
        if (!sent.quiet) notice_ = Notice{tr("Done:"), sent.text, Tone::ok, {}, time_ + 4.0};
        break;
    }
}

void Desk::update() {
    for (const auto& reply : client_.replies) {
        const auto it = std::find_if(sent_.begin(), sent_.end(), [&](const Sent& s) { return s.id == reply.command; });
        if (it == sent_.end()) continue;
        const Sent sent = std::move(*it);
        sent_.erase(it);
        answer(sent, reply);
    }
    for (const auto& p : client_.previews)
        if (p.id == pending_.preview) {
            pending_.reasons = p.reasons;
            pending_.previewed = true;
            // A compound route: the way found is the one shown, and the one asked for by the confirmation.
            pending_.chain = p.chain;
            if (pending_.command)
                if (auto* route = std::get_if<sg::SetRoute>(&*pending_.command); route && route->compound) route->chain = p.chain;
        } else {
            for (auto& [route, round] : rounds_) {
                const auto it = std::find_if(round.previews.begin(), round.previews.end(), [&](const auto& asked) { return asked.first == p.id; });
                if (it == round.previews.end()) continue;
                if (p.reasons.empty()) round.coming.push_back(it->second);
                round.previews.erase(it);
                if (round.previews.empty()) round.free = std::exchange(round.coming, {});
                break;
            }
        }
    std::erase_if(rounds_, [&](const auto& r) { return r.second.shown + 10.0 < time_; });
    if (hold_) {
        const auto* inst = instance_from(hold_->signal, false);
        if (inst && inst->lit) {
            if (hold_->lit_since == 0) hold_->lit_since = std::max<sg::Tick>(client_.clock.tick, 1);
        } else if (hold_) {
            hold_->lit_since = 0;
        }
        if (client_.mirror.valid && (!inst || !inst->invitation)) {
            hold_.reset(); // the train has passed, or the route is cancelled
            if (directive_ == Directive::invitation) directive_ = usual();
        } else if (hold_->pressed && client_.link && client_.clock.tick >= hold_->beat + hold_beat) {
            hold_->beat = client_.clock.tick;
            send(sg::Invitation{hold_->signal, hold_->end, true}, {}, 0, true);
        }
    }
    if (!client_.link) {
        // Nothing sent before the link was lost will be answered.
        sent_.clear();
        rounds_.clear();
        if (hold_) hold_->pressed = false;
    }
}

// ------------------------------------------------------------ the clicks

void Desk::set_directive(const Directive directive) {
    directive_ = directive;
    pending_ = {};
    if (directive != Directive::invitation) hold_.reset();
    notice_.reset();
    show_blockers_ = false;
}

void Desk::drop() {
    pending_ = {};
    notice_.reset();
    show_blockers_ = false;
    if (hold_) {
        hold_.reset();
        directive_ = usual();
    }
    if (directive_ == Directive::other) directive_ = usual();
}

void Desk::ready(sg::CommandBody body, const sg::RouteId route) {
    pending_.command = std::move(body);
    pending_.route = route;
    pending_.previewed = false;
    pending_.reasons.clear();
    if (const auto* r = std::get_if<sg::SetRoute>(&*pending_.command)) {
        pending_.preview = ++previews_;
        client_.session.preview(pending_.preview, *r);
    }
}

bool Desk::compound() const {
    return directive_ == Directive::train_route && client_.state().stations[ix(station_)].compound;
}

sg::RouteChain Desk::far_way(const sg::RouteEnd& end) {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    if (end.signal == sg::SignalId::none && end.section == sg::SectionId::none) return {};
    if (far_.to_start != pending_.start || !(far_.to == end) || far_.to_through != pending_.through) {
        far_.to_start = pending_.start;
        far_.to = end;
        far_.to_through = pending_.through;
        far_.ways = sg::find_chains(in, pending_.start, end.signal, end.section, 64, {}, pending_.through);
    }
    if (far_.ways.empty()) return {};
    // While the mouse only stands on the end: by what the console sees. The interlocking picks once it is clicked.
    const auto free = [&](const sg::RouteId id) {
        const auto& r = in.at(id);
        return std::all_of(r.sections.begin(), r.sections.end(), [&](const sg::SectionId s) {
                   const auto& section = st.sections[ix(s)];
                   return section.occupancy == sg::Occupancy::free && section.locked_by == sg::RouteInstanceId::none && !section.blocked && !section.closed;
               }) &&
               std::all_of(r.switches.begin(), r.switches.end(), [&](const sg::SwitchSetting& w) {
                   const auto& s = st.switches[ix(w.sw)];
                   return s.minus == w.minus || (s.locked_by == sg::RouteInstanceId::none && !s.blocked && !s.local);
               });
    };
    for (const auto& way : far_.ways)
        if (std::all_of(way.begin(), way.end(), free)) return way;
    return far_.ways.front();
}

sg::VariantId Desk::variant(const std::string_view name) const {
    const auto& list = client_.infra().variants;
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i].station == station_ && list[i].name == name) return static_cast<sg::VariantId>(i);
    return sg::VariantId::none;
}

const std::vector<sg::VariantId>& Desk::variants_open() {
    static const std::vector<sg::VariantId> none;
    if (pending_.start == sg::SignalId::none || (directive_ != Directive::train_route && directive_ != Directive::shunting_route)) return none;
    const auto& in = client_.infra();
    const auto kind = directive_ == Directive::shunting_route ? sg::RouteKind::shunting : sg::RouteKind::train;
    // A compound route's way to an end the interlocking finds itself, a free one first.
    const bool far = compound() && pending_.end == sg::RouteEnd{};
    if (open_.start == pending_.start && open_.kind == kind && open_.compound == far && open_.through == pending_.through && open_.end == pending_.end)
        return open_.list;
    open_ = {pending_.start, kind, far, pending_.through, pending_.end, {}};
    open_.list = sg::variants_ahead(in, pending_.start, kind, pending_.through, pending_.end.signal, pending_.end.section);
    if (far) // past the first signal too
        for (const auto button : sg::far_variants(in, pending_.start, pending_.through))
            if (std::find(open_.list.begin(), open_.list.end(), button) == open_.list.end()) open_.list.push_back(button);
    return open_.list;
}

std::string Desk::start_name() const {
    const auto& in = client_.infra();
    auto name = in.at(pending_.start).name;
    if (pending_.from != sg::SectionId::none) name = trf("%s from track %s", name.c_str(), in.at(pending_.from).track.c_str());
    return pending_.through.empty() ? name : trf("%s via %s", name.c_str(), sg::variant_names(in, pending_.through).c_str());
}

std::vector<const sg::GroupSignal::Way*> Desk::ways_to_start() const {
    std::vector<const sg::GroupSignal::Way*> ways;
    if (pending_.start == sg::SignalId::none || (directive_ != Directive::train_route && directive_ != Directive::shunting_route)) return ways;
    const auto kind = directive_ == Directive::shunting_route ? sg::RouteKind::shunting : sg::RouteKind::train;
    if (const auto* const group = client_.infra().group_of(pending_.start))
        for (const auto& way : group->ways)
            if (way.of(kind)) ways.push_back(&way);
    return ways;
}

void Desk::begin(const sg::SignalId signal) {
    pending_.start = signal;
    const auto ways = ways_to_start();
    if (ways.empty()) return;
    const auto stands = [&](const sg::GroupSignal::Way* way) { return client_.state().sections[ix(way->track)].occupancy == sg::Occupancy::occupied; };
    if (std::count_if(ways.begin(), ways.end(), stands) == 1) pending_.from = (*std::find_if(ways.begin(), ways.end(), stands))->track;
    else pending_.ask_track = true;
}

void Desk::leave_from(const sg::SectionId track) {
    pending_.from = track;
    pending_.ask_track = false;
    notice_.reset();
    if (!(pending_.end == sg::RouteEnd{})) lead(pending_.end); // the end is picked already
}

void Desk::track_buttons() {
    constexpr std::size_t most = 8; // the strip has room for so many; the others are picked on the diagram
    const auto ways = ways_to_start();
    if (ways.empty()) return;
    const auto& in = client_.infra();
    const auto add = [&](std::string text, const std::string& track, const bool chosen) {
        auto b = button(std::move(text), "desk.from:" + track);
        b.chosen = chosen;
        console.hint_items.push_back(std::move(b));
    };
    std::size_t shown = 0;
    for (const auto* way : ways) {
        const bool chosen = pending_.from == way->track;
        if (ways.size() > most && !chosen && (shown >= most || client_.state().sections[ix(way->track)].occupancy != sg::Occupancy::occupied)) continue;
        add(trf("Track %s (a button)", in.at(way->track).track.c_str()), in.at(way->track).key, chosen);
        ++shown;
    }
    add(tr("With no track (a button)"), "", !pending_.ask_track && pending_.from == sg::SectionId::none);
}

void Desk::press(const sg::VariantId button) {
    const auto before = pending_.through;
    if (const auto at = std::find(pending_.through.begin(), pending_.through.end(), button); at != pending_.through.end()) pending_.through.erase(at);
    else pending_.through.push_back(button);
    // The end is picked already: the same end, the other way.
    if ((pending_.command || !(pending_.end == sg::RouteEnd{})) && !lead(pending_.end)) {
        pending_.through = before;
        lead(pending_.end);
    }
}

bool Desk::lead(const sg::RouteEnd& end) {
    const auto& in = client_.infra();
    const auto kind = directive_ == Directive::shunting_route ? sg::RouteKind::shunting : sg::RouteKind::train;
    sg::SetRoute ask{pending_.start, end, kind, true, false};
    ask.from = pending_.from;
    if (const auto* r = find_route(in, pending_.start, end, kind, pending_.through)) {
        const auto id = static_cast<sg::RouteId>(r - in.routes.data());
        if (r != find_route(in, pending_.start, end, kind)) ask.route = id; // not the main way: named by its number
        pending_.end = end;
        pending_.chain.clear();
        if (pending_.ask_track) pending_.route = id; // shown; the command is made once the track is picked
        else ready(std::move(ask), id);
        return true;
    }
    // Past the first signal: the routes to it and on, set together. The interlocking finds the way; over the
    // buttons pressed it is the console's.
    if (!compound()) return false;
    auto way = far_way(end);
    if (way.empty()) return false;
    pending_.end = end;
    if (pending_.ask_track) {
        pending_.route = sg::RouteId::none;
        pending_.chain = std::move(way);
        return true;
    }
    ask.compound = true;
    if (!pending_.through.empty()) ask.chain = std::move(way);
    pending_.chain.clear();
    ready(std::move(ask));
    return true;
}

std::string Desk::way_round(const sg::RouteId route, const sg::SectionId from) {
    const auto& in = client_.infra();
    if (route == sg::RouteId::none || !commands() || !client_.link) return {};
    const auto ways = sg::other_ways(in, route);
    if (ways.empty()) return {};
    auto& round = rounds_[{route, from}];
    round.shown = time_;
    if (round.asked < 0.0 || time_ > round.asked + (round.previews.empty() ? 2.0 : 10.0)) {
        round.asked = time_;
        round.previews.clear();
        round.coming.clear();
        for (const auto id : ways) {
            const auto& r = in.at(id);
            sg::SetRoute ask{r.start, sg::end_of(r), r.kind, true, false};
            ask.route = id;
            ask.from = from;
            round.previews.push_back({++previews_, id});
            client_.session.preview(previews_, ask);
        }
    }
    for (const auto id : ways) {
        if (std::find(round.free.begin(), round.free.end(), id) == round.free.end()) continue;
        const auto& r = in.at(id);
        return r.via.empty() ? std::string(tr("the main way is free")) : trf("there is a way through %s", sg::variant_names(in, r.via).c_str());
    }
    return {};
}

void Desk::no_invitation_light(const sg::SignalId signal) {
    notice_ = Notice{tr("No invitation light:"), trf("signal %s has no lunar-white lens", client_.infra().at(signal).name.c_str()), Tone::warn, {},
                     time_ + 8.0};
}

void Desk::click(const diagram::Pick& pick) {
    if (pick.kind != diagram::PickKind::variant) selected_ = pick;
    if (notice_ && notice_->until == 0.0) notice_.reset();
    show_blockers_ = false;
    if (!commands() || !client_.link) return;
    const auto& in = client_.infra();
    const auto& st = client_.state();
    if (pick.kind == diagram::PickKind::variant) {
        // Under the mouse only when it can be pressed; a script may name any.
        const auto button = variant(pick.key);
        const bool route = directive_ == Directive::train_route || directive_ == Directive::shunting_route;
        if (button == sg::VariantId::none || !route || pending_.start == sg::SignalId::none) return;
        const auto& open = variants_open();
        const auto& pressed = pending_.through;
        if (std::find(open.begin(), open.end(), button) == open.end() && std::find(pressed.begin(), pressed.end(), button) == pressed.end()) {
            notice_ = Notice{tr("No such route:"), trf("from %s there is no other way through %s", start_name().c_str(), pick.key.c_str()), Tone::warn, {}, time_ + 5.0};
            return;
        }
        notice_.reset();
        press(button);
        return;
    }
    const auto section = pick.kind == diagram::PickKind::section ? in.section(key(pick.key)) : sg::SectionId::none;
    const auto signal = pick.kind == diagram::PickKind::signal ? in.signal(key(pick.key)) : sg::SignalId::none;
    const auto sw = pick.kind == diagram::PickKind::switch_ ? in.sw(key(pick.key)) : sg::SwitchId::none;
    // The hump's own switch is thrown as by its handle, unless a route's end is being picked.
    if (hump_ && sw != sg::SwitchId::none && in.hump_switch(sw) && pending_.empty() && directive_ != Directive::cancel) {
        send(sg::ThrowSwitch{sw, !st.switches[ix(sw)].minus, false});
        return;
    }
    const auto no_route_from = [&](const sg::SignalId s) {
        notice_ = Notice{tr("Nothing to do:"), trf("no route is set from signal %s", in.at(s).name.c_str()), Tone::warn, {}, time_ + 5.0};
    };
    switch (directive_) {
    case Directive::train_route:
    case Directive::shunting_route:
    case Directive::invitation: {
        const auto kind = directive_ == Directive::shunting_route ? sg::RouteKind::shunting : sg::RouteKind::train;
        if (signal == sg::SignalId::none && section == sg::SectionId::none) return;
        // At a group signal: one of its tracks is where the train leaves from, before the end is picked and after.
        if (section != sg::SectionId::none)
            for (const auto* way : ways_to_start())
                if (way->track == section && !find_route(in, pending_.start, {sg::SignalId::none, section}, kind, pending_.through)) return leave_from(section);
        const bool starting = pending_.start == sg::SignalId::none || pending_.command.has_value();
        if (!starting) {
            sg::RouteEnd end;
            end.signal = signal;
            end.section = section;
            if (directive_ == Directive::invitation) {
                // Its command names no way: the main one.
                if (const auto* r = find_route(in, pending_.start, end, kind)) {
                    ready(sg::Invitation{pending_.start, end, false}, static_cast<sg::RouteId>(r - in.routes.data()));
                    return;
                }
            } else if (lead(end)) {
                return;
            }
            // Its author has switched it off (Infrastructure::author).
            if (const auto off = in.switched_off_between(pending_.start, end.signal, end.section, kind); off != sg::RouteId::none) {
                notice_ = Notice{tr("No such route:"), describe(sg::Reason{sg::ReasonCode::route_off, sg::ref(off)}, in, &client_.state()), Tone::warn, {}, time_ + 5.0};
                return;
            }
            // That end has a way, but not over the button pressed.
            if (!pending_.through.empty() && (find_route(in, pending_.start, end, kind) || (compound() && !sg::find_chains(in, pending_.start, end.signal, end.section, 1).empty()))) {
                notice_ = Notice{tr("No such route:"), trf("no route from %s to %s", start_name().c_str(), pick.key.c_str()), Tone::warn, {}, time_ + 5.0};
                return;
            }
            // The section before an entry signal: a move toward the stretch is asked for by the shunting
            // signal it ends behind, and the notice names that signal.
            if (section != sg::SectionId::none && kind == sg::RouteKind::shunting)
                for (const auto& r : in.routes)
                    if (r.start == pending_.start && r.kind == kind && r.behind_signal && r.destination == section && r.end_signal != sg::SignalId::none) {
                        notice_ = Notice{tr("No such route:"),
                                         trf("toward the stretch a shunting route ends behind a shunting signal: click %s as its end",
                                             in.at(r.end_signal).name.c_str()),
                                         Tone::warn, {}, time_ + 8.0};
                        return;
                    }
            // Past a signal on the way, a route at a time asked for: the signal the first one leads up to.
            if (kind == sg::RouteKind::train && directive_ != Directive::invitation && !compound() && pending_.through.empty() && (signal == sg::SignalId::none || !any_route_from(in, signal, kind)))
                if (const auto chains = sg::find_chains(in, pending_.start, end.signal, end.section, 1); !chains.empty() && chains.front().size() > 1) {
                    const auto& by = in.at(in.at(chains.front()[1]).start).name;
                    notice_ = Notice{tr("No such route:"), trf("%s is past signal %s: a route up to %s, then one from it", pick.key.c_str(), by.c_str(), by.c_str()),
                                     Tone::warn, {}, time_ + 8.0};
                    return;
                }
            if (signal == sg::SignalId::none || !any_route_from(in, signal, kind)) {
                notice_ = Notice{tr("No such route:"),
                                 trf("no route from %s to %s", start_name().c_str(), pick.key.c_str()), Tone::warn, {}, time_ + 5.0};
                return;
            }
            // Another signal a route can start from: the start is picked anew.
        }
        if (signal == sg::SignalId::none) return;
        pending_ = {};
        if (directive_ == Directive::invitation) {
            if (const auto* inst = instance_from(signal, false); inst && inst->invitation) {
                // Its route stands already: only the hold.
                const auto& r = in.at(inst->route);
                sg::RouteEnd end;
                if (r.to_signal()) end.signal = r.next_signal;
                else end.section = r.destination != sg::SectionId::none ? r.destination : r.beyond;
                hold_ = Hold{signal, end, 0, false};
                return;
            }
            hold_.reset();
        }
        if (!any_route_from(in, signal, kind)) {
            notice_ = Notice{tr("No such route:"),
                             kind == sg::RouteKind::train ? trf("no train routes start from signal %s", pick.key.c_str())
                                                          : trf("no shunting routes start from signal %s", pick.key.c_str()),
                             Tone::warn, {}, time_ + 5.0};
            return;
        }
        if (directive_ == Directive::invitation && !sg::invitation_light(in.at(signal))) {
            no_invitation_light(signal);
            return;
        }
        begin(signal);
        notice_.reset(); // what the strip said of the last click is over
        return;
    }
    case Directive::beyond_entry: {
        if (signal == sg::SignalId::none && section == sg::SectionId::none) return;
        if (pending_.start != sg::SignalId::none && !pending_.command) {
            // The end: the entry signal, or the track before it.
            for (const auto entry : beyond_entries(in, pending_.start)) {
                const auto* r = in.beyond_route(pending_.start, entry);
                if (!r || (entry != signal && (section == sg::SectionId::none || r->destination != section))) continue;
                ready(sg::ShuntBeyond{pending_.start, entry}, static_cast<sg::RouteId>(r - in.routes.data()));
                return;
            }
            if (signal == sg::SignalId::none || beyond_entries(in, signal).empty()) {
                std::string names;
                for (const auto entry : beyond_entries(in, pending_.start)) names += (names.empty() ? "" : ", ") + in.at(entry).name;
                notice_ = Notice{tr("No such way out:"),
                                 trf("from %s a move goes out past: %s; click that entry signal", in.at(pending_.start).name.c_str(), names.c_str()),
                                 Tone::warn, {}, time_ + 8.0};
                return;
            }
        }
        if (signal == sg::SignalId::none) return;
        pending_ = {};
        if (beyond_entries(in, signal).empty()) {
            notice_ = Notice{tr("No such way out:"), trf("from signal %s no shunting move leads to an entry signal", pick.key.c_str()),
                             Tone::warn, {}, time_ + 8.0};
            return;
        }
        pending_.start = signal;
        notice_.reset();
        return;
    }
    case Directive::cancel:
        if (signal == sg::SignalId::none) return;
        if (const auto* inst = instance_from(signal, true)) ready(sg::CancelRoute{inst->id});
        else if (const auto* out = beyond_past(signal)) ready(sg::CancelRoute{out->id}); // the entry signal of a standing permission
        else no_route_from(signal);
        return;
    case Directive::auto_working:
        if (signal == sg::SignalId::none) return;
        if (const auto* inst = instance_from(signal, true)) ready(sg::SetAutoWorking{inst->id, !inst->auto_working});
        else no_route_from(signal);
        return;
    case Directive::switches:
        if (sw == sg::SwitchId::none) return;
        ready(sg::ThrowSwitch{sw, !st.switches[ix(sw)].minus, false});
        return;
    case Directive::release: {
        if (section == sg::SectionId::none) return;
        const auto at = std::find(pending_.sections.begin(), pending_.sections.end(), section);
        if (at != pending_.sections.end()) pending_.sections.erase(at);
        else pending_.sections.push_back(section);
        if (pending_.sections.empty()) pending_.command.reset();
        else pending_.command = sg::ArtificialRelease{pending_.sections};
        return;
    }
    case Directive::close_track:
        if (section == sg::SectionId::none) return;
        ready(sg::CloseTrack{section, !st.sections[ix(section)].closed});
        return;
    case Directive::direction: {
        if (section == sg::SectionId::none) return;
        const auto& s = in.at(section);
        if (s.stretch == sg::StretchId::none) {
            notice_ = Notice{tr("Nothing to do:"), trf("%s is not a track of a stretch", pick.key.c_str()), Tone::warn, {}, time_ + 5.0};
            return;
        }
        const auto& t = st.stretches[ix(s.stretch)][s.stretch_track];
        const auto& stretch = in.at(s.stretch);
        if (stretch.tracks[s.stretch_track].semi_automatic) {
            // What the station has to answer first, else the neighbour's consent.
            const auto view = line_block_view(t, stretch.a == station_ ? +1 : -1);
            ready(sg::SendBlockSignal{s.stretch, s.stretch_track, station_, view.ours || view.receiving ? view.second.signal : view.first.signal});
            return;
        }
        const auto sender = t.dir > 0 ? stretch.a : stretch.b;
        if (t.asked != 0 && sender == station_) ready(sg::GiveConsent{s.stretch, s.stretch_track, true});
        else ready(sg::ChangeDirection{s.stretch, s.stretch_track});
        return;
    }
    case Directive::other: return;
    }
}

void Desk::confirm() {
    if (!pending_.command) return;
    // A compound route is confirmed as it is seen: not before the interlocking has answered which way it is.
    if (const auto* route = std::get_if<sg::SetRoute>(&*pending_.command); route && route->compound && !pending_.previewed) return;
    auto body = *pending_.command;
    const bool invitation = std::holds_alternative<sg::Invitation>(body);
    pending_ = {};
    notice_.reset();
    show_blockers_ = false;
    send(std::move(body));
    // The bar goes back to its default, a train route (an invitation waits for its window and the hold).
    if (!invitation) directive_ = usual();
}

void Desk::act(const std::string& action) {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto after = [&](const std::string_view prefix) -> std::optional<std::string> {
        if (!action.starts_with(prefix)) return std::nullopt;
        return action.substr(prefix.size());
    };
    // "<stretch>:<track>" and, with c, ":<0|1>" after them.
    const auto pair_of = [](const std::string& text, std::size_t& a, std::size_t& b, int* c = nullptr) {
        char* end = nullptr;
        a = std::strtoull(text.c_str(), &end, 10);
        if (!end || *end != ':') return false;
        b = std::strtoull(end + 1, &end, 10);
        if (!c) return end && *end == 0;
        if (!end || *end != ':') return false;
        *c = static_cast<int>(std::strtol(end + 1, &end, 10));
        return end && *end == 0;
    };
    if (const auto key_of_signal = after("desk.report:")) {
        report_asked = *key_of_signal;
        return;
    }
    if (action == why_toggle) {
        why_open_ = !why_open_;
        return;
    }
    if (const auto object = why_object(action)) return show_object(*object);
    if (action == "desk.accept:1") return send(sg::AcceptControl{station_, true});
    if (action == "desk.accept:0") return send(sg::AcceptControl{station_, false});
    if (action == "desk.request:1") return send(sg::RequestControl{station_, true});
    if (action == "desk.request:0") return send(sg::RequestControl{station_, false});
    if (action == "desk.take") return send(sg::Handover{station_, 0, sg::Role::dnc});
    if (action == "desk.give") return send(sg::Handover{station_, st.stations[ix(station_)].request_user, sg::Role::dsp});
    if (action == "desk.blockers") {
        show_blockers_ = !show_blockers_;
        return;
    }
    if (action == "desk.drop") return drop();
    if (action == "desk.beyond.consent:1" || action == "desk.beyond.consent:0") {
        for (const auto& inst : st.routes)
            if (consent_asked(inst)) return send(sg::ConsentBeyond{inst.id, action.back() == '1'});
        return;
    }
    if (action == "desk.confirm") { // a window's button pressed the second time, or the strip's «Подтвердить»
        if (pending_.command) confirm();
        return;
    }
    if (const auto row = after("queue.cancel:")) {
        const auto i = static_cast<std::size_t>(std::atoi(row->c_str()));
        if (i < queue_ids_.size()) {
            set_directive(Directive::cancel);
            ready(sg::CancelRoute{queue_ids_[i]});
            pending_.action = action;
        }
        return;
    }
    if (const auto row = after("queue.auto:")) {
        const auto i = static_cast<std::size_t>(std::atoi(row->c_str()));
        if (i < queue_ids_.size())
            if (const auto* inst = st.instance(queue_ids_[i])) {
                set_directive(Directive::auto_working);
                ready(sg::SetAutoWorking{inst->id, !inst->auto_working});
                pending_.action = action;
            }
        return;
    }
    if (!commands() || !client_.link) return;
    if (const auto track = after("desk.from:")) { // the strip's: the track a train leaves by a group signal
        const auto section = in.section(*track);
        const auto ways = ways_to_start();
        if (!ways.empty() && (track->empty() || std::any_of(ways.begin(), ways.end(), [&](const auto* way) { return way->track == section; }))) leave_from(section);
        return;
    }
    if (const auto k = after("desk.route:")) {
        set_directive(Directive::train_route);
        begin(in.signal(*k));
    } else if (const auto k2 = after("desk.shunt:")) {
        set_directive(Directive::shunting_route);
        begin(in.signal(*k2));
    } else if (const auto k3 = after("desk.invite:")) {
        set_directive(Directive::invitation);
        const auto signal = in.signal(*k3);
        if (const auto* inst = instance_from(signal, false); inst && inst->invitation) {
            const auto& r = in.at(inst->route);
            sg::RouteEnd end;
            if (r.to_signal()) end.signal = r.next_signal;
            else end.section = r.destination != sg::SectionId::none ? r.destination : r.beyond;
            hold_ = Hold{signal, end, 0, false};
        } else if (signal != sg::SignalId::none && !sg::invitation_light(in.at(signal))) {
            // The menu's line is greyed there; a script's way here ends the same.
            set_directive(usual());
            no_invitation_light(signal);
        } else {
            pending_.start = signal;
        }
    } else if (const auto b1 = after("desk.beyond:")) {
        set_directive(Directive::beyond_entry);
        pending_.start = in.signal(*b1);
        // One entry signal to go out past: nothing more to click.
        if (const auto entries = beyond_entries(in, pending_.start); entries.size() == 1)
            if (const auto* r = in.beyond_route(pending_.start, entries.front()))
                ready(sg::ShuntBeyond{pending_.start, entries.front()}, static_cast<sg::RouteId>(r - in.routes.data()));
    } else if (const auto b2 = after("desk.beyond.cancel:")) {
        set_directive(Directive::cancel);
        if (const auto* out = beyond_past(in.signal(*b2))) ready(sg::CancelRoute{out->id});
    } else if (const auto k4 = after("desk.cancel:")) {
        set_directive(Directive::cancel);
        if (const auto* inst = instance_from(in.signal(*k4), true)) ready(sg::CancelRoute{inst->id});
    } else if (const auto k5 = after("desk.auto:")) {
        set_directive(Directive::auto_working);
        if (const auto* inst = instance_from(in.signal(*k5), true)) ready(sg::SetAutoWorking{inst->id, !inst->auto_working});
    } else if (const auto k6 = after("desk.reopen:")) {
        set_directive(Directive::other);
        ready(sg::Reopen{in.signal(*k6)});
    } else if (const auto k7 = after("desk.throw:")) {
        set_directive(Directive::switches);
        if (const auto sw = in.sw(*k7); sw != sg::SwitchId::none) ready(sg::ThrowSwitch{sw, !st.switches[ix(sw)].minus, false});
    } else if (const auto k8 = after("desk.aux:")) {
        set_directive(Directive::switches);
        if (const auto sw = in.sw(*k8); sw != sg::SwitchId::none) ready(sg::ThrowSwitch{sw, !st.switches[ix(sw)].minus, true});
    } else if (const auto k9 = after("desk.release:")) {
        set_directive(Directive::release);
        if (const auto section = in.section(*k9); section != sg::SectionId::none) {
            pending_.sections = {section};
            pending_.command = sg::ArtificialRelease{pending_.sections};
        }
    } else if (const auto k10 = after("desk.close:")) {
        set_directive(Directive::close_track);
        if (const auto section = in.section(*k10); section != sg::SectionId::none) ready(sg::CloseTrack{section, !st.sections[ix(section)].closed});
    } else if (const auto k11 = after("desk.block:signal:")) {
        set_directive(Directive::other);
        if (const auto id = in.signal(*k11); id != sg::SignalId::none) ready(sg::Block{sg::ref(id), !st.signals[ix(id)].blocked});
    } else if (const auto k12 = after("desk.block:switch:")) {
        set_directive(Directive::other);
        if (const auto id = in.sw(*k12); id != sg::SwitchId::none) ready(sg::Block{sg::ref(id), !st.switches[ix(id)].blocked});
    } else if (const auto k13 = after("desk.block:section:")) {
        set_directive(Directive::other);
        if (const auto id = in.section(*k13); id != sg::SectionId::none) ready(sg::Block{sg::ref(id), !st.sections[ix(id)].blocked});
    } else if (const auto k14 = after("desk.dir:")) {
        std::size_t s = 0, t = 0;
        if (pair_of(*k14, s, t) && s < in.stretches.size() && t < in.stretches[s].tracks.size()) {
            set_directive(Directive::direction);
            ready(sg::ChangeDirection{static_cast<sg::StretchId>(s), static_cast<std::uint8_t>(t)});
        }
    } else if (const auto k15 = after("desk.consent:")) {
        std::size_t s = 0, t = 0;
        int on = 1;
        if (pair_of(*k15, s, t, &on) && s < in.stretches.size() && t < in.stretches[s].tracks.size()) {
            set_directive(Directive::direction);
            ready(sg::GiveConsent{static_cast<sg::StretchId>(s), static_cast<std::uint8_t>(t), on != 0});
        }
    } else if (const auto k17 = after("desk.lineblock:")) {
        if (const auto b = block_action(*k17); b && b->stretch < in.stretches.size() && b->track < in.stretches[b->stretch].tracks.size()) {
            const sg::SendBlockSignal body{static_cast<sg::StretchId>(b->stretch), static_cast<std::uint8_t>(b->track), station_, b->signal};
            if (b->signal == sg::BlockSignal::artificial_arrival) return send(body); // its own window asks for the reason
            set_directive(Directive::direction);
            ready(body);
        }
    } else if (const auto k16 = after("desk.crossing:")) {
        std::size_t road = 0, on = 0;
        if (pair_of(*k16, road, on) && road < in.road_crossings.size()) {
            const sg::CloseCrossing body{static_cast<sg::RoadId>(road), on != 0};
            if (body.closed) return send(body); // ЗП is the safe one: given at once; only ОП is confirmed (a tester, 2026-12-28)
            set_directive(Directive::other);
            ready(body);
        }
    }
    // The button that chose it: in its window it now reads «Подтвердить: …», or asks for the route's end.
    // (Each branch above starts anew, so an empty action here is this call's own.)
    if (!pending_.empty() && pending_.action.empty()) pending_.action = action;
}

// ------------------------------------------------------------ what an object offers

// The routes set over a level crossing, by their names.
std::string Desk::routes_over(const sg::RoadId road) const {
    const auto& in = client_.infra();
    std::string names;
    for (const auto& inst : client_.state().routes) {
        if (inst.phase == sg::Phase::waiting) continue;
        const auto over = in.roads_of(inst.route);
        const auto* const lead = sg::lead_of(in, inst);
        const auto of_road = [&](const sg::RoadPass& p) { return p.road == road; };
        if (std::none_of(over.begin(), over.end(), of_road) && (!lead || std::none_of(lead->roads.begin(), lead->roads.end(), of_road))) continue;
        names += (names.empty() ? "" : ", ") + sg::title_of(in, inst.route, inst.from);
    }
    return names;
}

std::vector<Desk::Act> Desk::acts(const diagram::Pick& pick) const {
    std::vector<Act> list;
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto add = [&](std::string text, std::string action, const bool disabled = false, std::string reason = {}, const bool responsible = false) {
        Act a;
        a.text = std::move(text);
        a.action = std::move(action);
        a.disabled = disabled;
        a.reason = std::move(reason);
        a.responsible = responsible;
        list.push_back(std::move(a));
    };
    const auto line = [&] {
        Act a;
        a.separator = true;
        list.push_back(std::move(a));
    };
    const std::string k = key(pick.key);
    switch (pick.kind) {
    case diagram::PickKind::signal: {
        const auto id = in.signal(k);
        if (id == sg::SignalId::none) break;
        const auto& s = st.signals[ix(id)];
        const auto* inst = instance_from(id, true);
        const bool train = any_route_from(in, id, sg::RouteKind::train);
        const bool shunting = any_route_from(in, id, sg::RouteKind::shunting);
        const char* name = pick.key.c_str();
        add(trf("Train route from %s…", name), "desk.route:" + k, !train, train ? "" : tr("no train routes start here"));
        add(trf("Shunting route from %s…", name), "desk.shunt:" + k, !shunting, shunting ? "" : tr("no shunting routes start here"));
        add(trf("Cancel the route from %s", name), "desk.cancel:" + k, !inst, inst ? "" : tr("no route is set"));
        line();
        if (inst && inst->invitation) {
            add(tr("Invitation: hold RMB on the diagram"), "desk.invite:" + k, false, {}, true);
        } else {
            // A mast with no lunar-white lens has nothing to show it by (rules 16): the interlocking refuses it too.
            const bool light = sg::invitation_light(in.at(id));
            add(tr("Invitation… (responsible)"), "desk.invite:" + k, !train || !light,
                !train ? tr("no train routes start here") : light ? "" : tr("no invitation light"), true);
        }
        if (!beyond_entries(in, id).empty()) add(tr("Out past the entry signal…"), "desk.beyond:" + k);
        if (const auto* out = beyond_past(id)) {
            if (out->consent_wanted) add(trf("Take back the request to go out past %s", name), "desk.beyond.cancel:" + k);
            else if (sg::beyond_kind(in, st, id) == sg::BeyondKind::staff) add(trf("Put the key-staff back: shunting beyond %s is over", name), "desk.beyond.cancel:" + k);
            else add(trf("Shunting beyond %s is over: cancel the permission", name), "desk.beyond.cancel:" + k);
        }
        const bool reopen = inst && inst->needs_reopen;
        add(tr("Reopen the signal"), "desk.reopen:" + k, !reopen, reopen ? "" : tr("the signal needs no reopening"));
        add(s.blocked ? tr("Unblock the signal") : tr("Block the signal"), "desk.block:signal:" + k);
        line();
        add(inst && inst->auto_working ? tr("Auto working: switch off") : tr("Auto working: switch on"), "desk.auto:" + k, !inst,
            inst ? "" : tr("no route is set"));
        break;
    }
    case diagram::PickKind::switch_: {
        const auto id = in.sw(k);
        if (id == sg::SwitchId::none) break;
        const auto& w = st.switches[ix(id)];
        const auto& section = st.sections[ix(in.at(id).section)];
        std::string why;
        const auto* flank_of = sg::flank_holder(in, st, id);
        if (w.locked_by != sg::RouteInstanceId::none) why = tr("locked in a route");
        else if (flank_of) why = trf("a flank one of route %s", sg::title_of(in, flank_of->route, flank_of->from).c_str());
        else if (w.blocked) why = tr("blocked");
        else if (w.run_through) why = tr("run through: it needs a repair");
        else if (section.occupancy != sg::Occupancy::free) why = tr("its section is occupied: only the auxiliary throw");
        const char* name = pick.key.c_str();
        const bool trap = in.at(id).trap;
        add(w.minus ? (trap ? trf("Throw switch %s to plus (into the dead end)", name) : trf("Throw switch %s to plus", name))
                    : (trap ? trf("Throw switch %s to minus (to the track)", name) : trf("Throw switch %s to minus", name)),
            "desk.throw:" + k, !why.empty(), why);
        const bool aux = w.locked_by == sg::RouteInstanceId::none && !flank_of && !w.blocked && !w.run_through;
        add(tr("Auxiliary throw (responsible)"), "desk.aux:" + k, !aux, aux ? "" : why, true);
        line();
        add(w.blocked ? tr("Unblock the switch") : tr("Block the switch"), "desk.block:switch:" + k);
        break;
    }
    case diagram::PickKind::section: {
        const auto id = in.section(k);
        if (id == sg::SectionId::none) break;
        const auto& s = st.sections[ix(id)];
        const auto& info = in.at(id);
        if (info.stretch != sg::StretchId::none) {
            const auto& t = st.stretches[ix(info.stretch)][info.stretch_track];
            const auto& stretch = in.at(info.stretch);
            const auto sender = t.dir > 0 ? stretch.a : stretch.b;
            const std::string ids = std::to_string(ix(info.stretch)) + ":" + std::to_string(info.stretch_track);
            if (stretch.tracks[info.stretch_track].semi_automatic) {
                const auto view = line_block_view(t, stretch.a == station_ ? +1 : -1);
                const auto item = [&](const LineBlockView::Button& b) {
                    add(b.text, "desk.lineblock:" + ids + ":" + block_signal_word(b.signal), !b.can, b.can ? "" : view.word);
                };
                item(view.first);
                item(view.second);
                if (view.ours && !view.closed) add(tr("Refuse the consent"), "desk.lineblock:" + ids + ":withdraw");
                if (view.artificial) add(tr("Artificial arrival (responsible)"), "desk.lineblock:" + ids + ":artificial_arrival", false, {}, true);
                break;
            }
            const bool asked_of_us = t.asked != 0 && t.changing_until == 0 && sender == station_;
            add(tr("Change the stretch's direction"), "desk.dir:" + ids, sender == station_ || t.asked != 0 || t.changing_until != 0,
                sender == station_ ? tr("this station sends on it already") : t.asked != 0 ? tr("a change waits for consent") : "");
            add(tr("Give consent to the change"), "desk.consent:" + ids + ":1", !asked_of_us, asked_of_us ? "" : tr("no consent is asked"));
            add(tr("Refuse the consent"), "desk.consent:" + ids + ":0", !asked_of_us, asked_of_us ? "" : tr("no consent is asked"));
            break;
        }
        const bool locked = s.locked_by != sg::RouteInstanceId::none;
        add(tr("Artificial release (responsible)"), "desk.release:" + k, !locked || s.release_at != 0,
            !locked ? tr("the section is not locked") : s.release_at != 0 ? tr("it is being released already") : "", true);
        if (!info.track.empty()) {
            if (s.closed) add(tr("Open the track (responsible)"), "desk.close:" + k, false, {}, true);
            else add(tr("Close the track for traffic"), "desk.close:" + k);
        }
        add(s.blocked ? tr("Unblock the section") : tr("Block the section"), "desk.block:section:" + k);
        break;
    }
    case diagram::PickKind::crossing: {
        const auto id = road_of(in, pick);
        if (id == sg::RoadId::none || in.at(id).station == sg::StationId::none || ix(id) >= st.road_crossings.size()) break; // it closes by itself
        const auto& s = st.road_crossings[ix(id)];
        const auto action = "desk.crossing:" + std::to_string(ix(id));
        const std::string other = in.at(id).station == station_ ? std::string() : trf("station %s closes it", in.at(in.at(id).station).name.c_str());
        add(tr("Close the level crossing (ЗП)"), action + ":1", s.held || !other.empty(), !other.empty() ? other : s.held ? tr("the directive ЗП stands already") : "");
        const bool open = s.state == sg::RoadState::open;
        const auto routes = open || s.held ? std::string() : routes_over(id);
        add(tr("Open the level crossing (ОП)"), action + ":0", !s.held || !other.empty(),
            !other.empty() ? other : s.held ? "" : open ? tr("it is open") : routes.empty() ? tr("closed for a train: it opens behind it") : trf("cancel route %s", routes.c_str()));
        break;
    }
    case diagram::PickKind::train:
    case diagram::PickKind::variant: break;
    }
    return list;
}

// ------------------------------------------------------------ the console from the state

void Desk::build_state() {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto& station = in.at(station_);
    const auto now = client_.clock.tick;
    auto& live = console.state;
    live = diagram::LiveState{};
    console.overlays.clear();
    if (!client_.mirror.valid) {
        live.nodata_all = true;
        return;
    }
    live.nodata_all = !client_.link;
    live.crossings = client_.crossings;
    for (std::size_t i = 0; i < in.road_crossings.size() && i < st.road_crossings.size(); ++i) {
        if (in.road_crossings[i].places.empty()) continue; // off the graph: as the server tells of it
        const auto state = st.road_crossings[i].state;
        if (state == sg::RoadState::open) live.crossings.erase(static_cast<int>(i));
        else live.crossings[static_cast<int>(i)] = state == sg::RoadState::closed ? diagram::CrossingState::closed : diagram::CrossingState::closing;
    }
    for (const auto id : station.switches) {
        const auto& s = st.switches[ix(id)];
        diagram::SwitchState d;
        d.position = s.run_through ? diagram::SwitchPosition::trailed
                     : s.position == sg::Position::lost ? diagram::SwitchPosition::no_control
                     : s.position == sg::Position::moving ? diagram::SwitchPosition::moving
                     : s.minus ? diagram::SwitchPosition::minus : diagram::SwitchPosition::plus;
        d.in_route = s.locked_by != sg::RouteInstanceId::none;
        d.blocked = s.blocked;
        d.local = s.local;
        live.switches[in.at(id).number] = d;
    }
    for (const auto id : station.signals) {
        const auto& s = st.signals[ix(id)];
        live.signals[in.at(id).name] = diagram::SignalState{aspect_of(s.shown), s.blocked};
    }
    for (const auto id : station.sections) {
        const auto& s = st.sections[ix(id)];
        const auto& info = in.at(id);
        if (s.occupancy == sg::Occupancy::occupied) live.occupied.insert(info.name);
        else if (s.occupancy == sg::Occupancy::unknown) live.nodata.insert(info.name);
        if (s.release_at > now) {
            const float total = static_cast<float>(client_.hello().settings.release_train);
            live.release[info.name] = diagram::Release{countdown(s.release_at, now), std::clamp(static_cast<float>(s.release_at - now) / total, 0.0f, 1.0f)};
        }
    }
    // The stretches' tracks by the station: every arrow the way its track runs now, red under a train
    // (testers 2026-12-25: turned round, the farther arrow of a short stretch stayed as it was).
    for (const auto& stub : stubs_) {
        if (stub.section != sg::SectionId::none) {
            const auto occupancy = st.sections[ix(stub.section)].occupancy;
            if (occupancy == sg::Occupancy::occupied) live.occupied.insert(stub.name);
            else if (occupancy == sg::Occupancy::unknown) live.nodata.insert(stub.name);
        }
        if (stub.stretch == sg::StretchId::none) continue;
        const auto& track = st.stretches[ix(stub.stretch)][stub.track];
        const int dir = track.dir * stub.odd; // as it runs on the diagram
        if (stub.farther) {
            const auto& stretch = in.at(stub.stretch);
            const auto& blocks = stretch.tracks[stub.track].sections;
            if (stretch.tracks[stub.track].semi_automatic) {
                const auto view = line_block_view(track, stretch.a == station_ ? +1 : -1);
                live.stretch_controls[stub.name] = {dir, view.receiving, view.closed, view.ours || view.waits, view.idle};
            } else live.stretch_controls[stub.name] = {dir, (track.dir > 0 ? stretch.a : stretch.b) != station_,
                                                std::any_of(blocks.begin(), blocks.end(), [&](const sg::SectionId s) { return st.sections[ix(s)].occupancy != sg::Occupancy::free; }),
                                                track.changing_until != 0 || track.asked != 0};
        }
        for (auto& p : layout_.pieces)
            if (p.stretch_dir != 0 && p.section == stub.name) p.stretch_dir = dir;
        for (auto& p : layout_.tracks)
            if (p.stretch_dir != 0 && p.section == stub.name) p.stretch_dir = dir;
    }
    console.codes.clear();
    console.codes_known = std::any_of(station.sections.begin(), station.sections.end(), [&](const sg::SectionId s) { return client_.coded(s); }) ||
                          std::any_of(stubs_.begin(), stubs_.end(), [&](const Stub& s) { return s.section != sg::SectionId::none && client_.coded(s.section); });
    if (console.codes_known && console.codes_shown) {
        const auto take = [&](const sg::SectionId id, const std::string& name) {
            if (id == sg::SectionId::none || !client_.coded(id)) return;
            const int way = client_.coding()->way(st, id);
            const auto code = way != 0 ? client_.coding()->code(st, id, way) : sg::SectionCode{};
            if (code.given && code.code != sg::CabCode::none) console.codes[name] = code.code;
        };
        for (const auto id : station.sections) take(id, in.at(id).name);
        for (const auto& stub : stubs_) take(stub.section, stub.name);
    }
    const auto side = [&](const sg::StretchId id, const char* name) {
        if (id == sg::StretchId::none) return;
        const auto& stretch = in.at(id);
        for (std::size_t k = 0; k < stretch.tracks.size(); ++k) live.stretch_dir[name][stretch.tracks[k].name] = st.stretches[ix(id)][k].dir;
    };
    side(station.left, "left");
    side(station.right, "right");

    for (const auto& inst : st.routes) {
        const auto& r = in.at(inst.route);
        if (r.station != station_) continue;
        const bool yellow = r.kind == sg::RouteKind::shunting || inst.invitation; // an invitation's route stands as a yellow band
        if (inst.phase == sg::Phase::waiting) {
            for (auto& run : lead_runs(in, sg::lead_of(in, inst), {}, shapes)) live.queued.push_back({yellow, std::move(run)});
            for (auto& run : route_runs(in, r, {}, shapes)) live.queued.push_back({yellow, std::move(run)});
            continue;
        }
        if (inst.phase == sg::Phase::requested || inst.phase == sg::Phase::refused || inst.phase == sg::Phase::ended) continue;
        const auto still_locked = [&](const sg::SectionId s) { return st.sections[ix(s)].locked_by == inst.id; };
        for (auto& run : lead_runs(in, sg::lead_of(in, inst), still_locked, shapes)) live.routes.push_back({yellow, std::move(run)});
        for (auto& run : route_runs(in, r, still_locked, shapes)) live.routes.push_back({yellow, std::move(run)});
        // The number of the track to leave from, at its group signal while that is open.
        if (inst.from != sg::SectionId::none && inst.signal_open)
            if (const auto it = live.signals.find(in.at(r.start).name); it != live.signals.end() && it->second.aspect) it->second.track = in.at(inst.from).track;
        if (r.beyond_entry) {
            // «Выезд за входной»: at the entry signal, while the permission stands.
            Overlay label;
            label.kind = "pill";
            label.objects = {diagram::Pick{diagram::PickKind::signal, in.at(r.end_signal).name}};
            label.corner = "b";
            label.anchor = "mt";
            label.dy = 6.0f;
            label.tone = Tone::warn;
            label.text = sg::beyond_kind(in, st, r.end_signal) == sg::BeyondKind::staff
                             ? trf("out past %s: key-staff withdrawn %s", in.at(r.end_signal).name.c_str(), client_.time_text(inst.permitted_at).substr(0, 5).c_str())
                             : trf("out past %s: permitted %s", in.at(r.end_signal).name.c_str(), client_.time_text(inst.permitted_at).substr(0, 5).c_str());
            console.overlays.push_back(std::move(label));
        }
        if (inst.invitation) {
            // Under its signal (sheet 09): whether the light burns, and for how long this console has held it.
            Overlay label;
            label.kind = "pill";
            label.objects = {diagram::Pick{diagram::PickKind::signal, in.at(r.start).name}};
            label.corner = "b";
            label.anchor = "mt";
            label.dy = 6.0f;
            label.tone = Tone::normal;
            label.fraction = inst.lit ? 1.0f : 0.0f;
            if (!inst.lit) label.text = tr("invitation: the light is out, hold RMB");
            else if (hold_ && hold_->signal == r.start && hold_->lit_since != 0)
                label.text = trf("invitation: RMB held %s", elapsed(hold_->lit_since, now).c_str());
            else label.text = tr("invitation: the light burns");
            console.overlays.push_back(std::move(label));
        }
        if (inst.phase == sg::Phase::cancelling && inst.timer_until > now) {
            // The time delay of the cancel, at its signal.
            Overlay pill;
            pill.kind = "pill";
            pill.objects = {diagram::Pick{diagram::PickKind::signal, in.at(r.start).name}};
            pill.corner = "t";
            pill.anchor = "mb";
            pill.dy = -4.0f;
            pill.tone = Tone::release;
            pill.text = countdown(inst.timer_until, now);
            const float total = static_cast<float>(r.kind == sg::RouteKind::train ? client_.hello().settings.cancel_train : client_.hello().settings.cancel_shunting);
            pill.fraction = std::clamp(static_cast<float>(inst.timer_until - now) / total, 0.0f, 1.0f);
            console.overlays.push_back(std::move(pill));
        }
    }
    // Left to right: the plates of several trains in one section are drawn side by side in this order (by the line,
    // so the other way round where the diagram lies turned about to it).
    std::vector<diagram::TrainTag> turned;
    for (const auto* mark : client_.left_to_right()) {
        const auto& t = *mark;
        // On the hump cars with no locomotive are the cuts it shows itself (hump_desk.hpp).
        if (hump_ && std::any_of(client_.facts.begin(), client_.facts.end(), [&](const TrainFacts& f) { return f.id == static_cast<std::uint64_t>(ix(t.id)) && f.id != 0 && f.engines == 0; })) continue;
        for (const auto id : t.sections) {
            const auto* drawn = drawn_as(id);
            if (!drawn) continue;
            diagram::TrainTag tag;
            tag.number = t.number;
            tag.section = *drawn;
            const int odd = odd_on_diagram(id);
            tag.dir = t.dir * odd;
            tag.kind = static_cast<diagram::TrainKind>(std::min<int>(t.kind, 4));
            tag.selected = selected_ && selected_->kind == diagram::PickKind::train && selected_->key == t.number;
            (odd > 0 ? live.trains : turned).push_back(std::move(tag));
            break;
        }
    }
    live.trains.insert(live.trains.end(), std::make_move_iterator(turned.rbegin()), std::make_move_iterator(turned.rend()));

    // What is picked.
    if (selected_) live.selected.push_back(*selected_);
    const auto mark = [&](const sg::ObjectRef& object) {
        if (const auto pick = pick_of(object); pick && std::find(live.selected.begin(), live.selected.end(), *pick) == live.selected.end())
            live.selected.push_back(*pick);
    };
    if (pending_.start != sg::SignalId::none) mark(sg::ref(pending_.start));
    if (pending_.from != sg::SectionId::none) mark(sg::ref(pending_.from));
    for (const auto s : pending_.sections) mark(sg::ref(s));
    if (pending_.command)
        std::visit(overloaded{[&](const sg::ThrowSwitch& c) { mark(sg::ref(c.sw)); }, [&](const sg::CloseTrack& c) { mark(sg::ref(c.section)); },
                              [&](const sg::Block& c) { mark(c.object); }, [&](const sg::Reopen& c) { mark(sg::ref(c.signal)); },
                              [&](const sg::CancelRoute& c) {
                                  for (const auto id : st.cancelled_with(c.instance)) mark(sg::ref(in.at(st.instance(id)->route).start));
                              },
                              [&](const sg::SetAutoWorking& c) {
                                  if (const auto* inst = st.instance(c.instance)) mark(sg::ref(in.at(inst->route).start));
                              },
                              [](const auto&) {}},
                   *pending_.command);
    if (hold_) mark(sg::ref(hold_->signal));
    if (const auto object = object_shown()) {
        if (object->kind == sg::ObjectRef::route)
            for (const auto sec : in.at(static_cast<sg::RouteId>(object->id)).sections) mark(sg::ref(sec));
        else mark(*object);
    }

    // A route being picked: its possible ends, the path it would take.
    const bool picking = pending_.start != sg::SignalId::none && !pending_.command;
    const auto kind = directive_ == Directive::shunting_route ? sg::RouteKind::shunting : sg::RouteKind::train;
    if (picking && directive_ == Directive::beyond_entry) {
        for (const auto entry : beyond_entries(in, pending_.start)) {
            live.candidate_signals.insert(in.at(entry).name);
            if (const auto* r = in.beyond_route(pending_.start, entry); r && r->destination != sg::SectionId::none)
                live.candidate_tracks.insert(in.at(r->destination).name);
        }
    } else if (picking && hint_ends && pending_.ask_track) {
        for (const auto* way : ways_to_start()) live.candidate_tracks.insert(in.at(way->track).name);
    } else if (picking && hint_ends) {
        const auto ends_of = [&](const sg::Route& r) {
            if (r.end_signal != sg::SignalId::none && in.at(r.end_signal).station == station_) live.candidate_signals.insert(in.at(r.end_signal).name);
            if (r.to_signal() && in.at(r.next_signal).station == station_) live.candidate_signals.insert(in.at(r.next_signal).name);
            const auto target = r.destination != sg::SectionId::none ? r.destination : r.beyond;
            if (target != sg::SectionId::none && !r.behind_signal && in.at(target).station == station_)
                live.candidate_tracks.insert(in.at(target).name);
        };
        for (const auto id : in.routes_from(pending_.start))
            if (in.at(id).station == station_ && in.at(id).kind == kind && sg::runs_over(in.at(id), pending_.through)) ends_of(in.at(id));
        if (compound()) {
            if (far_.start != pending_.start || far_.through != pending_.through) {
                far_.start = pending_.start;
                far_.through = pending_.through;
                far_.ends = sg::far_routes(in, pending_.start, pending_.through);
            }
            for (const auto id : far_.ends) ends_of(in.at(id));
        }
    }
    // The variant buttons: each at its piece of track; those that can be pressed now, those that are.
    const auto& open = variants_open();
    for (std::size_t i = 0; i < in.variants.size(); ++i) {
        const auto& v = in.variants[i];
        if (v.station != station_) continue;
        const auto id = static_cast<sg::VariantId>(i);
        diagram::VariantDot dot;
        dot.name = v.name;
        if (shapes) {
            if (const auto it = shapes->find(v.edge); it != shapes->end()) dot.at = it->second;
        } else {
            for (const auto n : {in.edges[v.edge].a, in.edges[v.edge].b}) dot.at.push_back({in.nodes[n].x, in.nodes[n].y});
        }
        const bool pressed = std::find(pending_.through.begin(), pending_.through.end(), id) != pending_.through.end();
        dot.open = pressed || std::find(open.begin(), open.end(), id) != open.end();
        if (hump_ && !dot.open) continue; // the hump's diagram is kept free of what cannot be pressed
        dot.lit = dot.open && !pressed && hint_ends;
        if (pressed) live.selected.push_back({diagram::PickKind::variant, v.name});
        live.variants.push_back(std::move(dot));
    }
    const sg::Route* shown = pending_.route != sg::RouteId::none ? &in.at(pending_.route) : nullptr;
    auto whole = pending_.chain;
    auto from = pending_.from; // at a group signal: the way from its track is shown with the route
    if (pending_.ask_track && console.interaction.hovered && console.interaction.hovered->kind == diagram::PickKind::section) from = in.section(key(console.interaction.hovered->key));
    if (from != sg::SectionId::none)
        for (const auto* way : ways_to_start())
            if (way->track == from)
                for (auto& run : lead_runs(in, way, {}, shapes)) live.preview.push_back({kind == sg::RouteKind::shunting, std::move(run)});
    if (!shown && picking && console.interaction.hovered) {
        const auto& h = *console.interaction.hovered;
        sg::RouteEnd end;
        if (h.kind == diagram::PickKind::signal) end.signal = in.signal(key(h.key));
        if (h.kind == diagram::PickKind::section) end.section = in.section(key(h.key));
        if (directive_ != Directive::beyond_entry) {
            shown = find_route(in, pending_.start, end, kind, pending_.through);
            if (!shown && compound()) whole = far_way(end);
        } else
            for (const auto entry : beyond_entries(in, pending_.start))
                if (const auto* r = in.beyond_route(pending_.start, entry); r && (entry == end.signal || (end.section != sg::SectionId::none && r->destination == end.section)))
                    shown = r;
    }
    if (shown)
        for (auto& run : route_runs(in, *shown, {}, shapes)) live.preview.push_back({shown->kind == sg::RouteKind::shunting, std::move(run)});
    for (const auto id : whole)
        for (auto& run : route_runs(in, in.at(id), {}, shapes)) live.preview.push_back({false, std::move(run)});

    // What stood against the last command, outlined when asked.
    if (show_blockers_ && notice_)
        for (const auto& object : notice_->objects)
            if (const auto pick = pick_of(object)) {
                Overlay frame;
                frame.kind = "frame";
                frame.objects = {*pick};
                frame.tone = Tone::error;
                frame.pad = 5.0f;
                console.overlays.push_back(std::move(frame));
            }
}

void Desk::build_bar() {
    const bool mine = commands();
    const bool dead = !client_.link || !mine;
    const auto add = [&](const Directive d, const char* sub, const bool responsible = false) {
        Command c;
        c.label = directive_label(d);
        c.sub = sub;
        c.chosen = directive_ == d && !dead;
        c.responsible = responsible;
        c.disabled = dead;
        console.commands.push_back(std::move(c));
        bar_.push_back(d);
    };
    console.commands.clear();
    bar_.clear();
    if (!hump_) add(Directive::train_route, "F1");
    add(Directive::shunting_route, "F2");
    add(Directive::cancel, "F3");
    if (!hump_) {
        add(Directive::invitation, tr("ПС · responsible"), true);
        add(Directive::beyond_entry, tr("beyond the station's border"));
    }
    add(Directive::switches, "F5");
    add(Directive::release, tr("responsible (a command)"), true);
    add(Directive::close_track, "F7");
    if (!hump_) {
        add(Directive::direction, "F8");
        add(Directive::auto_working, "F9");
    }
    console.mode_tone = Tone::normal;
    if (!client_.link) {
        console.mode = tr("No link to the server");
        console.mode_hint = tr("the last known state is shown; commands are not sent");
        console.mode_tone = Tone::error;
    } else if (!mine) {
        console.mode = hump_ ? tr("The hump is not under your control") : tr("The station is not under your control");
        console.mode_hint = tr("you see it, the commands are its controller's");
        console.mode_tone = Tone::warn;
    } else {
        console.mode = trf("Mode: %s", directive_label(directive_));
        console.mode_hint = directive_hint(directive_);
    }
}

void Desk::build_hint() {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    console.hint.clear();
    console.hint_lead.clear();
    console.hint_items.clear();
    console.hint_tone = Tone::info;
    if (view_only) return;
    const auto strip = [&](std::string lead, std::string text, const Tone tone) {
        console.hint_lead = std::move(lead);
        console.hint = std::move(text);
        console.hint_tone = tone;
    };
    if (!client_.link) {
        strip(tr("No link to the server."),
              tr("The last known state is shown, commands are not sent. When the link is back, the state is checked anew."), Tone::error);
        return;
    }
    if (!client_.mirror.valid) return;
    const auto& me = client_.hello().you;
    const auto& s = st.stations[ix(station_)];
    const bool mine = commands();
    // A directive that waits for this ДСП's «Принять».
    if (s.directive && me.role == sg::Role::dsp && s.directive_user == me.user) {
        strip(s.directive_by_server ? tr("The server's directive:") : tr("The DNC's directive:"),
              s.directive_to == sg::Control::dsp ? tr("the station goes to you on autonomous control") : tr("the station goes back to central control"),
              Tone::warn);
        console.hint_items.push_back(button(tr("Accept"), "desk.accept:1"));
        console.hint_items.push_back(button(tr("Decline (a directive)"), "desk.accept:0"));
        return;
    }
    // «Выезд за входной» that waits for this seat's word: the ДНЦ's, or the ДСП's of the station the stretch leads to.
    {
        for (const auto& inst : st.routes) {
            const auto& r = in.at(inst.route);
            if (!consent_asked(inst)) continue;
            strip(tr("A request for your consent:"),
                  trf("the DSP of %s asks to let a shunting move out past its entry signal %s from %s; no train goes onto that track of the stretch until the move is back",
                      in.at(r.station).name.c_str(), in.at(r.end_signal).name.c_str(), in.at(r.start).name.c_str()),
                  Tone::warn);
            console.hint_items.push_back(button(tr("Consent (to the move out)"), "desk.beyond.consent:1"));
            console.hint_items.push_back(button(tr("Refuse (the move out)"), "desk.beyond.consent:0"));
            return;
        }
    }
    if (s.request_user != 0 && me.role == sg::Role::dnc) {
        strip(tr("A request for control:"), tr("a DSP asks for this station on autonomous control"), Tone::warn);
        console.hint_items.push_back(button(tr("Hand it over to the DSP"), "desk.give"));
        console.hint_items.push_back(button(tr("Decline the request"), "desk.request:0"));
        return;
    }
    if (hold_) {
        const auto* inst = instance_from(hold_->signal, false);
        const bool lit = inst && inst->lit;
        strip(trf("Invitation at %s:", in.at(hold_->signal).name.c_str()),
              lit ? tr("the light burns; keep RMB held on the diagram until the train's head passes the signal")
                  : tr("hold RMB on the diagram: the light burns while the button is held, until the train's head passes the signal"),
              lit ? Tone::ok : Tone::warn);
        console.hint_items.push_back(button(tr("Finish (Esc)"), "desk.drop"));
        return;
    }
    if (pending_.command) {
        std::string text = tr("RMB on the diagram: confirm; Esc drops it");
        Tone tone = Tone::info;
        if (pending_.previewed && !pending_.reasons.empty()) {
            const bool waits = std::all_of(pending_.reasons.begin(), pending_.reasons.end(), [](const sg::Reason& r) { return r.waits; });
            text += ". ";
            // A route from a console is refused under both sets of rules (rules 11); what still waits
            // is another command's own (the «Игровые» rules).
            const bool route = std::holds_alternative<sg::SetRoute>(*pending_.command);
            text += waits && !route && !st.professional ? tr("Now it would wait in the queue:") : tr("Now it would be refused:");
            text += " " + sg::describe(pending_.reasons, in, &st);
            if (route)
                if (const auto round = way_round(pending_.route, pending_.from); !round.empty()) text += "; " + round;
            tone = Tone::warn;
        } else if (sg::responsible(*pending_.command, in, st)) {
            text += ". ";
            text += tr("A responsible command: its window opens after RMB");
            tone = Tone::warn;
        }
        strip(sg::describe(*pending_.command, in, st) + ":", std::move(text), tone);
        // The same as RMB and Esc, as buttons: the mouse's right button on a diagram is nobody's first guess.
        console.hint_items.push_back(button(tr("Confirm (a chosen command)"), "desk.confirm"));
        console.hint_items.push_back(button(tr("Drop it (Esc)"), "desk.drop"));
        return;
    }
    if (pending_.start != sg::SignalId::none) {
        // A wrong end was clicked: the strip says why (and what to click) while its notice lasts, then the hint again.
        if (notice_ && notice_->tone == Tone::warn && notice_->until != 0.0) {
            strip(notice_->lead, notice_->text, notice_->tone);
            track_buttons();
            return;
        }
        if (pending_.ask_track) {
            std::string name = start_name();
            if (pending_.route != sg::RouteId::none) name = in.at(pending_.route).name;
            else if (!pending_.chain.empty()) name = sg::chain_name(in, pending_.chain);
            const bool whole = !(pending_.end == sg::RouteEnd{});
            strip(directive_ == Directive::shunting_route ? (whole ? trf("Shunting route %s:", name.c_str()) : trf("Shunting route from %s:", name.c_str()))
                                                          : (whole ? trf("Route %s:", name.c_str()) : trf("Train route from %s:", name.c_str())),
                  tr("from which track? LMB on it or a button; Esc drops it"), Tone::info);
            track_buttons();
            return;
        }
        if (directive_ == Directive::beyond_entry) {
            strip(trf("Out past the entry signal from %s:", in.at(pending_.start).name.c_str()),
                  tr("LMB: the entry signal the move goes out past (lit light blue); Esc drops it"), Tone::info);
            return;
        }
        std::string text = hint_ends ? tr("LMB: the end, a signal or a track (lit light blue); Esc drops it") : tr("LMB: the end, a signal or a track; Esc drops it");
        if (directive_ == Directive::invitation) {
            if (!sg::variants_ahead(in, pending_.start, sg::RouteKind::train, {}).empty()) text += std::string(". ") + tr("An invitation goes by the main way only");
        } else if (!variants_open().empty()) {
            text = hint_ends ? tr("LMB: the end or a button «В…» (lit light blue); Esc drops it") : tr("LMB: the end or a button «В…»; Esc drops it");
        }
        strip(directive_ == Directive::shunting_route ? trf("Shunting route from %s:", start_name().c_str())
              : directive_ == Directive::invitation ? trf("Invitation at %s:", in.at(pending_.start).name.c_str())
                                                    : trf("Train route from %s:", start_name().c_str()),
              std::move(text), Tone::info);
        track_buttons();
        return;
    }
    if (const auto* held = waits_for_clock()) {
        strip(held->text + ":", tr("the command is given, the time stands: it is done after «Продолжить»"), Tone::warn);
        return;
    }
    if (notice_) {
        std::string text = notice_->text;
        if (const auto round = way_round(notice_->route, notice_->from); !round.empty()) text += "; " + round;
        strip(notice_->lead, std::move(text), notice_->tone);
        if (!notice_->objects.empty()) {
            auto b = button(show_blockers_ ? tr("Hide what blocks") : tr("Show what blocks"), "desk.blockers");
            b.chosen = show_blockers_;
            console.hint_items.push_back(std::move(b));
        }
        return;
    }
    if (hump_) return;
    if (mine) {
        // A neighbour asks for a stretch's direction: this station sends there now, its consent is needed.
        for (const auto id : in.stretches_of(station_)) {
            const auto& stretch = in.at(id);
            for (std::size_t k = 0; k < stretch.tracks.size(); ++k) {
                const auto& t = st.stretches[ix(id)][k];
                const auto other = stretch.a == station_ ? stretch.b : stretch.a;
                const std::string ids = std::to_string(ix(id)) + ":" + std::to_string(k);
                if (stretch.tracks[k].semi_automatic) {
                    const auto view = line_block_view(t, stretch.a == station_ ? +1 : -1);
                    if (!view.ours || other == sg::StationId::none) continue;
                    strip(view.closed ? tr("The train has arrived:") : tr("The consent is asked:"),
                          view.closed ? trf("from %s by track %s; give the arrival when it is in as a whole", in.at(other).name.c_str(), stretch.tracks[k].name.c_str())
                                      : trf("%s wants to send by track %s; your consent is needed", in.at(other).name.c_str(), stretch.tracks[k].name.c_str()),
                          Tone::warn);
                    console.hint_items.push_back(button(view.second.text, "desk.lineblock:" + ids + ":" + block_signal_word(view.second.signal)));
                    if (!view.closed) console.hint_items.push_back(button(tr("Refuse the consent"), "desk.lineblock:" + ids + ":withdraw"));
                    return;
                }
                if (t.asked == 0 || t.changing_until != 0) continue;
                if ((t.dir > 0 ? stretch.a : stretch.b) != station_) continue;
                strip(tr("A change of direction is asked:"),
                      other == sg::StationId::none ? trf("track %s of the stretch", stretch.tracks[k].name.c_str())
                                                   : trf("%s wants to send by track %s; your consent is needed", in.at(other).name.c_str(), stretch.tracks[k].name.c_str()),
                      Tone::warn);
                console.hint_items.push_back(button(tr("Give consent"), "desk.consent:" + ids + ":1"));
                console.hint_items.push_back(button(tr("Refuse the consent"), "desk.consent:" + ids + ":0"));
                return;
            }
        }
        return;
    }
    // Somebody else's station.
    std::string who;
    switch (s.control) {
    case sg::Control::nobody:
        who = real_line ? tr("nobody: the routes that were set stay; ask for control to work here") : tr("nobody: the server's automation sets the routes");
        break;
    case sg::Control::dc: who = tr("the DNC (central control)"); break;
    case sg::Control::dsp: who = tr("another DSP (autonomous control)"); break;
    }
    if (me.role == sg::Role::dsp) {
        if (s.request_user == me.user) {
            strip(tr("The request for control is with the DNC:"), tr("it waits for the directive"), Tone::warn);
            console.hint_items.push_back(button(tr("Withdraw the request"), "desk.request:0"));
        } else {
            strip(tr("The station is controlled by:"), std::move(who), Tone::warn);
            console.hint_items.push_back(button(tr("Ask for control"), "desk.request:1"));
        }
    } else if (me.role == sg::Role::dnc) {
        strip(tr("The station is controlled by:"), std::move(who), Tone::warn);
        console.hint_items.push_back(button(tr("Take it under central control (a directive)"), "desk.take"));
    }
}

void Desk::build_queue() {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto now = client_.clock.tick;
    console.queue.clear();
    queue_ids_.clear();
    console.queue_selected = -1;
    // The routes of a compound one that stand alike are one row; the one a train is on, one being cancelled
    // by itself and one set to auto working are rows of their own.
    const auto alike = [](const sg::RouteInstance& i) {
        const auto used = i.phase == sg::Phase::closed_by_train || i.phase == sg::Phase::releasing;
        return std::tuple{i.phase == sg::Phase::waiting, i.phase == sg::Phase::cancelling, used, i.auto_working};
    };
    for (const auto& first : st.routes) {
        if (in.at(first.route).station != station_) continue;
        // The hump's console: the routes that touch what it has.
        if (hump_ && std::none_of(in.at(first.route).sections.begin(), in.at(first.route).sections.end(),
                                  [&](const sg::SectionId s) { return std::find(hump_->sections.begin(), hump_->sections.end(), s) != hump_->sections.end(); }))
            continue;
        if (const auto* before = st.before(first.id); before && alike(*before) == alike(first)) continue;
        std::vector<const sg::RouteInstance*> pieces;
        for (const auto id : st.chain(first.id)) {
            const auto* piece = st.instance(id);
            if (alike(*piece) != alike(first)) break;
            pieces.push_back(piece);
        }
        // Its state is that of the route which is not ready yet; all of them open: of the first.
        const auto* shown = &first;
        for (const auto phase : {sg::Phase::locked_full, sg::Phase::throwing})
            for (auto piece = pieces.rbegin(); piece != pieces.rend(); ++piece)
                if ((*piece)->phase == phase) shown = *piece;
        for (const auto* piece : pieces)
            if (piece->phase == sg::Phase::cancelling && piece->timer_until > shown->timer_until) shown = piece;
        const auto& inst = *shown;
        const auto& r = in.at(first.route);
        QueueRow row;
        row.route = r.beyond_entry ? beyond_title(in, r) : sg::title_of(in, first.route, first.from);
        if (pieces.size() > 1) {
            sg::RouteChain chain;
            for (const auto* piece : pieces) chain.push_back(piece->route);
            row.route = sg::chain_name(in, chain);
            if (first.from != sg::SectionId::none) row.route = trf("%s from track %s", row.route.c_str(), in.at(first.from).track.c_str());
        }
        row.waiting = inst.phase == sg::Phase::waiting;
        row.auto_working = inst.auto_working;
        // The train it is for: the one on the approach to its signal, or standing before it.
        const auto& start = in.at(r.start);
        const sg::TrainMark* train = start.behind != sg::SectionId::none ? st.train_in(start.behind) : nullptr;
        for (const auto sec : start.approach)
            if (!train) train = st.train_in(sec);
        if (first.from != sg::SectionId::none && !train) train = st.train_in(first.from);
        if (train && train->dir == start.dir) {
            row.train.number = train->number;
            row.train.dir = train->dir * (start.behind != sg::SectionId::none ? odd_on_diagram(start.behind) : +1);
            row.train.kind = static_cast<diagram::TrainKind>(std::min<int>(train->kind, 4));
        }
        switch (inst.phase) {
        case sg::Phase::waiting:
            row.state = {tr("waits"), Tone::info, ""};
            row.why = sg::describe(inst.why, in, &st);
            if (inst.consent_wanted) {
                const auto neighbour = sg::beyond_neighbour(in, r.end_signal);
                if ((inst.consent_missing & 3) == 3 && neighbour != sg::StationId::none)
                    row.why = trf("waits for the consent of the DSP of %s and of the DNC", in.at(neighbour).name.c_str());
                else if ((inst.consent_missing & 2) != 0 && neighbour != sg::StationId::none)
                    row.why = trf("waits for the consent of the DSP of %s", in.at(neighbour).name.c_str());
                else if ((inst.consent_missing & 1) != 0) row.why = tr("waits for the DNC's consent");
            } else if (pieces.size() == 1 && !r.beyond_entry) {
                if (const auto round = way_round(inst.route, inst.from); !round.empty()) row.why += "; " + round;
            }
            break;
        case sg::Phase::beyond:
            if (sg::beyond_kind(in, st, r.end_signal) == sg::BeyondKind::staff) {
                row.state = {trf("withdrawn %s", client_.time_text(inst.permitted_at).substr(0, 5).c_str()), Tone::warn, ""};
                row.why = tr("the key-staff is with the driver of the move; the stretch is locked from both ends until the key is put back («Вставить ключ-жезл» at the stretch), once the move is back inside");
            } else {
                row.state = {trf("permitted %s", client_.time_text(inst.permitted_at).substr(0, 5).c_str()), Tone::warn, ""};
                row.why = tr("a verbal permission; no train goes onto that track of the stretch until the move is back (it ends by itself)");
            }
            break;
        case sg::Phase::throwing:
            row.state = {tr("switches are being thrown"), Tone::moving, ""};
            break;
        case sg::Phase::locked_full:
            if (inst.invitation) {
                row.state = {inst.lit ? tr("invitation: lit") : tr("invitation: locked"), Tone::warn, ""};
                row.why = tr("the light burns while RMB is held");
            } else {
                row.state = {tr("locked, the signal is closed"), Tone::warn, ""};
                auto why = inst.why;
                if (pieces.size() > 1 && why.code != sg::ReasonCode::none) why.route = inst.route; // which of them
                row.why = inst.needs_reopen ? std::string(tr("closed by a lost condition: «Повторное открытие» opens it again")) : sg::describe(why, in, &st);
            }
            break;
        case sg::Phase::open:
            row.state = {tr("set, the signal is open"), r.kind == sg::RouteKind::shunting ? Tone::shunt : Tone::route, ""};
            row.why = aspect_text(st.signals[ix(r.start)].shown);
            break;
        case sg::Phase::closed_by_train:
        case sg::Phase::releasing:
            row.state = {tr("used by a train"), Tone::neutral, ""};
            row.why = tr("its sections are released behind the train");
            break;
        case sg::Phase::cancelling:
            row.state = {trf("cancelling · %s", countdown(inst.timer_until, now).c_str()), Tone::release, ""};
            row.why = tr("the signal is closed, the route is released when the time delay ends");
            break;
        default: continue;
        }
        if (r.beyond_entry && inst.phase != sg::Phase::beyond && inst.phase != sg::Phase::waiting)
            row.why = trf("%s · permitted %s", row.why.c_str(), client_.time_text(inst.permitted_at).substr(0, 5).c_str());
        if (inst.auto_working) row.why = row.why.empty() ? std::string(tr("auto working")) : trf("%s · auto working", row.why.c_str());
        // Who put it there (rules 11: a route that waits is one nobody gave by hand, and the list says
        // what will set it): auto working's next instance, a station's automation, the server with its
        // own words (its train, the player, the mod), «Выезд за входной» waiting for its consents.
        if (row.waiting && inst.consent_wanted) {
            row.by = tr("«Выезд за входной»");
        } else if (inst.auto_working && inst.series != inst.id) {
            row.by = tr("Auto working");
            row.automatic = true;
        } else {
            switch (inst.by.role) {
            case sg::Role::dsp: row.by = client_.mine(inst.by) ? tr("DSP") : tr("another DSP"); break;
            case sg::Role::dnc: row.by = tr("DNC"); break;
            case sg::Role::hump: row.by = tr("DSPG"); break;
            case sg::Role::automation:
                row.by = trf("automation of station %s", in.at(r.station).name.c_str());
                row.automatic = true;
                break;
            default:
                row.by = inst.source.empty() ? std::string(tr("server")) : inst.source;
                row.automatic = true;
                break;
            }
        }
        if (first.id == queue_selected_) console.queue_selected = static_cast<int>(console.queue.size());
        console.queue.push_back(std::move(row));
        queue_ids_.push_back(first.id);
    }
    console.responsible_count = static_cast<int>(st.responsible_count(station_));
}

void Desk::build_journal() {
    console.journal.clear();
    const auto& me = client_.hello().you;
    for (auto it = client_.journal.rbegin(); it != client_.journal.rend() && console.journal.size() < 400; ++it) {
        const auto& e = *it;
        if (e.station != station_ && e.station != sg::StationId::none) continue;
        TimedText row;
        row.time = client_.time_text(e.tick);
        row.text = e.text;
        switch (e.role) {
        case sg::Role::dsp: row.who = e.user == me.user && me.role == sg::Role::dsp ? tr("DSP") : tr("another DSP"); break;
        case sg::Role::dnc: row.who = tr("DNC"); break;
        case sg::Role::hump: row.who = tr("DSPG"); break;
        case sg::Role::automation: row.who = tr("Automation"); break;
        case sg::Role::admin: row.who = tr("Administrator"); break;
        case sg::Role::server: row.who = tr("Server"); break;
        }
        switch (e.kind) {
        case sg::JournalKind::refusal: row.tone = Tone::error; break;
        case sg::JournalKind::alarm: row.tone = Tone::warn; break;
        case sg::JournalKind::responsible: row.tone = Tone::callout; break;
        case sg::JournalKind::bell: row.tone = Tone::warn; break;
        default: break;
        }
        console.journal.push_back(std::move(row));
    }
}

void Desk::build_status() {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto& hello = client_.hello();
    const auto& station = in.at(station_);
    console.control.reset();
    console.bell.reset();
    console.chips.clear();
    console.status.clear();
    if (hello.simulator && !hello.people) console.status.push_back({client_.link ? tr("Simulator: the link is up") : tr("Simulator: the link to the server is lost"), client_.link ? Tone::ok : Tone::error, false});
    else console.status.push_back({client_.link ? tr("Server: the link is up") : tr("Server: no link"), client_.link ? Tone::ok : Tone::error, false});
    console.status.push_back({hello.you.role == sg::Role::dnc ? std::string(tr("Role: DNC"))
                              : hello.you.role == sg::Role::hump ? trf("Role: DSPG · %s", station.name.c_str()) : trf("Role: DSP · %s", station.name.c_str()), Tone::normal, false});
    if (!client_.mirror.valid) return;
    std::string clock = trf("Game time %s", client_.time_text(client_.clock.tick).c_str());
    if (hello.simulator) clock += client_.clock.paused ? std::string(" · ") + tr("pause") : " · ×" + std::to_string(client_.clock.speed);
    if (hump_) {
        console.control = commands() ? Chip{tr("The hump: you"), Tone::info, ""} : Chip{tr("The hump: another DSPG"), Tone::neutral, ""};
        console.status.push_back({std::move(clock), Tone::normal, true});
        return;
    }
    const auto& s = st.stations[ix(station_)];
    Chip control;
    switch (s.control) {
    case sg::Control::dsp:
        control = commands() ? Chip{tr("Control: DSP (you)"), Tone::info, ""} : Chip{tr("Control: another DSP"), Tone::neutral, ""};
        break;
    case sg::Control::dc: control = commands() ? Chip{tr("Control: DNC (you)"), Tone::info, ""} : Chip{tr("Control: DNC, central"), Tone::neutral, ""}; break;
    case sg::Control::nobody: control = Chip{real_line ? tr("Control: nobody") : tr("Control: nobody, the automation"), Tone::warn, ""}; break;
    }
    console.status.push_back({control.text, control.tone, false});
    console.control = std::move(control);
    console.chips.push_back({st.professional ? tr("Rules: «Профессиональные»") : tr("Rules: «Игровые»"), Tone::neutral, ""});
    // The approach bell: a train on the approach to an entry signal (sounds.hpp: the same lamp rings).
    if (const auto bell = approach_bell(in, st, station_)) {
        const auto& g = in.at(bell->signal);
        console.bell = Chip{trf("Bell: to %s, train %s", g.name.c_str(), bell->train->number.c_str()), Tone::warn, "bell"};
        console.status.push_back({trf("Approach bell: to %s, train %s", g.name.c_str(), bell->train->number.c_str()), Tone::warn, true});
    }
    // The hump's repeaters while its duty officer is at the console: each hump signal as it stands, and whether trains
    // may be pushed onto its track.
    if (const auto* hump = in.hump_of(station_)) {
        const auto h = static_cast<std::size_t>(hump - in.humps.data());
        if (h < st.humps.size() && st.humps[h].user != 0)
            for (std::size_t i = 0; i < hump->approaches.size(); ++i) {
                const auto& a = hump->approaches[i];
                const auto shown = st.signals[ix(a.signal)].shown;
                const auto light = sg::hump_light(shown);
                const bool consent = (st.humps[h].consent >> i & 1u) != 0;
                std::string words = in.at(a.signal).name + ": " + sg::hump_aspect_text(light != 0 ? shown : sg::Aspect::red) + " · ";
                words += consent ? trf("track %s: pushing consented", a.track.c_str()) : trf("track %s: no consent to push", a.track.c_str());
                console.chips.push_back({std::move(words), light == 0 ? Tone::error : light == sg::Hump::fast ? Tone::ok : light == sg::Hump::back ? Tone::neutral : Tone::warn, ""});
            }
    }
    console.status.push_back({std::move(clock), Tone::normal, true});
}

void Desk::build_object() {
    auto& panel = console.object;
    panel = ObjectPanel{};
    const auto& in = client_.infra();
    const auto& st = client_.state();
    if (selected_) note_.reset();
    if (note_) {
        panel.title = note_->first;
        Block text;
        text.kind = "text";
        text.text = note_->second;
        panel.blocks.push_back(std::move(text));
        return;
    }
    if (!selected_ || !client_.mirror.valid) {
        panel.title = tr("Nothing is chosen");
        Block text;
        text.kind = "text";
        text.dim = true;
        text.text = tr("LMB on the diagram chooses an object: its state and its commands are shown here. The middle button opens the same commands as a menu.");
        panel.blocks.push_back(std::move(text));
        return;
    }
    const auto& pick = *selected_;
    panel.object = pick;
    const std::string k = key(pick.key);
    Block props;
    props.kind = "props";
    const auto prop = [&](const char* label, std::string value, const Tone tone = Tone::normal) {
        props.properties.push_back({label, std::move(value), tone});
    };
    std::vector<Block> more;
    switch (pick.kind) {
    case diagram::PickKind::signal: {
        const auto id = in.signal(k);
        if (id == sg::SignalId::none) return;
        const auto& g = in.at(id);
        const auto& s = st.signals[ix(id)];
        panel.title = trf("Light signal %s", g.name.c_str());
        const bool open = permissive(s.shown);
        panel.chip = s.shown == sg::Aspect::invitation ? Chip{tr("invitation"), Tone::warn, ""}
                     : s.shown == sg::Aspect::off     ? Chip{tr("dark"), Tone::error, ""}
                     : open ? Chip{trf("open: %s", aspect_text(s.shown)), s.shown == sg::Aspect::green ? Tone::ok : Tone::warn, ""}
                            : Chip{tr("closed (a signal)"), Tone::neutral, ""};
        if (view_only) panel.chip.reset(); // said over the panel already, by both signallings
        prop(tr("Kind"), trf("%s, %s", signal_kind_text(g), g.dir > 0 ? tr("odd (a direction)") : tr("even (a direction)")));
        prop(tr("Aspect"), shown_text(g, s.shown), open ? Tone::warn : Tone::normal);
        if (const auto* inst = instance_from(id, true)) {
            const auto& r = in.at(inst->route);
            std::string text = sg::title_of(in, inst->route, inst->from);
            text += r.kind == sg::RouteKind::shunting ? std::string(", ") + tr("shunting (a route's kind)") : std::string(", ") + tr("train (a route's kind)");
            if (inst->phase == sg::Phase::waiting) text += std::string(" · ") + tr("in the queue");
            if (inst->auto_working) text += std::string(" · ") + tr("auto working");
            prop(tr("Route"), std::move(text));
            if (inst->phase == sg::Phase::cancelling)
                prop(tr("Cancel"), trf("time delay, %s left", countdown(inst->timer_until, client_.clock.tick).c_str()), Tone::release);
        } else {
            prop(tr("Route"), tr("none is set"));
        }
        const sg::TrainMark* train = nullptr;
        for (const auto sec : g.approach)
            if (!train) train = st.train_in(sec);
        if (g.kind == sg::SignalKind::entry) prop(tr("Approach"), train ? trf("occupied: train %s", train->number.c_str()) : std::string(tr("free")), train ? Tone::warn : Tone::normal);
        if (s.blocked) prop(tr("Blocking"), tr("blocked: no route from it"), Tone::blocked);
        if (s.fault != sg::LampFault::none)
            prop(tr("Fault"), s.fault == sg::LampFault::red ? tr("the red lamp has burnt out") : tr("a permissive lamp has burnt out"), Tone::error);
        // By the state the console has: a server of any age is asked for nothing. The review says it itself.
        if (!view_only)
            for (auto& block : why_blocks(sg::explain(in, st, id), {why_open_, object_shown(), [&](const sg::ObjectRef& object) { return can_show(object); }})) more.push_back(std::move(block));
        if (!g.lenses.empty() && !view_only) { // (the review draws both signallings' lights itself)
            Block heading;
            heading.kind = "heading";
            heading.text = tr("Lights on site");
            more.push_back(std::move(heading));
            Block lights;
            lights.kind = "lights";
            lights.lenses = sg::lenses_shown(in, id);
            diagram::aspect_lenses(aspect_of(s.shown), lights.lenses, lights.lit, lights.flashing);
            more.push_back(std::move(lights));
        }
        if (can_report && !view_only) {
            Block row;
            row.kind = "buttons";
            row.per_row = 1;
            row.items.push_back(button(tr("Report a wrong signal…"), "desk.report:" + k));
            more.push_back(std::move(row));
        }
        break;
    }
    case diagram::PickKind::switch_: {
        const auto id = in.sw(k);
        if (id == sg::SwitchId::none) return;
        const auto& w = in.at(id);
        const auto& s = st.switches[ix(id)];
        panel.title = trf("Switch %s", w.number.c_str());
        panel.chip = s.run_through ? Chip{tr("run through"), Tone::error, ""}
                     : s.position == sg::Position::lost ? Chip{tr("no control"), Tone::error, ""}
                     : s.position == sg::Position::moving ? Chip{tr("being thrown"), Tone::moving, ""}
                     : Chip{s.minus ? tr("minus") : tr("plus"), Tone::ok, ""};
        prop(tr("Position"), s.position == sg::Position::moving ? (s.minus ? tr("going to minus") : tr("going to plus"))
                             : s.position == sg::Position::lost ? tr("not reported")
                             : s.minus ? tr("minus") : tr("plus"));
        prop(tr("Section"), in.at(w.section).name);
        if (w.trap)
            prop(tr("Trap switch"), !s.minus ? std::string(tr("its normal position: into the dead end"))
                                    : s.return_at != 0 ? trf("goes back to the dead end by itself in %s", countdown(s.return_at, client_.clock.tick).c_str())
                                                       : std::string(tr("goes back to the dead end by itself, a minute after nothing holds it")),
                 s.return_at != 0 ? Tone::release : Tone::neutral);
        if (w.pair != sg::SwitchId::none) prop(tr("Crossover"), trf("thrown together with switch %s", in.at(w.pair).number.c_str()));
        if (s.locked_by != sg::RouteInstanceId::none) {
            const auto* inst = st.instance(s.locked_by);
            prop(tr("Locking"), inst ? trf("in route %s", sg::title_of(in, inst->route, inst->from).c_str()) : std::string(tr("in a route")), Tone::route);
        }
        if (const auto* inst = sg::flank_holder(in, st, id)) prop(tr("Flank switch"), trf("in route %s", sg::title_of(in, inst->route, inst->from).c_str()), Tone::route);
        if (s.blocked) prop(tr("Blocking"), tr("blocked: it is not thrown"), Tone::blocked);
        if (s.run_through) prop(tr("Fault"), tr("trailed against its position: it has no control until it is repaired"), Tone::error);
        break;
    }
    case diagram::PickKind::section: {
        const auto id = in.section(k);
        if (id == sg::SectionId::none) return;
        const auto& info = in.at(id);
        const auto& s = st.sections[ix(id)];
        panel.title = info.track.empty() ? trf("Section %s", info.name.c_str()) : trf("Track %s", info.track.c_str());
        const auto* train = st.train_in(id);
        panel.chip = s.occupancy == sg::Occupancy::occupied ? Chip{tr("occupied"), Tone::error, ""}
                     : s.occupancy == sg::Occupancy::unknown ? Chip{tr("no data"), Tone::nodata, ""}
                     : s.locked_by != sg::RouteInstanceId::none ? Chip{tr("locked · free"), Tone::route, ""}
                     : Chip{tr("free"), Tone::neutral, ""};
        prop(tr("Kind"), info.plain() ? tr("a section with no switch")
                         : info.kind == sg::SectionKind::switch_area ? tr("a switch section")
                         : !info.access.empty() ? tr("an access track")
                         : info.kind == sg::SectionKind::block ? tr("a block section of the stretch")
                         : tr("a track"));
        if (info.kind != sg::SectionKind::switch_area || info.plain()) {
            // Joint to joint (a switch section's branches would add up to nothing useful), and how many
            // conventional 14 m cars fit in it (rounded down: what fits).
            std::int64_t mm = 0;
            for (const auto e : info.edges)
                if (e < in.edges.size()) mm += in.edges[e].length_mm;
            if (mm > 0)
                prop(tr("Length"), trf("%.0f m, %d conventional cars", static_cast<double>(mm) / 1000.0, static_cast<int>(mm / 14000)));
        }
        if (s.occupancy == sg::Occupancy::occupied)
            prop(tr("Occupied"), train ? trf("train %s", train->number.c_str()) : std::string(tr("no train is known there (a faulty track circuit?)")), Tone::error);
        if (s.locked_by != sg::RouteInstanceId::none) {
            const auto* inst = st.instance(s.locked_by);
            prop(tr("Locking"), inst ? trf("in route %s", sg::title_of(in, inst->route, inst->from).c_str()) : std::string(tr("in a route")), Tone::route);
        }
        if (client_.coded(id)) {
            const auto why = sg::explain_code(in, *client_.coding(), st, id);
            const int way = client_.coding()->way(st, id);
            const auto code = why.open ? client_.coding()->code(st, id, way).code : sg::CabCode::none;
            prop(tr("Code"), sg::code_text(code), code == sg::CabCode::red_yellow ? Tone::error : code == sg::CabCode::yellow ? Tone::warn : code == sg::CabCode::green ? Tone::ok : Tone::neutral);
            for (auto& block : why_blocks(why, {why_open_, object_shown(), [&](const sg::ObjectRef& object) { return can_show(object); }})) more.push_back(std::move(block));
        }
        if (s.release_at != 0) prop(tr("Artificial release"), trf("time delay, %s left", countdown(s.release_at, client_.clock.tick).c_str()), Tone::release);
        if (s.closed) prop(tr("Traffic"), tr("the track is closed for traffic"), Tone::blocked);
        if (s.blocked) prop(tr("Blocking"), tr("blocked: no route over it"), Tone::blocked);
        if (info.stretch != sg::StretchId::none) {
            const auto& stretch = in.at(info.stretch);
            const auto& t = st.stretches[ix(info.stretch)][info.stretch_track];
            prop(tr("Stretch"), trf("%s, track %s", stretch.name.c_str(), stretch.tracks[info.stretch_track].name.c_str()));
            const auto to = t.dir > 0 ? stretch.b : stretch.a;
            if (stretch.tracks[info.stretch_track].semi_automatic) {
                const auto view = line_block_view(t, stretch.a == station_ ? +1 : -1);
                prop(tr("Semi-automatic block"), view.word, view.tone);
                break;
            }
            prop(tr("Direction"), to == sg::StationId::none ? std::string(tr("to the line's end")) : trf("towards %s", in.at(to).name.c_str()));
            if (t.changing_until != 0) prop(tr("Change"), tr("the direction is changing"), Tone::warn);
            else if (t.asked != 0) prop(tr("Change"), tr("a change waits for consent"), Tone::warn);
        }
        break;
    }
    case diagram::PickKind::crossing: {
        const auto id = road_of(in, pick);
        const bool known = id != sg::RoadId::none && ix(id) < st.road_crossings.size();
        const auto told = console.state.crossings.find(std::atoi(pick.key.c_str()));
        const bool open = told == console.state.crossings.end(), closing = !open && told->second == diagram::CrossingState::closing;
        panel.title = known ? trf("Level crossing %s", in.at(id).name.c_str()) : std::string(tr("Level crossing"));
        panel.chip = open ? Chip{tr("open (a level crossing)"), Tone::neutral, ""}
                     : closing ? Chip{tr("closing (a level crossing)"), Tone::warn, ""}
                               : Chip{tr("closed (a level crossing)"), Tone::error, ""};
        if (!known) break;
        const auto& s = st.road_crossings[ix(id)];
        const bool field = in.at(id).station == sg::StationId::none;
        prop(tr("Closes"), field ? tr("by itself, as a train comes near") : tr("by a route with a train near, by the directive ЗП"));
        if (closing) prop(tr("Closed in"), countdown(s.closed_at, client_.clock.tick), Tone::warn);
        if (s.held) prop(tr("Directive"), tr("ЗП: closed until ОП"), Tone::error);
        if (auto routes = routes_over(id); !routes.empty()) prop(tr("Routes over it"), std::move(routes), Tone::route);
        break;
    }
    case diagram::PickKind::train: {
        // The train's card (the same one the graph shows beside the pointer), then every section under it.
        const auto it = std::find_if(st.trains.begin(), st.trains.end(), [&](const sg::TrainMark& t) { return t.number == pick.key; });
        auto card = train_card(client_, pick.key);
        panel.title = std::move(card.title);
        for (auto& [label, value] : card.rows) props.properties.push_back({std::move(label), std::move(value), Tone::normal});
        if (!card.schedule.empty()) {
            Block heading;
            heading.kind = "heading";
            heading.text = tr("Schedule (a train's card)");
            more.push_back(std::move(heading));
            Block schedule;
            schedule.kind = "schedule";
            for (auto& cells : card.schedule) {
                Row row;
                for (auto& text : cells) {
                    Item item;
                    item.text = std::move(text);
                    row.cells.push_back({std::move(item)});
                }
                schedule.rows.push_back(std::move(row));
            }
            more.push_back(std::move(schedule));
        }
        if (it == st.trains.end()) break;
        std::string where;
        for (const auto sec : it->sections) {
            if (!where.empty()) where += ", ";
            where += in.at(sec).name;
        }
        prop(tr("Sections"), std::move(where));
        break;
    }
    }
    panel.blocks.push_back(std::move(props));
    for (auto& b : more) panel.blocks.push_back(std::move(b));
    const auto list = view_only ? std::vector<Act>{} : acts(pick);
    if (!list.empty()) {
        Block heading;
        heading.kind = "heading";
        heading.text = pick.kind == diagram::PickKind::crossing ? std::string(tr("Commands for the level crossing")) : trf("Commands for %s", pick.key.c_str());
        panel.blocks.push_back(std::move(heading));
        Block buttons;
        buttons.kind = "buttons";
        buttons.per_row = 1;
        const bool dead = !commands() || !client_.link;
        // What cannot be done now is a line with its reason, not a button too narrow for it.
        std::vector<Block> unavailable;
        for (const auto& a : list) {
            if (a.separator) continue;
            if (a.disabled && !a.reason.empty() && !dead) {
                Block line;
                line.kind = "text";
                line.dim = true;
                line.text = trf("%s — %s", a.text.c_str(), a.reason.c_str());
                unavailable.push_back(std::move(line));
                continue;
            }
            Item it = button(a.text, a.action, a.responsible);
            it.disabled = a.disabled || dead;
            if (!dead && !pending_.action.empty() && pending_.action == a.action) {
                // Pressed once it chose the command: now it is the button that confirms it, and reads so.
                it.chosen = true;
                it.wrap = true;
                if (pending_.command) {
                    it.text = trf("Confirm: %s (or RMB on the diagram)", sg::describe(*pending_.command, in, st).c_str());
                    it.action = "desk.confirm";
                } else {
                    it.text = trf("%s — now LMB on the route's end on the diagram", a.text.c_str());
                }
            }
            buttons.items.push_back(std::move(it));
        }
        // Above the buttons: the window may be too short to show what is under them.
        if (const auto* held = waits_for_clock()) {
            Block line;
            line.kind = "text";
            line.tone = Tone::warn;
            line.text = trf("%s: the command is given, the time stands: it is done after «Продолжить»", held->text.c_str());
            panel.blocks.push_back(std::move(line));
        }
        if (!buttons.items.empty()) panel.blocks.push_back(std::move(buttons));
        if (!unavailable.empty()) {
            Block not_now;
            not_now.kind = "heading";
            not_now.text = tr("Not available now");
            panel.blocks.push_back(std::move(not_now));
            for (auto& line : unavailable) panel.blocks.push_back(std::move(line));
        }
        Block note;
        note.kind = "text";
        note.dim = true;
        note.text = dead ? tr("The station is not under your control: the commands are not available.")
                    : pick.kind == diagram::PickKind::crossing ? tr("ЗП is given at once; ОП is confirmed by a second press on it or by RMB on the diagram.")
                         : tr("A button chooses the command; the same button pressed again, or RMB on the diagram, confirms it.");
        panel.blocks.push_back(std::move(note));
    }
}

void Desk::build(const double time) {
    time_ = time;
    if (notice_ && notice_->until != 0.0 && time > notice_->until) notice_.reset();
    build_bar();
    build_state();
    build_hint();
    build_queue();
    build_journal();
    build_status();
    build_object();
    // The stretches' cells under the diagram.
    console.cells.clear();
    if (!client_.mirror.valid || hump_) return; // the hump's console has no stretches
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto& station = in.at(station_);
    const auto cells = [&](const sg::StretchId id, const bool right) {
        if (id == sg::StretchId::none) return;
        const auto& stretch = in.at(id);
        StretchCells c;
        const bool semi = std::any_of(stretch.tracks.begin(), stretch.tracks.end(), [](const sg::StretchTrack& t) { return t.semi_automatic; });
        const bool whole = std::all_of(stretch.tracks.begin(), stretch.tracks.end(), [](const sg::StretchTrack& t) { return t.semi_automatic; });
        c.title = semi ? whole ? trf("Stretch %s (semi-automatic block)", stretch.name.c_str()) : trf("Stretch %s", stretch.name.c_str())
                       : trf("Stretch %s (automatic block on each track)", stretch.name.c_str());
        c.right = right;
        c.buttons = !view_only;
        // The way to a works or a depot (StationCut::access) has no direction to change and no consent to give, so no
        // row (found 2026-12-29: Немцово's «Перегон Немцово — конец линии» listed «п/п Мебельный комбинат» and
        // «п/п ООО» as tracks III and IV): no arrows over it on the diagram, and no entry signal at either end. An
        // arrow whose track is not known may be this one's: then every track keeps its row.
        const bool arrows_known = std::none_of(stubs_.begin(), stubs_.end(), [](const Stub& s) { return s.stretch == sg::StretchId::none; });
        const auto access = [&](const std::size_t k) {
            if (!arrows_known || std::any_of(stubs_.begin(), stubs_.end(), [&](const Stub& s) { return s.stretch == id && s.track == k; })) return false;
            return std::none_of(in.signals.begin(), in.signals.end(), [&](const sg::Signal& s) {
                return s.kind == sg::SignalKind::entry && s.behind != sg::SectionId::none && in.at(s.behind).stretch == id && in.at(s.behind).stretch_track == k;
            });
        };
        for (std::size_t k = stretch.tracks.size(); k-- > 0;) {
            if (access(k)) continue;
            const auto& t = st.stretches[ix(id)][k];
            StretchTrack row;
            row.track = trf("track %s", stretch.tracks[k].name.c_str());
            row.busy = std::any_of(stretch.tracks[k].sections.begin(), stretch.tracks[k].sections.end(),
                                   [&](const sg::SectionId s) { return st.sections[ix(s)].occupancy != sg::Occupancy::free; });
            const auto arrow = std::find_if(stubs_.begin(), stubs_.end(), [&](const Stub& s) { return s.stretch == id && s.track == k; });
            row.dir = t.dir * (arrow != stubs_.end() ? arrow->odd : +1); // as the arrow over the track
            const auto sender = t.dir > 0 ? stretch.a : stretch.b;
            row.receiving = sender != station_;
            if (t.changing_until != 0) row.pending = "changing";
            else if (t.asked != 0) row.pending = sender == station_ ? "consent" : "wait";
            const std::string ids = std::to_string(ix(id)) + ":" + std::to_string(k);
            row.change_action = "desk.dir:" + ids;
            row.consent_action = "desk.consent:" + ids + ":1";
            row.can_change = !view_only && row.receiving && row.pending.empty();
            row.can_consent = !view_only && row.pending == "consent";
            if (pending_.command) {
                const auto* change = std::get_if<sg::ChangeDirection>(&*pending_.command);
                const auto* consent = std::get_if<sg::GiveConsent>(&*pending_.command);
                row.confirm_change = change && change->stretch == id && change->track == k;
                row.confirm_consent = consent && consent->on && consent->stretch == id && consent->track == k;
                if (row.confirm_change) row.change_action = "desk.confirm";
                if (row.confirm_consent) row.consent_action = "desk.confirm";
            }
            if (stretch.tracks[k].semi_automatic) {
                const auto view = line_block_view(t, stretch.a == station_ ? +1 : -1);
                row.semi = true;
                row.idle = view.idle;
                row.receiving = view.receiving;
                row.busy = row.busy || view.closed;
                row.pending = view.ours ? "consent" : view.waits ? "wait" : "";
                row.word = view.word;
                row.word_tone = view.tone;
                const auto* sent = pending_.command ? std::get_if<sg::SendBlockSignal>(&*pending_.command) : nullptr;
                if (sent && (sent->stretch != id || sent->track != k)) sent = nullptr;
                const auto lay = [&](const LineBlockView::Button& b, std::string& text, std::string& action, bool& can, bool& confirm) {
                    text = b.text;
                    can = b.can;
                    confirm = sent && sent->signal == b.signal;
                    action = confirm ? "desk.confirm" : "desk.lineblock:" + ids + ":" + block_signal_word(b.signal);
                };
                lay(view.first, row.first, row.change_action, row.can_change, row.confirm_change);
                lay(view.second, row.second, row.consent_action, row.can_consent, row.confirm_consent);
                if (view.artificial) {
                    StretchKey none;
                    none.text = trf("track %s: no train has arrived", stretch.tracks[k].name.c_str());
                    none.button = tr("Artificial arrival…");
                    none.action = "desk.lineblock:" + ids + ":artificial_arrival";
                    c.keys.push_back(std::move(none));
                }
            }
            c.tracks.push_back(std::move(row));
            // The track's key-staff, where a move out past this station's entry signal of the track needs one.
            sg::SignalId entry = sg::SignalId::none;
            for (std::size_t i = 0; i < in.signals.size() && entry == sg::SignalId::none; ++i) {
                const auto& signal = in.signals[i];
                if (signal.station != station_ || signal.kind != sg::SignalKind::entry || signal.behind == sg::SectionId::none) continue;
                const auto& past = in.at(signal.behind);
                if (past.stretch == id && past.stretch_track == k) entry = static_cast<sg::SignalId>(i);
            }
            const sg::RouteInstance* held = nullptr; // a key-staff of this track that is out, ours or the neighbour's
            for (const auto& inst : st.routes) {
                const auto& way = in.at(inst.route);
                if (!way.beyond_entry || inst.consent_wanted || inst.phase == sg::Phase::waiting || way.end_signal == sg::SignalId::none) continue;
                const auto behind = in.at(way.end_signal).behind;
                if (behind == sg::SectionId::none || in.at(behind).stretch != id || in.at(behind).stretch_track != k) continue;
                if (sg::beyond_kind(in, st, way.end_signal) == sg::BeyondKind::staff) held = &inst;
            }
            const auto& track_name = stretch.tracks[k].name;
            if (held) {
                const auto& way = in.at(held->route);
                StretchKey staff;
                staff.out = true;
                const auto at = client_.time_text(held->permitted_at).substr(0, 5);
                if (way.station == station_) {
                    staff.text = trf("key-staff of track %s: withdrawn %s, with the driver of the move from %s", track_name.c_str(), at.c_str(), in.at(way.start).name.c_str());
                    staff.button = tr("Put the key-staff back");
                    staff.action = "desk.beyond.cancel:" + key(in.at(way.end_signal).name);
                } else {
                    staff.text = trf("key-staff of track %s: withdrawn %s at %s", track_name.c_str(), at.c_str(), in.at(way.station).name.c_str());
                }
                if (view_only) staff.button.clear();
                c.keys.push_back(std::move(staff));
            } else if (entry != sg::SignalId::none && sg::beyond_kind(in, st, entry) == sg::BeyondKind::staff) {
                StretchKey staff;
                staff.text = trf("key-staff of track %s: in its instrument", track_name.c_str());
                staff.button = tr("Withdraw the key-staff…");
                staff.action = "desk.directive:10";
                if (view_only) staff.button.clear();
                c.keys.push_back(std::move(staff));
            }
        }
        if (!c.tracks.empty()) console.cells.push_back(std::move(c));
    };
    // Each at its own side of the diagram: where that lies turned about to the line, the stretch towards the even
    // end is the right one. Both at one side (Березовский's): as the line has them.
    const auto side_of = [&](const sg::StretchId id) {
        int sum = 0;
        if (id != sg::StretchId::none)
            for (const auto& s : stubs_) sum += s.stretch == id ? s.out : 0;
        return sum;
    };
    const int left = side_of(station.left), right = side_of(station.right);
    const bool turned = left >= 0 && right <= 0 && left != right;
    cells(turned ? station.right : station.left, false);
    cells(turned ? station.left : station.right, true);
    // A junction station's others (Pavlovsk's Данилово: Новоданилово, Краснодарская and Павловск-III).
    for (const auto id : in.stretches_of(station_))
        if (id != station.left && id != station.right) cells(id, side_of(id) > 0);
}

// ------------------------------------------------------------ the windows

void Desk::confirm_window() {
    if (!confirm_.open) return;
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto& settings = client_.hello().settings;
    // A responsible command's window is modal: the console behind it is darkened and takes no clicks (sheet 07).
    dim_behind(0.6f);
    ImGui::SetNextWindowPos({work_pos().x + work_size().x * 0.5f, work_pos().y + work_size().y * 0.42f},
                            confirm_.appearing ? ImGuiCond_Always : ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({640.0f, 0.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(1.0f);
    if (confirm_.appearing) ImGui::SetNextWindowFocus();
    confirm_.appearing = false;
    bool open = true;
    const std::string name = trf("Responsible command: %s", confirm_.what.c_str()) + "###responsible_confirm";
    if (begin_floating(name.c_str(), &open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
        Context context;
        if (confirm_.changed) {
            std::vector<Block> banner(1);
            banner[0].kind = "banner";
            banner[0].tone = Tone::error;
            banner[0].lead = tr("The state has changed: confirm again.");
            banner[0].text = tr("The earlier check does not hold any more; the counter is not touched.");
            draw_blocks(banner, context);
        }
        ImGui::SeparatorText(tr("What will happen"));
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& r : confirm_.effects) ImGui::TextUnformatted(sg::describe(r, in, &st).c_str());
        if (confirm_.effects.empty()) ImGui::TextUnformatted(confirm_.what.c_str());
        ImGui::PopTextWrapPos();

        ImGui::SeparatorText(tr("Reason"));
        std::vector<const char*> reasons;
        std::visit(overloaded{[&](const sg::ArtificialRelease&) { reasons = {tr("a lost shunt"), tr("a false occupancy"), tr("after a route's cancel")}; },
                              [&](const sg::ThrowSwitch&) { reasons = {tr("a false occupancy of the switch section")}; },
                              [&](const sg::Invitation&) { reasons = {tr("the signal's fault"), tr("a false occupancy of a section"), tr("a switch's fault")}; },
                              [&](const sg::CloseTrack&) { reasons = {tr("the works are finished")}; },
                              [&](const sg::SendBlockSignal&) {
                                  reasons = {tr("the departure was cancelled"), tr("the train has come back to the station it left"), tr("a false occupancy")};
                              },
                              [&](const sg::ShuntBeyond&) {
                                  reasons = {tr("the consist does not fit before the entry signal"), tr("a move to another yard over the stretch's track"),
                                             tr("a siding on the stretch")};
                              },
                              [](const auto&) {}},
                   confirm_.body);
        reasons.push_back(tr("another (in words)"));
        confirm_.reason = std::clamp(confirm_.reason, 0, static_cast<int>(reasons.size()) - 1);
        ImGui::SetNextItemWidth(300.0f);
        if (ImGui::BeginCombo("##reason", reasons[static_cast<std::size_t>(confirm_.reason)])) {
            for (int i = 0; i < static_cast<int>(reasons.size()); ++i)
                if (ImGui::Selectable(reasons[static_cast<std::size_t>(i)], i == confirm_.reason)) confirm_.reason = i;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(tr("Reason (required)"));
        const bool other = confirm_.reason == static_cast<int>(reasons.size()) - 1;
        if (other) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##other", tr("the reason in your words"), confirm_.other, sizeof confirm_.other);
        }

        ImGui::SeparatorText(tr("Counter"));
        const int count = static_cast<int>(st.responsible_count(station_));
        ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(Tone::warn));
        ImGui::TextUnformatted(trf("Responsible commands at the station: %d → %d", count, count + 1).c_str());
        ImGui::PopStyleColor();
        ui::wrapped_hint(tr("It grows after «Подтвердить»; the messages window keeps the command with its reason."));

        ImGui::Spacing();
        const auto deadline = confirm_.asked + settings.confirm;
        const bool expired = client_.clock.tick >= deadline;
        ui::wrapped_hint(expired ? tr("The check has run out: «Подтвердить» asks the server to check again.")
                                 : trf("Checked by the server at %s · valid for %s more", client_.time_text(confirm_.asked).c_str(),
                                       countdown(deadline, client_.clock.tick).c_str())
                                       .c_str());
        ImGui::Separator();
        const std::string reason = other ? std::string(confirm_.other) : std::string(reasons[static_cast<std::size_t>(confirm_.reason)]);
        const bool can = !reason.empty() && client_.link;
        ImGui::BeginDisabled(!can);
        const ImU32 base = diagram::colour("error");
        const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
        ImGui::PushStyleColor(ImGuiCol_Button, diagram::mix(base, window, 0.3f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, diagram::mix(base, window, 0.15f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, base);
        const char* label = confirm_.changed ? tr("Confirm again") : tr("Confirm");
        if (ImGui::Button(label, {160.0f, 0.0f}) || (scripted_confirm_ && can)) send(confirm_.body, reason, confirm_.token);
        scripted_confirm_ = false;
        ImGui::PopStyleColor(3);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel"), {120.0f, 0.0f})) open = false;
        if (!can && client_.link) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("write the reason first"));
        }
    }
    ImGui::End();
    if (!open) {
        confirm_.open = false;
        if (directive_ == Directive::invitation && !hold_) directive_ = usual();
    }
}

void Desk::menu_popup(const Fonts& fonts) {
    if (menu_open_) {
        ImGui::OpenPopup("##desk_menu");
        menu_open_ = false;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {4.0f, 4.0f});
    if (ImGui::BeginPopup("##desk_menu")) {
        if (!menu_for_) {
            ImGui::CloseCurrentPopup();
        } else {
            Menu menu;
            const char* kinds[] = {tr("Signal"), tr("Points (an object)"), tr("Section"), tr("Train"), tr("Variant button"), tr("Level crossing")};
            const auto road = road_of(client_.infra(), *menu_for_);
            const auto name = menu_for_->kind != diagram::PickKind::crossing ? menu_for_->key : road == sg::RoadId::none ? std::string() : client_.infra().at(road).name;
            menu.title = trf("%s %s", kinds[static_cast<int>(menu_for_->kind)], name.c_str());
            const bool dead = !commands() || !client_.link;
            if (dead) menu.title += std::string(" · ") + tr("not under your control");
            for (const auto& a : acts(*menu_for_)) {
                MenuItem item;
                item.separator = a.separator;
                item.text = a.text;
                item.action = a.action;
                item.disabled = a.disabled || dead;
                item.reason = a.reason;
                item.responsible = a.responsible;
                menu.items.push_back(std::move(item));
            }
            if (menu.items.empty()) {
                MenuItem item;
                item.text = tr("no commands for it");
                item.disabled = true;
                menu.items.push_back(std::move(item));
            }
            Context context;
            context.fonts = &fonts;
            if (draw_menu(menu, context)) {
                for (const auto& action : context.actions) act(action);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void Desk::perform(const std::string& action) {
    const auto pick_from = [](const std::string& text) -> std::optional<diagram::Pick> {
        const auto colon = text.find(':');
        if (colon == std::string::npos) return std::nullopt;
        const std::string kind = text.substr(0, colon);
        diagram::Pick pick;
        if (kind == "signal") pick.kind = diagram::PickKind::signal;
        else if (kind == "switch") pick.kind = diagram::PickKind::switch_;
        else if (kind == "section") pick.kind = diagram::PickKind::section;
        else if (kind == "train") pick.kind = diagram::PickKind::train;
        else if (kind == "variant") pick.kind = diagram::PickKind::variant;
        else if (kind == "crossing") pick.kind = diagram::PickKind::crossing;
        else return std::nullopt;
        pick.key = text.substr(colon + 1);
        return pick;
    };
    if (action == "desk.confirm") {
        if (pending_.command) confirm();
        else if (hold_) hold_->pressed = scripted_hold_ = true;
    } else if (action == "desk.responsible") {
        scripted_confirm_ = confirm_.open; // «Подтвердить» of the responsible command's window, with the reason chosen there
    } else if (action == "desk.release_button") {
        if (hold_) hold_->pressed = false;
        scripted_hold_ = false;
    } else if (action.starts_with("desk.click:")) {
        if (const auto pick = pick_from(action.substr(11))) click(*pick);
    } else if (action.starts_with("desk.codes:")) {
        console.codes_shown = action.substr(11) != "off";
    } else if (action.starts_with("desk.menu:")) {
        if (const auto pick = pick_from(action.substr(10))) {
            selected_ = *pick;
            menu_for_ = *pick;
            menu_open_ = true;
        }
    } else if (action.starts_with("desk.directive:")) {
        const int n = std::atoi(action.c_str() + 15);
        const bool known = (n >= 0 && n <= static_cast<int>(Directive::auto_working)) || n == static_cast<int>(Directive::beyond_entry);
        if (known && commands() && client_.link) set_directive(static_cast<Directive>(n));
    } else {
        act(action);
    }
}

void Desk::look(const Fonts& fonts, const double time, const bool still) {
    build(time);
    console.actions.clear();
    station_diagram(console, fonts, time, still);
    if (console.interaction.clicked && console.interaction.clicked->kind != diagram::PickKind::variant) selected_ = *console.interaction.clicked;
}

void Desk::look_object(const Fonts& fonts, const double time, const bool still) {
    build_object();
    object_panel(console, fonts, time, still);
}

void Desk::draw(const Fonts& fonts, const double time, const bool bar) {
    build(time);
    console.actions.clear();
    const Directive before = directive_;
    if (bar) {
        command_bar(console, fonts);
        // A command of the bar clicked: the directive (the bar marks it chosen).
        for (std::size_t i = 0; i < console.commands.size() && i < bar_.size(); ++i)
            if (console.commands[i].chosen && bar_[i] != before && commands() && client_.link) set_directive(bar_[i]);
    }
    console.right_confirms = pending_.command || hold_;
    station_window(console, fonts, time, false);
    object_window(console, fonts, time, false);
    const int row_before = console.queue_selected;
    console.queue_pending = 0;
    if (pending_.command && console.queue_selected >= 0 && console.queue_selected < static_cast<int>(queue_ids_.size())) {
        const auto chosen = queue_ids_[static_cast<std::size_t>(console.queue_selected)];
        if (const auto* c = std::get_if<sg::CancelRoute>(&*pending_.command); c && c->instance == chosen) console.queue_pending = 1;
        else if (const auto* a = std::get_if<sg::SetAutoWorking>(&*pending_.command); a && a->instance == chosen) console.queue_pending = 2;
    }
    queue_window(console);
    if (console.queue_selected != row_before && console.queue_selected >= 0 && console.queue_selected < static_cast<int>(queue_ids_.size()))
        queue_selected_ = queue_ids_[static_cast<std::size_t>(console.queue_selected)];
    journal_window(console);

    const auto actions = console.actions;
    for (const auto& action : actions) act(action);

    // The mouse on the diagram.
    const auto& in = console.interaction;
    if (in.clicked) click(*in.clicked);
    else if (console.ground_clicked) selected_.reset(); // a command begun stays: Esc drops it
    if (in.middle_clicked && in.middle_clicked->kind != diagram::PickKind::variant) {
        selected_ = *in.middle_clicked;
        menu_for_ = *in.middle_clicked;
        menu_open_ = true;
    }
    const bool on_diagram = console.diagram_hovered;
    if (on_diagram && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        if (pending_.command) confirm();
        else if (hold_) hold_->pressed = true;
    }
    if (!hold_) scripted_hold_ = false;
    if (hold_ && hold_->pressed && !scripted_hold_ && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) hold_->pressed = false;

    const auto& io = ImGui::GetIO();
    if (!io.WantTextInput) {
        if (key_pressed(ImGuiKey_Escape)) {
            if (confirm_.open) confirm_.open = false;
            drop();
        }
        if (bar && commands() && client_.link) {
            const std::pair<ImGuiKey, Directive> keys[] = {{ImGuiKey_F1, Directive::train_route}, {ImGuiKey_F2, Directive::shunting_route},
                                                           {ImGuiKey_F3, Directive::cancel},      {ImGuiKey_F5, Directive::switches},
                                                           {ImGuiKey_F7, Directive::close_track}, {ImGuiKey_F8, Directive::direction},
                                                           {ImGuiKey_F9, Directive::auto_working}};
            for (const auto& [k, d] : keys)
                if (key_pressed(k) && std::find(bar_.begin(), bar_.end(), d) != bar_.end()) set_directive(d);
        }
    }
    menu_popup(fonts);
    confirm_window();
}

} // namespace openrts::dispatch
