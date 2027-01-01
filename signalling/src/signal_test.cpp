// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A test made of a case (include/openrts/signalling/signal_test.hpp).

#include <openrts/signalling/signal_test.hpp>

#include "model.hpp"

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <optional>
#include <variant>

namespace openrts::signalling {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

template <class... Ts> struct overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts> overloaded(Ts...) -> overloaded<Ts...>;

constexpr std::uint32_t gone = 0xFFFFFFFFu;

// --- The piece of the line

// By an object's number in the whole line: its number in the piece, or gone.
struct Places {
    std::vector<std::uint32_t> nodes, edges, sections, switches, signals, routes, stations, stretches, roads, bans;
};

template <class Id> [[nodiscard]] Id moved(const std::vector<std::uint32_t>& to, const Id id) {
    if (id == Id::none || ix(id) >= to.size() || to[ix(id)] == gone) return Id::none;
    return static_cast<Id>(to[ix(id)]);
}
[[nodiscard]] std::uint32_t moved_number(const std::vector<std::uint32_t>& to, const std::uint32_t n) {
    return n == no_edge || n >= to.size() ? no_edge : to[n]; // gone is no_edge
}
template <class Id> [[nodiscard]] std::vector<Id> moved_all(const std::vector<std::uint32_t>& to, const std::vector<Id>& ids) {
    std::vector<Id> out;
    for (const auto id : ids)
        if (const auto there = moved(to, id); there != Id::none) out.push_back(there);
    return out;
}
[[nodiscard]] std::vector<std::uint32_t> numbered(const std::vector<char>& kept) {
    std::vector<std::uint32_t> to(kept.size(), gone);
    std::uint32_t next = 0;
    for (std::size_t i = 0; i < kept.size(); ++i)
        if (kept[i]) to[i] = next++;
    return to;
}
template <class T> [[nodiscard]] std::vector<T> only(const std::vector<T>& all, const std::vector<std::uint32_t>& to) {
    std::vector<T> out;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (to[i] != gone) out.push_back(all[i]);
    return out;
}

struct Piece {
    std::shared_ptr<Infrastructure> infra;
    Places places;
    bool widest = false; // a wider one is the same: all that hangs together with it is there
};

[[nodiscard]] Piece cut(const Infrastructure& in, const SignalId signal, const int reach) {
    // The line's pieces: a station, a stretch, a section that is neither's (the tracks of a works).
    const std::size_t stations = in.stations.size(), stretches = in.stretches.size();
    const auto unit_of = [&](const SectionId id) -> std::size_t {
        const auto& s = in.at(id);
        if (s.stretch != StretchId::none) return stations + ix(s.stretch);
        if (s.station != StationId::none) return ix(s.station);
        return stations + stretches + ix(id);
    };
    const auto unit_of_signal = [&](const Signal& s) -> std::optional<std::size_t> {
        if (s.kind == SignalKind::block && s.stretch != StretchId::none) return stations + ix(s.stretch);
        if (s.station != StationId::none) return ix(s.station);
        if (s.stretch != StretchId::none) return stations + ix(s.stretch);
        if (const auto by = s.ahead != SectionId::none ? s.ahead : s.behind; by != SectionId::none) return unit_of(by);
        return std::nullopt;
    };
    std::vector<char> unit(stations + stretches + in.sections.size(), 0);
    if (const auto of = unit_of_signal(in.at(signal))) unit[*of] = 1;
    bool more = true;
    for (int step = 0; step < reach && more; ++step) {
        auto next = unit;
        more = false;
        for (const auto& n : in.nodes) {
            std::array<std::size_t, 4> here{};
            std::size_t count = 0;
            bool touched = false;
            for (const auto e : {n.odd[0], n.odd[1], n.even[0], n.even[1]}) {
                if (e == no_edge || in.edges[e].section == SectionId::none) continue;
                here[count++] = unit_of(in.edges[e].section);
                touched = touched || unit[here[count - 1]];
            }
            if (!touched) continue;
            for (std::size_t i = 0; i < count; ++i)
                if (!next[here[i]]) next[here[i]] = 1, more = true;
        }
        unit = std::move(next);
    }

    Piece piece;
    piece.widest = !more;
    auto& to = piece.places;
    std::vector<char> kept(in.sections.size(), 0);
    for (std::size_t i = 0; i < in.sections.size(); ++i) kept[i] = unit[unit_of(static_cast<SectionId>(i))];
    to.sections = numbered(kept);
    kept.assign(in.edges.size(), 0);
    std::vector<char> nodes(in.nodes.size(), 0);
    for (std::size_t i = 0; i < in.edges.size(); ++i) {
        const auto& e = in.edges[i];
        if (e.section == SectionId::none || to.sections[ix(e.section)] == gone) continue;
        kept[i] = 1;
        nodes[e.a] = nodes[e.b] = 1;
    }
    for (std::size_t i = 0; i < in.edges.size(); ++i) // a piece of track of no section: with what it lies beside
        if (const auto& e = in.edges[i]; e.section == SectionId::none && nodes[e.a] && nodes[e.b]) kept[i] = 1;
    to.edges = numbered(kept);
    to.nodes = numbered(nodes);
    kept.assign(in.switches.size(), 0);
    for (std::size_t i = 0; i < in.switches.size(); ++i) {
        const auto& w = in.switches[i];
        const auto stays = [&](const std::uint32_t edge) { return edge == no_edge || to.edges[edge] != gone; };
        kept[i] = to.nodes[w.node] != gone && (w.section == SectionId::none || to.sections[ix(w.section)] != gone) && stays(w.stem) && stays(w.plus) && stays(w.minus);
    }
    to.switches = numbered(kept);
    kept.assign(in.signals.size(), 0);
    for (std::size_t i = 0; i < in.signals.size(); ++i) {
        const auto of = unit_of_signal(in.signals[i]);
        kept[i] = to.nodes[in.signals[i].node] != gone && of && unit[*of];
    }
    to.signals = numbered(kept);
    kept.assign(stretches, 0);
    for (std::size_t i = 0; i < stretches; ++i) kept[i] = unit[stations + i];
    to.stretches = numbered(kept);
    kept.assign(stations, 0);
    const auto named = [&](const StationId id) {
        if (id != StationId::none) kept[ix(id)] = 1;
    };
    for (std::size_t i = 0; i < stations; ++i)
        if (unit[i]) kept[i] = 1;
    for (std::size_t i = 0; i < stretches; ++i)
        if (to.stretches[i] != gone) named(in.stretches[i].a), named(in.stretches[i].b);
    for (std::size_t i = 0; i < in.sections.size(); ++i)
        if (to.sections[i] != gone) named(in.sections[i].station);
    to.stations = numbered(kept);
    kept.assign(in.road_crossings.size(), 0);
    for (std::size_t i = 0; i < in.road_crossings.size(); ++i) {
        const auto& road = in.road_crossings[i];
        kept[i] = std::any_of(road.places.begin(), road.places.end(), [&](const RoadCrossing::Place& p) { return moved_number(to.edges, p.edge) != no_edge; }) ||
                  (road.places.empty() && road.station != StationId::none && unit[ix(road.station)]);
    }
    to.roads = numbered(kept);
    kept.assign(in.routes.size(), 0);
    for (std::size_t i = 0; i < in.routes.size(); ++i) {
        const auto& r = in.routes[i];
        const auto there = [&](const SectionId id) { return id == SectionId::none || to.sections[ix(id)] != gone; };
        kept[i] = unit[ix(r.station)] && moved(to.signals, r.start) != SignalId::none && there(r.destination) && there(r.beyond) &&
                  (r.stretch == StretchId::none || to.stretches[ix(r.stretch)] != gone) && std::all_of(r.sections.begin(), r.sections.end(), there) &&
                  std::all_of(r.path.begin(), r.path.end(), [&](const std::uint32_t e) { return to.edges[e] != gone; }) &&
                  std::all_of(r.switches.begin(), r.switches.end(), [&](const SwitchSetting& w) { return to.switches[ix(w.sw)] != gone; });
    }
    to.routes = numbered(kept);

    piece.infra = std::make_shared<Infrastructure>();
    auto& out = *piece.infra;
    out.nodes = only(in.nodes, to.nodes);
    for (auto& n : out.nodes) {
        const bool turned = n.turns;
        n.station = moved(to.stations, n.station);
        n.sw = moved(to.switches, n.sw);
        for (auto* side : {n.odd, n.even}) {
            side[0] = moved_number(to.edges, side[0]);
            side[1] = moved_number(to.edges, side[1]);
            if (side[0] == no_edge) std::swap(side[0], side[1]);
        }
        // What is left of a switch at the piece's edge is not the point where the direction turns (Node::turns).
        if (!turned && n.sw == SwitchId::none) {
            if (n.even[0] == no_edge) n.odd[1] = no_edge;
            if (n.odd[0] == no_edge) n.even[1] = no_edge;
        }
    }
    out.edges = only(in.edges, to.edges);
    for (auto& e : out.edges) {
        e.a = to.nodes[e.a];
        e.b = to.nodes[e.b];
        e.section = moved(to.sections, e.section);
    }
    out.sections = only(in.sections, to.sections);
    for (auto& s : out.sections) {
        std::vector<std::uint32_t> edges;
        for (const auto e : s.edges)
            if (to.edges[e] != gone) edges.push_back(to.edges[e]);
        s.edges = std::move(edges);
        s.switches = moved_all(to.switches, s.switches);
        s.station = moved(to.stations, s.station);
        s.stretch = moved(to.stretches, s.stretch);
    }
    out.switches = only(in.switches, to.switches);
    for (auto& w : out.switches) {
        w.node = to.nodes[w.node];
        w.stem = moved_number(to.edges, w.stem);
        w.plus = moved_number(to.edges, w.plus);
        w.minus = moved_number(to.edges, w.minus);
        w.section = moved(to.sections, w.section);
        w.pair = moved(to.switches, w.pair);
        w.station = moved(to.stations, w.station);
    }
    out.signals = only(in.signals, to.signals);
    for (auto& s : out.signals) {
        s.node = to.nodes[s.node];
        s.station = moved(to.stations, s.station);
        s.stretch = moved(to.stretches, s.stretch);
        s.ahead = moved(to.sections, s.ahead);
        s.behind = moved(to.sections, s.behind);
        std::vector<SectionId> approach; // the nearest first: up to the piece's edge
        for (const auto id : s.approach) {
            const auto there = moved(to.sections, id);
            if (there == SectionId::none) break;
            approach.push_back(there);
        }
        s.approach = std::move(approach);
        s.next = moved(to.signals, s.next);
    }
    out.stretches = only(in.stretches, to.stretches);
    for (auto& s : out.stretches) {
        s.a = moved(to.stations, s.a);
        s.b = moved(to.stations, s.b);
        for (auto& t : s.tracks) {
            t.sections = moved_all(to.sections, t.sections);
            t.signals = moved_all(to.signals, t.signals);
        }
    }
    out.stations = only(in.stations, to.stations);
    for (auto& s : out.stations) {
        s.sections = moved_all(to.sections, s.sections);
        s.switches = moved_all(to.switches, s.switches);
        s.signals = moved_all(to.signals, s.signals);
        s.routes = moved_all(to.routes, s.routes);
        s.left = moved(to.stretches, s.left);
        s.right = moved(to.stretches, s.right);
        std::vector<Track> tracks;
        for (const auto& t : s.tracks)
            if (const auto id = moved(to.sections, t.section); id != SectionId::none) tracks.push_back({t.number, id});
        s.tracks = std::move(tracks);
    }
    out.routes = only(in.routes, to.routes);
    for (auto& r : out.routes) {
        r.name = found_name(in, r);
        r.station = moved(to.stations, r.station);
        r.start = moved(to.signals, r.start);
        r.end_signal = moved(to.signals, r.end_signal);
        r.next_signal = moved(to.signals, r.next_signal);
        r.sections = moved_all(to.sections, r.sections);
        for (auto& w : r.switches) w.sw = moved(to.switches, w.sw);
        for (auto& e : r.path) e = to.edges[e];
        r.destination = moved(to.sections, r.destination);
        r.beyond = moved(to.sections, r.beyond);
        r.stretch = moved(to.stretches, r.stretch);
    }
    for (const auto& c : in.crossings) {
        Crossing there;
        for (std::size_t k = 0; k < 2; ++k)
            for (const auto e : c.sides[k])
                if (to.edges[e] != gone) there.sides[k].push_back(to.edges[e]);
        if (!there.sides[0].empty() && !there.sides[1].empty()) out.crossings.push_back(std::move(there));
    }
    for (const auto& d : in.three_yellows)
        if (const DividedReception there{moved(to.signals, d.signal), moved(to.sections, d.part)}; there.signal != SignalId::none && there.part != SectionId::none)
            out.three_yellows.push_back(there);
    out.through = moved_all(to.signals, in.through);
    out.four_aspect = moved_all(to.signals, in.four_aspect);
    for (auto j : in.tight) {
        j.sw = moved(to.switches, j.sw);
        j.section = moved(to.sections, j.section);
        j.edge = moved_number(to.edges, j.edge);
        if (j.sw != SwitchId::none && j.section != SectionId::none && j.edge != no_edge) out.tight.push_back(j);
    }
    for (const auto& t : in.open_tracks)
        if (const auto id = moved(to.sections, t.track); id != SectionId::none) out.open_tracks.push_back({id, t.dir});
    // The author's rules of what is there; a ban goes with any object of its own that does not.
    const auto when_there = [&](AuthorRules::When& w) {
        using What = AuthorRules::When::What;
        w.section = moved(to.sections, w.section);
        w.sw = moved(to.switches, w.sw);
        w.route = moved(to.routes, w.route);
        w.stretch = moved(to.stretches, w.stretch);
        return w.what == What::occupied ? w.section != SectionId::none : w.what == What::position ? w.sw != SwitchId::none : w.what == What::route_set ? w.route != RouteId::none : w.stretch != StretchId::none;
    };
    AuthorRules rules;
    for (auto of : in.author.routes) {
        if ((of.route = moved(to.routes, of.route)) == RouteId::none) continue;
        std::vector<SwitchSetting> add;
        for (auto w : of.add)
            if ((w.sw = moved(to.switches, w.sw)) != SwitchId::none) add.push_back(w);
        of.add = std::move(add);
        of.remove = moved_all(to.switches, of.remove);
        rules.routes.push_back(std::move(of));
    }
    for (auto of : in.author.tracks)
        if ((of.section = moved(to.sections, of.section)) != SectionId::none) rules.tracks.push_back(of);
    to.bans.assign(in.author.bans.size(), gone);
    for (std::size_t i = 0; i < in.author.bans.size(); ++i) {
        auto ban = in.author.bans[i];
        const bool of_one = ban.route != RouteId::none;
        ban.signal = moved(to.signals, ban.signal);
        ban.route = moved(to.routes, ban.route);
        if (ban.signal == SignalId::none || (of_one && ban.route == RouteId::none) || !std::all_of(ban.when.begin(), ban.when.end(), when_there)) continue;
        to.bans[i] = static_cast<std::uint32_t>(rules.bans.size());
        rules.bans.push_back(std::move(ban));
    }
    out.road_crossings = only(in.road_crossings, to.roads);
    for (auto& road : out.road_crossings) {
        road.station = moved(to.stations, road.station);
        std::vector<RoadCrossing::Place> places;
        for (const auto& p : road.places)
            if (const auto e = moved_number(to.edges, p.edge); e != no_edge) places.push_back({e, p.at_mm});
        road.places = std::move(places);
    }
    out.finish();
    if (!rules.empty()) out.set_author(std::move(rules));
    std::vector<GroupSignal> groups;
    for (const auto& g : in.groups) {
        GroupSignal there{moved(to.signals, g.signal), {}};
        for (const auto& w : g.ways) {
            if (moved(to.sections, w.track) == SectionId::none || !std::all_of(w.path.begin(), w.path.end(), [&](const std::uint32_t e) { return to.edges[e] != gone; }) ||
                !std::all_of(w.switches.begin(), w.switches.end(), [&](const SwitchSetting& s) { return to.switches[ix(s.sw)] != gone; }))
                continue;
            GroupSignal::Way way{.track = moved(to.sections, w.track), .dir = w.dir, .sections = moved_all(to.sections, w.sections), .switches = w.switches, .path = w.path, .train = w.train, .shunting = w.shunting};
            for (auto& s : way.switches) s.sw = moved(to.switches, s.sw);
            for (auto& e : way.path) e = to.edges[e];
            there.ways.push_back(std::move(way));
        }
        if (there.signal != SignalId::none && !there.ways.empty()) groups.push_back(std::move(there));
    }
    if (!groups.empty()) out.set_groups(std::move(groups));
    return piece;
}

// --- What there is of the state, and what comes to it

[[nodiscard]] ObjectRef moved(const Places& to, ObjectRef r) {
    const auto by = [&](const std::vector<std::uint32_t>& list) {
        if (r.id >= list.size() || list[r.id] == gone) r = {};
        else r.id = list[r.id];
    };
    switch (r.kind) {
    case ObjectRef::section: by(to.sections); break;
    case ObjectRef::sw: by(to.switches); break;
    case ObjectRef::signal: by(to.signals); break;
    case ObjectRef::route: by(to.routes); break;
    case ObjectRef::station: by(to.stations); break;
    case ObjectRef::stretch: by(to.stretches); break;
    case ObjectRef::road: by(to.roads); break;
    case ObjectRef::ban: by(to.bans); break;
    default: break;
    }
    return r;
}

[[nodiscard]] WorldCopy cut(const WorldCopy& whole, const Piece& piece) {
    const auto& to = piece.places;
    WorldCopy out;
    out.settings = whole.settings;
    out.rng = whole.rng;
    out.next_instance = whole.next_instance;
    const auto& from = whole.st;
    auto& st = out.st;
    st = initial_state(*piece.infra);
    st.epoch = from.epoch;
    st.tick = from.tick;
    st.professional = from.professional;
    const auto take = [](const auto& all, auto& kept, const std::vector<std::uint32_t>& places) {
        for (std::size_t i = 0; i < all.size() && i < places.size(); ++i)
            if (places[i] != gone && places[i] < kept.size()) kept[places[i]] = all[i];
    };
    take(from.sections, st.sections, to.sections);
    take(from.switches, st.switches, to.switches);
    take(from.signals, st.signals, to.signals);
    take(from.stretches, st.stretches, to.stretches);
    take(from.stations, st.stations, to.stations);
    if (from.road_crossings.empty()) st.road_crossings.clear();
    else take(from.road_crossings, st.road_crossings, to.roads);
    for (const auto& inst : from.routes) {
        const auto route = moved(to.routes, inst.route);
        if (route == RouteId::none) continue;
        auto& there = st.routes.emplace_back(inst);
        there.route = route;
        there.from = moved(to.sections, there.from);
        if (there.from == SectionId::none) there.lead.clear();
        there.why.subject = moved(to, there.why.subject);
        there.why.by = moved(to, there.why.by);
        there.why.route = moved(to.routes, there.why.route);
        there.by.districts = moved_all(to.stations, there.by.districts);
    }
    const auto lives = [&](const RouteInstanceId id) { return id == RouteInstanceId::none || st.instance(id) != nullptr; };
    for (auto& s : st.sections)
        if (!lives(s.locked_by)) s.locked_by = RouteInstanceId::none;
    for (auto& s : st.switches)
        if (!lives(s.locked_by)) s.locked_by = RouteInstanceId::none;
    for (auto& inst : st.routes)
        if (!lives(inst.next)) inst.next = RouteInstanceId::none;
    for (const auto& t : from.trains) {
        auto mark = t;
        mark.sections = moved_all(to.sections, t.sections);
        if (!mark.sections.empty()) st.trains.push_back(std::move(mark));
    }
    for (const auto& [key, count] : from.responsible) {
        const auto station = moved(to.stations, static_cast<StationId>(key.first));
        if (station != StationId::none) st.responsible[{static_cast<std::uint16_t>(station), key.second}] = count;
    }
    return out;
}

// All that comes to the whole line, given to the piece as far as it is about it.
class Follower final : public WorldWatcher {
public:
    Follower(const HistoryPlayer& whole, const Piece& piece, World& world) : whole_(whole), piece_(piece), world_(world) {}

    void on_setting(const WorldSetting& setting) override {
        auto s = setting;
        s.station = moved(piece_.places.stations, s.station);
        s.sw = moved(piece_.places.switches, s.sw);
        if ((setting.station != StationId::none && s.station == StationId::none) || (setting.sw != SwitchId::none && s.sw == SwitchId::none)) return;
        world_.set(s);
    }
    void on_tick(const Field& field, const std::vector<Command>& commands) override {
        const auto& to = piece_.places;
        field_ = {};
        for (const auto& e : field.extents) {
            auto there = e;
            there.edges.clear();
            there.covers.clear();
            for (std::size_t i = 0; i < e.edges.size(); ++i) {
                const auto edge = moved_number(to.edges, e.edges[i]);
                if (edge == no_edge) continue;
                there.edges.push_back(edge);
                if (i < e.covers.size()) there.covers.push_back(e.covers[i]);
            }
            if (!there.edges.empty()) field_.extents.push_back(std::move(there));
        }
        field_.no_control = moved_all(to.switches, field.no_control);
        field_.run_through = moved_all(to.switches, field.run_through);
        for (const auto& [sw, minus] : field.thrown)
            if (const auto there = moved(to.switches, sw); there != SwitchId::none) field_.thrown.emplace_back(there, minus);
        for (const auto& [signal, fault] : field.lamp_faults)
            if (const auto there = moved(to.signals, signal); there != SignalId::none) field_.lamp_faults.emplace_back(there, fault);
        for (const auto& [signal, seen] : field.seen)
            if (const auto there = moved(to.signals, signal); there != SignalId::none) field_.seen.emplace_back(there, seen);
        given_.clear();
        for (std::size_t i = 0; i < commands.size(); ++i)
            if (auto there = command(commands[i])) {
                given_.push_back(i);
                world_.submit(std::move(*there));
            }
    }
    // The whole line has made its tick: the piece makes it too.
    void tick() {
        world_.tick(field_, out_);
        const auto& replies = whole_.last().replies;
        for (std::size_t i = 0; i < given_.size() && i < out_.replies.size(); ++i)
            if (given_[i] < replies.size() && replies[given_[i]].confirm_token != 0) tokens_[replies[given_[i]].confirm_token] = out_.replies[i].confirm_token;
    }

private:
    // The same route's instance: the piece has numbered its own since.
    [[nodiscard]] RouteInstanceId instance(const RouteInstanceId id) const {
        const auto& st = whole_.world().state();
        const auto* inst = st.instance(id);
        const auto route = inst ? moved(piece_.places.routes, inst->route) : RouteId::none;
        if (route == RouteId::none) return RouteInstanceId::none;
        auto before = std::count_if(st.routes.begin(), st.routes.end(), [&](const RouteInstance& i) { return i.route == inst->route && i.id < id; });
        for (const auto& there : world_.state().routes)
            if (there.route == route && before-- == 0) return there.id;
        return RouteInstanceId::none;
    }
    [[nodiscard]] std::optional<Command> command(const Command& given) const {
        const auto& to = piece_.places;
        bool here = true; // everything it names is there
        const auto need = [&](const auto& places, auto& id) {
            using Id = std::remove_reference_t<decltype(id)>;
            if (id == Id::none) return;
            id = moved(places, id);
            here = here && id != Id::none;
        };
        const auto need_instance = [&](RouteInstanceId& id) {
            id = instance(id);
            here = here && id != RouteInstanceId::none;
        };
        auto out = given;
        out.actor.districts = moved_all(to.stations, given.actor.districts);
        if (out.actor.districts.empty() && !given.actor.districts.empty()) return std::nullopt; // he answers for other stations
        if (const auto token = tokens_.find(given.confirm); token != tokens_.end()) out.confirm = token->second;
        std::visit(overloaded{[&](SetRoute& c) {
                                  need(to.signals, c.start);
                                  need(to.sections, c.from);
                                  if (c.route != RouteId::none) { // by its own place in the table, whatever its end is called
                                      need(to.routes, c.route);
                                      c.end = {moved(to.signals, c.end.signal), moved(to.sections, c.end.section)};
                                  } else {
                                      need(to.signals, c.end.signal);
                                      need(to.sections, c.end.section);
                                  }
                                  for (auto& r : c.chain) need(to.routes, r);
                              },
                              [&](CancelRoute& c) { need_instance(c.instance); }, [&](ArtificialRelease& c) { c.sections = moved_all(to.sections, c.sections), here = !c.sections.empty(); },
                              [&](ThrowSwitch& c) { need(to.switches, c.sw); },
                              [&](Block& c) {
                                  c.object = moved(to, c.object);
                                  here = c.object.kind != ObjectRef::none;
                              },
                              [&](Invitation& c) {
                                  need(to.signals, c.signal);
                                  need(to.signals, c.end.signal);
                                  need(to.sections, c.end.section);
                              },
                              [&](ChangeDirection& c) { need(to.stretches, c.stretch); }, [&](GiveConsent& c) { need(to.stretches, c.stretch); },
                              [&](CloseTrack& c) { need(to.sections, c.section); }, [&](SetAutoWorking& c) { need_instance(c.instance); },
                              [&](Handover& c) { need(to.stations, c.station); }, [&](RequestControl& c) { need(to.stations, c.station); },
                              [&](AcceptControl& c) { need(to.stations, c.station); }, [&](Reopen& c) { need(to.signals, c.signal); },
                              [&](ShuntBeyond& c) {
                                  need(to.signals, c.start);
                                  need(to.signals, c.entry);
                              },
                              [&](LightHump& c) { need(to.signals, c.signal); }, [&](HumpButton& c) { need(to.signals, c.signal); },
                              [&](ConsentBeyond& c) { need_instance(c.instance); }, [&](CloseCrossing& c) { need(to.roads, c.road); },
                              [&](SendBlockSignal& c) {
                                  need(to.stretches, c.stretch);
                                  need(to.stations, c.station);
                              }},
                   out.body);
        if (!here) return std::nullopt;
        return out;
    }

    const HistoryPlayer& whole_;
    const Piece& piece_;
    World& world_;
    Field field_;
    std::vector<std::size_t> given_; // which of the tick's commands the piece was given
    std::map<std::uint64_t, std::uint64_t> tokens_; // a confirmation of the whole line's: the piece's own
    TickOutput out_;
};

} // namespace

std::shared_ptr<const Infrastructure> piece_of(const Infrastructure& infra, const SignalId signal, const int reach) {
    return cut(infra, signal, reach).infra;
}

std::string make_signal_test(const HistoryRecord& record, const SignalId signal, const Tick tick, SignalTest& test, int reach) {
    test.grounds = case_words(test.grounds);
    test.words = case_words(test.words);
    if (test.grounds.empty()) return tr("a test needs its grounds: the instruction's place or a railwayman's answer");
    const auto& in = *record.infra;
    if (signal == SignalId::none || ix(signal) >= in.signals.size()) return tr("choose a signal");
    if (tick < record.base.tick() || tick > record.end) return tr("the moment is outside the history");
    // The base's own lights are as they were written: a step works them out by the rules.
    if (tick == record.base.tick()) return tr("nothing comes before this moment: a test needs a step of the history at least");
    const auto& s = in.at(signal);
    test.signal = s.key;
    test.station = s.station != StationId::none ? in.at(s.station).name : s.stretch != StretchId::none ? in.at(s.stretch).name : std::string();
    test.name = s.name;
    test.tick = tick;
    test.rules = rules_version;
    for (;; reach = std::max(1, reach * 2)) {
        const auto piece = cut(in, signal, reach);
        const auto there = moved(piece.places.signals, signal);
        if (there == SignalId::none) return tr("the signal stands on no track of the line");
        HistoryPlayer whole(record, 0);
        World world(piece.infra, record.base.world->settings, 1);
        world.assign(cut(*record.base.world, piece));
        constexpr auto never = std::numeric_limits<Tick>::max();
        History history(world, whole.start_s(), {.keep = never, .base_every = never, .most_bytes = std::numeric_limits<std::size_t>::max()});
        world.set_watcher(&history);
        Follower follower(whole, piece, world);
        whole.watch(&follower);
        const auto same = [&] { return whole.world().state().signals[ix(signal)].shown == world.state().signals[ix(there)].shown; };
        const auto see = [&] {
            if (const auto* game = whole.game(signal)) history.lights(there, *game);
        };
        see();
        bool all = same();
        while (all && whole.tick() < tick && whole.step()) {
            follower.tick();
            see();
            all = same();
        }
        whole.watch(nullptr);
        world.set_watcher(nullptr);
        if (all && whole.tick() == tick) {
            test.shown = world.state().signals[ix(there)].shown;
            test.time = clock_text(tick, whole.start_s());
            const auto* game = whole.game(signal);
            test.game = game ? lights_key(game->lights) : std::string();
            test.history = history.record();
            test.history.end_world = nullptr; // what was decided is checked, not the rest
            return {};
        }
        if (piece.widest) return tr("the piece of the line does not repeat what the whole did");
    }
}

// --- As a text

namespace {

constexpr const char* header =
    "// openRTS: a test of the interlocking made of a case: one signal, one moment, what it has to\n"
    "// show there and on what grounds (docs/signalling-recordings.md, \"A test made of a case\").\n"
    "// `line`: the piece of the line about the signal; `history`: what came to it up to that moment.\n";
constexpr std::string_view begins = "\n  signal_test: ";

} // namespace

std::string write_signal_test(const SignalTest& test) {
    Value v = canon::object();
    canon::put(v, "signal_test", canon::number(signal_test_format));
    const auto text = [&](const char* key, const std::string_view value) {
        if (!value.empty()) canon::put(v, key, canon::text(std::string(value)));
    };
    text("signal", test.signal);
    text("station", test.station);
    text("name", test.name);
    canon::put(v, "tick", canon::number(static_cast<double>(test.tick)));
    text("time", test.time);
    text("expected", aspect_key(test.expected));
    text("grounds", test.grounds);
    text("shown", aspect_key(test.shown));
    canon::put(v, "rules", canon::number(test.rules));
    text("game", test.game);
    text("words", test.words);
    text("from", test.from);
    text("route", test.route);
    text("made", test.made);
    canon::put(v, "line", infrastructure_whole_value(*test.history.infra));
    auto history = history_value(test.history);
    // Of the piece beside it, and of nothing else: a hash worked out another way one day is no other line.
    std::erase_if(history.members, [](const auto& member) { return member.first == "infra"; });
    canon::put(v, "history", std::move(history));
    return header + canonical_text(v);
}

bool is_signal_test(const std::string_view text) {
    return text.substr(0, 2000).find(begins) != std::string_view::npos;
}

std::string read_signal_test(const std::string_view text, SignalTest& out) {
    auto read = core::json5::parse(text);
    if (!read.ok()) return read.error;
    const Value& v = *read.value;
    const Value* line = v.is_object() ? v.find("line") : nullptr;
    const Value* history = line ? v.find("history") : nullptr;
    if (!history || !history->is_object() || !v.find("signal_test")) return tr("it is no test made of a case");
    if (const auto format = canon::integer(v.find("signal_test")); format > signal_test_format)
        return trf("the file is of format %d, made by a newer program: this one reads up to format %d", static_cast<int>(format), signal_test_format);
    SignalTest test;
    const auto word = [&](const char* key) { return canon::string(v.find(key)); };
    test.signal = word("signal");
    test.station = word("station");
    test.name = word("name");
    test.tick = static_cast<Tick>(canon::integer(v.find("tick")));
    test.time = word("time");
    const auto expected = aspect_from(word("expected"));
    if (!expected) return trf("an unknown aspect «%s»", word("expected").c_str());
    test.expected = *expected;
    test.grounds = case_words(word("grounds"));
    if (test.grounds.empty()) return tr("a test needs its grounds: the instruction's place or a railwayman's answer");
    test.shown = aspect_from(word("shown")).value_or(Aspect::off);
    test.rules = static_cast<int>(canon::integer(v.find("rules")));
    test.game = word("game");
    test.words = word("words");
    test.from = word("from");
    test.route = word("route");
    test.made = word("made");
    std::shared_ptr<Infrastructure> infra;
    if (auto error = infrastructure_whole_from(*line, infra); !error.empty()) return error;
    if (infra->signal(test.signal) == SignalId::none) return trf("the test's line has no signal %s", test.signal.c_str());
    auto own = *history;
    std::erase_if(own.members, [](const auto& member) { return member.first == "infra"; });
    canon::put(own, "infra", canon::text(infra->hash));
    if (auto error = history_from(own, infra, test.history); !error.empty()) return error;
    if (test.history.end != test.tick || test.tick == test.history.base.tick()) return tr("the test's history does not end at its moment");
    out = std::move(test);
    return {};
}

Aspect run_signal_test(const SignalTest& test) {
    HistoryPlayer player(test.history, 0);
    while (player.step()) {
    }
    return player.world().state().signals[ix(test.history.infra->signal(test.signal))].shown;
}

} // namespace openrts::signalling
