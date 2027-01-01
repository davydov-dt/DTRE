// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// An infrastructure from station plans (include/openrts/signalling/plan.hpp).

#include <openrts/signalling/plan.hpp>

#include "way_over.hpp"

#include <openrts/core/hash.hpp>
#include <openrts/signalling/routes.hpp>
#include <openrts/signalling/variants.hpp>

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstdio>
#include <map>
#include <set>

namespace openrts::signalling {

namespace {

std::int64_t milli(double v) {
    return std::llround(v * 1000.0);
}

struct NodeKey {
    std::uint16_t station;
    std::int64_t x;
    std::int64_t y;
    auto operator<=>(const NodeKey&) const = default;
};

// "Л-I-2" → side "Л", track "I", number 2.
struct Stub {
    std::string side;
    std::string track;
    int number = 0;
};

bool parse_stub(const std::string& name, Stub& stub) {
    const auto first = name.find('-');
    const auto last = name.rfind('-');
    if (first == std::string::npos || last == first) return false;
    stub.side = name.substr(0, first);
    stub.track = name.substr(first + 1, last - first - 1);
    stub.number = std::atoi(name.c_str() + last + 1);
    return stub.number > 0 && !stub.track.empty();
}

struct Builder {
    const LinePlan& plan;
    Infrastructure& in;
    std::string error;
    std::map<NodeKey, std::uint32_t> node_at;
    std::map<std::string, SectionId, std::less<>> section_by_key;
    std::vector<int> block_dir; // per section: a block's default direction
    std::multimap<std::uint32_t, SignalId> signals_at;

    void fail(std::string text) {
        if (error.empty()) error = std::move(text);
    }

    std::uint32_t find_node(StationId station, double x, double y) const {
        const auto it = node_at.find(NodeKey{static_cast<std::uint16_t>(station), milli(x), milli(y)});
        return it == node_at.end() ? no_edge : it->second;
    }

    std::uint32_t node(StationId station, double x, double y) {
        const NodeKey key{static_cast<std::uint16_t>(station), milli(x), milli(y)};
        if (const auto it = node_at.find(key); it != node_at.end()) return it->second;
        Node n;
        n.station = station;
        n.x = x;
        n.y = y;
        in.nodes.push_back(n);
        const auto id = static_cast<std::uint32_t>(in.nodes.size() - 1);
        node_at.emplace(key, id);
        return id;
    }

    std::uint32_t edge(std::uint32_t a, std::uint32_t b, std::int64_t length_mm, SectionId section) {
        const auto id = static_cast<std::uint32_t>(in.edges.size());
        in.edges.push_back(Edge{a, b, static_cast<std::int32_t>(std::max<std::int64_t>(length_mm, 1000)), section});
        const auto put = [&](std::uint32_t* slots) {
            if (slots[0] == no_edge) slots[0] = id;
            else if (slots[1] == no_edge) slots[1] = id;
            else fail("more than two tracks leave one point the same way");
        };
        put(in.nodes[a].odd);
        put(in.nodes[b].even);
        in.sections[ix(section)].edges.push_back(id);
        return id;
    }

    SectionId section(StationId station, const std::string& name, const std::string& key) {
        if (const auto it = section_by_key.find(key); it != section_by_key.end()) return it->second;
        Section s;
        s.key = key;
        s.name = name;
        s.station = station;
        in.sections.push_back(std::move(s));
        block_dir.push_back(0);
        const auto id = static_cast<SectionId>(in.sections.size() - 1);
        section_by_key.emplace(key, id);
        if (station != StationId::none) in.stations[ix(station)].sections.push_back(id);
        return id;
    }

    SignalId signal_at(std::uint32_t at, int dir) const {
        const auto range = signals_at.equal_range(at);
        for (auto it = range.first; it != range.second; ++it)
            if (in.signals[ix(it->second)].dir == dir) return it->second;
        return SignalId::none;
    }

    SignalId add_signal(Signal signal) {
        in.signals.push_back(std::move(signal));
        const auto id = static_cast<SignalId>(in.signals.size() - 1);
        const auto& s = in.signals.back();
        signals_at.emplace(s.node, id);
        if (s.station != StationId::none) in.stations[ix(s.station)].signals.push_back(id);
        return id;
    }

    void stations() {
        for (std::size_t si = 0; si < plan.stations.size(); ++si) {
            const auto& sp = plan.stations[si];
            const auto station = static_cast<StationId>(si);
            Station st;
            st.name = sp.name;
            st.at_mm = milli(sp.km * 1000.0);
            in.stations.push_back(std::move(st));
            const auto at_of = [&](double x) { return milli(sp.km * 1000.0) + milli((x - sp.axis_x) * sp.scale_m); };
            for (const auto& p : sp.pieces) {
                const bool swap = p.bx < p.ax;
                const double ax = swap ? p.bx : p.ax, ay = swap ? p.by : p.ay;
                const double bx = swap ? p.ax : p.bx, by = swap ? p.ay : p.by;
                if (bx - ax < 1e-6) {
                    fail("station " + sp.name + ": a piece of section " + p.section + " does not run along the line");
                    continue;
                }
                const auto sec = section(station, p.section, sp.name + ":" + p.section);
                const auto a = node(station, ax, ay);
                const auto b = node(station, bx, by);
                in.nodes[a].at_mm = at_of(ax);
                in.nodes[b].at_mm = at_of(bx);
                edge(a, b, milli(std::hypot(bx - ax, by - ay) * sp.scale_m), sec);
                if (p.stretch_dir != 0) {
                    in.sections[ix(sec)].kind = SectionKind::block;
                    block_dir[ix(sec)] = p.stretch_dir;
                }
            }
            for (const auto& w : sp.switches) {
                const auto at = find_node(station, w.x, w.y);
                if (at == no_edge) {
                    fail("station " + sp.name + ": switch " + w.number + " is not on a track");
                    continue;
                }
                Switch sw;
                sw.key = sp.name + ":" + w.number;
                sw.number = w.number;
                sw.node = at;
                sw.station = station;
                const auto& n = in.nodes[at];
                const auto way = [&](double px, double py) -> std::uint32_t {
                    const double wx = px - w.x, wy = py - w.y;
                    const double wl = std::hypot(wx, wy);
                    for (const auto e : {n.odd[0], n.odd[1], n.even[0], n.even[1]}) {
                        if (e == no_edge) continue;
                        const auto other = in.edges[e].a == at ? in.edges[e].b : in.edges[e].a;
                        const double ox = in.nodes[other].x - w.x, oy = in.nodes[other].y - w.y;
                        const double ol = std::hypot(ox, oy);
                        if (wl > 0.0 && ol > 0.0 && (wx * ox + wy * oy) / (wl * ol) > 0.999) return e;
                    }
                    return no_edge;
                };
                sw.stem = way(w.sx, w.sy);
                sw.plus = way(w.px, w.py);
                sw.minus = way(w.mx, w.my);
                if (sw.stem == no_edge || sw.plus == no_edge || sw.minus == no_edge || sw.plus == sw.minus || sw.stem == sw.plus ||
                    sw.stem == sw.minus) {
                    fail("station " + sp.name + ": switch " + w.number + " does not have its three ways");
                    continue;
                }
                sw.section = in.edges[sw.stem].section;
                const auto id = static_cast<SwitchId>(in.switches.size());
                in.nodes[at].sw = id;
                auto& sec = in.sections[ix(sw.section)];
                sec.kind = SectionKind::switch_area;
                sec.switches.push_back(id);
                for (const auto e : {sw.plus, sw.minus}) {
                    auto& other = in.sections[ix(in.edges[e].section)];
                    if (in.edges[e].section != sw.section) {
                        other.kind = SectionKind::switch_area;
                        other.switches.push_back(id);
                    }
                }
                in.switches.push_back(std::move(sw));
                in.stations[si].switches.push_back(id);
            }
            for (const auto& g : sp.signals) {
                const auto at = find_node(station, g.x, g.y);
                if (at == no_edge) {
                    fail("station " + sp.name + ": signal " + g.name + " is not at a joint");
                    continue;
                }
                Signal s;
                s.key = sp.name + ":" + g.name;
                s.name = g.name;
                s.node = at;
                s.dir = static_cast<std::int8_t>(g.dir >= 0 ? +1 : -1);
                s.kind = g.kind;
                s.wrong_track = g.wrong_track;
                s.lenses = g.lenses;
                s.station = station;
                add_signal(std::move(s));
            }
            for (const auto& [sec_name, number] : sp.tracks) {
                const auto it = section_by_key.find(sp.name + ":" + sec_name);
                if (it == section_by_key.end()) continue;
                in.sections[ix(it->second)].track = number;
                in.stations[si].tracks.push_back(Track{number, it->second});
            }
        }
    }

    StationId station_named(const std::string& name) const {
        for (std::size_t i = 0; i < in.stations.size(); ++i)
            if (in.stations[i].name == name) return static_cast<StationId>(i);
        return StationId::none;
    }

    void stretches() {
        for (const auto& sp : plan.stretches) {
            const auto id = static_cast<StretchId>(in.stretches.size());
            Stretch st;
            st.name = sp.name;
            st.a = sp.a.empty() ? StationId::none : station_named(sp.a);
            st.b = sp.b.empty() ? StationId::none : station_named(sp.b);
            if ((!sp.a.empty() && st.a == StationId::none) || (!sp.b.empty() && st.b == StationId::none) ||
                (st.a == StationId::none && st.b == StationId::none)) {
                fail("stretch " + sp.name + ": its stations are not on the line");
                continue;
            }
            struct Stubs {
                std::map<int, SectionId> a, b;
            };
            std::map<std::string, Stubs> tracks;
            const auto gather = [&](StationId station, const char* side, bool at_a) {
                if (station == StationId::none) return;
                for (const auto sec : in.stations[ix(station)].sections) {
                    const auto& s = in.sections[ix(sec)];
                    Stub stub;
                    if (s.kind != SectionKind::block || !parse_stub(s.name, stub) || stub.side != side) continue;
                    if (s.edges.size() != 1) {
                        fail("stretch " + sp.name + ": block section " + s.name + " must be one piece");
                        continue;
                    }
                    (at_a ? tracks[stub.track].a : tracks[stub.track].b)[stub.number] = sec;
                }
            };
            gather(st.a, "Пр", true);
            gather(st.b, "Л", false);
            for (auto& [track_name, stubs] : tracks) {
                const auto track_index = static_cast<std::uint8_t>(st.tracks.size());
                StretchTrack tr;
                tr.name = track_name;
                tr.one_way = sp.one_way;
                tr.semi_automatic = sp.semi_automatic;
                std::vector<SectionId> a_side, b_side; // a → b
                for (const auto& [n, sec] : stubs.a) a_side.push_back(sec);
                for (auto it = stubs.b.rbegin(); it != stubs.b.rend(); ++it) b_side.push_back(it->second);
                const bool both = st.a != StationId::none && st.b != StationId::none;
                if (both && (a_side.empty() || b_side.empty())) {
                    fail("stretch " + sp.name + ": track " + track_name + " is not drawn at both stations");
                    continue;
                }
                const auto edge_of = [&](SectionId sec) -> Edge& { return in.edges[in.sections[ix(sec)].edges[0]]; };
                const int middle = both ? std::max(1, sp.middle) : 0;
                std::int64_t block_mm = milli(sp.block_m);
                if (both) {
                    const auto total = in.nodes[edge_of(b_side.back()).b].at_mm - in.nodes[edge_of(a_side.front()).a].at_mm;
                    block_mm = total / static_cast<std::int64_t>(a_side.size() + b_side.size() + static_cast<std::size_t>(middle));
                    if (block_mm < 300000) {
                        fail("stretch " + sp.name + ": the stations are too close for its block sections");
                        continue;
                    }
                }
                for (const auto sec : a_side) {
                    auto& e = edge_of(sec);
                    e.length_mm = static_cast<std::int32_t>(block_mm);
                    in.nodes[e.b].at_mm = in.nodes[e.a].at_mm + block_mm;
                }
                for (auto it = b_side.rbegin(); it != b_side.rend(); ++it) {
                    auto& e = edge_of(*it);
                    e.length_mm = static_cast<std::int32_t>(block_mm);
                    in.nodes[e.a].at_mm = in.nodes[e.b].at_mm - block_mm;
                }
                std::vector<SectionId> chain = a_side;
                if (both) {
                    auto prev = edge_of(a_side.back()).b;
                    const auto last = edge_of(b_side.front()).a;
                    for (int i = 1; i <= middle; ++i) {
                        const auto number = std::to_string(static_cast<int>(a_side.size()) + i);
                        const auto sec = section(StationId::none, track_name + "/" + number, sp.name + ":" + track_name + ":" + number);
                        in.sections[ix(sec)].kind = SectionKind::block;
                        std::uint32_t next = last;
                        if (i < middle) {
                            Node n;
                            n.at_mm = in.nodes[prev].at_mm + block_mm;
                            in.nodes.push_back(n);
                            next = static_cast<std::uint32_t>(in.nodes.size() - 1);
                        }
                        edge(prev, next, in.nodes[next].at_mm - in.nodes[prev].at_mm, sec);
                        chain.push_back(sec);
                        prev = next;
                    }
                }
                chain.insert(chain.end(), b_side.begin(), b_side.end());
                tr.normal_dir = static_cast<std::int8_t>(block_dir[ix(chain.front())] >= 0 ? +1 : -1);
                for (const auto sec : chain) {
                    in.sections[ix(sec)].stretch = id;
                    in.sections[ix(sec)].stretch_track = track_index;
                }
                // A signal each way at every joint between its blocks: the
                // drawn ones, and the rest made here (against the default
                // direction: a border for trains running by the cab signal).
                for (std::size_t i = 0; i + 1 < chain.size(); ++i) {
                    const auto joint = edge_of(chain[i]).b;
                    for (const int dir : {+1, -1}) {
                        auto found = signal_at(joint, dir);
                        if (found == SignalId::none) {
                            Signal s;
                            const auto number = std::to_string(dir > 0 ? 2 * i + 1 : 2 * (i + 1));
                            s.key = sp.name + ":" + track_name + ":" + (dir > 0 ? "н" : "ч") + number;
                            s.als_only = dir != tr.normal_dir;
                            s.name = s.als_only ? std::string() : number;
                            s.node = joint;
                            s.dir = static_cast<std::int8_t>(dir);
                            s.kind = SignalKind::block;
                            s.lenses = "ЖЗК";
                            found = add_signal(std::move(s));
                        }
                        auto& s = in.signals[ix(found)];
                        s.stretch = id;
                        s.stretch_track = track_index;
                        tr.signals.push_back(found);
                    }
                }
                tr.sections = std::move(chain);
                st.tracks.push_back(std::move(tr));
            }
            if (st.a != StationId::none) in.stations[ix(st.a)].right = id;
            if (st.b != StationId::none) in.stations[ix(st.b)].left = id;
            in.stretches.push_back(std::move(st));
        }
    }
};

} // namespace

BuildResult build(const LinePlan& plan) {
    BuildResult result;
    auto infra = std::make_shared<Infrastructure>();
    Builder b{plan, *infra, {}, {}, {}, {}, {}};
    b.stations();
    if (b.error.empty()) b.stretches();
    // The routes: found on the finished graph, as a real route's stations' are (routes.hpp).
    if (b.error.empty()) b.error = find_routes(*infra);
    if (!b.error.empty()) {
        result.error = b.error;
        return result;
    }
    infra->finish();
    result.infra = std::move(infra);
    return result;
}

// --- Infrastructure

namespace {

template <class Id> Id find_in(const std::map<std::string, std::uint32_t, std::less<>>& keys, std::string_view key) {
    const auto it = keys.find(key);
    return it == keys.end() ? Id::none : static_cast<Id>(it->second);
}

} // namespace

SectionId Infrastructure::section(std::string_view key) const {
    return find_in<SectionId>(section_keys_, key);
}
SwitchId Infrastructure::sw(std::string_view key) const {
    return find_in<SwitchId>(switch_keys_, key);
}
SignalId Infrastructure::signal(std::string_view key) const {
    return find_in<SignalId>(signal_keys_, key);
}
RouteId Infrastructure::route(std::string_view key) const {
    return find_in<RouteId>(route_keys_, key);
}
StationId Infrastructure::station(std::string_view name) const {
    return find_in<StationId>(station_keys_, name);
}
StretchId Infrastructure::stretch(std::string_view name) const {
    return find_in<StretchId>(stretch_keys_, name);
}

std::vector<StretchId> Infrastructure::stretches_of(const StationId station) const {
    std::vector<StretchId> list;
    if (station == StationId::none) return list;
    const auto& s = at(station);
    for (const auto id : {s.left, s.right})
        if (id != StretchId::none) list.push_back(id);
    for (std::size_t i = 0; i < stretches.size(); ++i) {
        const auto id = static_cast<StretchId>(i);
        if ((stretches[i].a == station || stretches[i].b == station) && id != s.left && id != s.right) list.push_back(id);
    }
    return list;
}

void Infrastructure::find_turns() {
    for (auto& n : nodes) {
        n.turns = false;
        if (n.sw != SwitchId::none) continue;
        const auto* both = n.even[0] == no_edge ? n.odd : n.odd[0] == no_edge ? n.even : nullptr;
        if (!both || both[0] == no_edge || both[1] == no_edge) continue;
        // Two branches of a junction with no stem and no switch look the same: one piece of plain track.
        const auto one = edges[both[0]].section, other = edges[both[1]].section;
        n.turns = one != other || (one != SectionId::none && sections[ix(one)].kind == SectionKind::switch_area);
    }
}

std::vector<std::uint32_t> Infrastructure::turns_along(const std::vector<std::uint32_t>& path, int dir) const {
    std::vector<std::uint32_t> found;
    for (std::size_t i = 0; i < path.size(); ++i)
        if (nodes[far_node(path[i], dir)].turns) {
            found.push_back(static_cast<std::uint32_t>(i));
            dir = -dir;
        }
    return found;
}

SignalId Infrastructure::signal_at(std::uint32_t node, int dir) const {
    const auto it = signals_at_.find(static_cast<std::uint64_t>(node) * 2 + (dir > 0 ? 1 : 0));
    return it == signals_at_.end() ? SignalId::none : it->second;
}

std::span<const RouteId> Infrastructure::routes_from(SignalId start) const {
    if (start == SignalId::none || ix(start) + 1 >= routes_from_.size()) return {};
    return {routes_by_start_.data() + routes_from_[ix(start)], routes_from_[ix(start) + 1] - routes_from_[ix(start)]};
}

std::span<const CrossingPass> Infrastructure::crossings_of(const RouteId id) const {
    if (ix(id) >= crossings_of_.size()) return {};
    return crossings_of_[ix(id)];
}

std::size_t Infrastructure::table_routes() const {
    std::size_t n = routes.size();
    while (n > 0 && routes[n - 1].beyond_entry) --n;
    return n;
}

const Route* Infrastructure::beyond_route(SignalId start, SignalId entry) const {
    if (start == SignalId::none || entry == SignalId::none) return nullptr;
    for (auto it = routes.rbegin(); it != routes.rend() && it->beyond_entry; ++it)
        if (it->start == start && it->end_signal == entry) return &*it;
    return nullptr;
}

std::vector<SignalId> Infrastructure::beyond_starts(SignalId entry) const {
    std::vector<SignalId> starts;
    for (auto it = routes.rbegin(); it != routes.rend() && it->beyond_entry; ++it)
        if (it->end_signal == entry) starts.push_back(it->start);
    std::sort(starts.begin(), starts.end());
    return starts;
}

bool Route::ends_at(const SignalId signal, const SectionId section) const {
    const bool by_signal = signal != SignalId::none && (end_signal == signal || next_signal == signal);
    // A move toward a stretch ends behind a shunting signal and is named by it: the section before the
    // entry signal is no route's end (rules 5).
    const bool by_section = section != SectionId::none &&
                            ((!behind_signal && (destination == section || beyond == section)) || (!sections.empty() && sections.back() == section));
    return by_signal || by_section;
}

const Route* Infrastructure::find_route(SignalId start, SignalId end_signal, SectionId end_section, RouteKind kind) const {
    const Route* found = nullptr;
    int found_minus = 0;
    for (const auto id : routes_from(start)) {
        const auto& r = routes[ix(id)];
        if (r.kind != kind || !r.ends_at(end_signal, end_section)) continue;
        // Several paths between the two: the main one, with the fewest switches on the minus.
        const int minus = static_cast<int>(diverging_of(r));
        if (!found || minus < found_minus) {
            found = &r;
            found_minus = minus;
        }
    }
    return found;
}

std::uint32_t Infrastructure::diverging_of(const Route& route) const {
    return static_cast<std::uint32_t>(
        std::count_if(route.switches.begin(), route.switches.end(), [&](const SwitchSetting& w) { return !w.flank && diverges(w.sw, w.minus); }));
}

void Infrastructure::find_blocks() {
    for (auto& s : signals) {
        s.through = s.four_aspect = false;
        s.block.clear();
        s.block_next = SignalId::none;
        if (s.kind != SignalKind::block) continue;
        if (s.ahead != SectionId::none) s.block.push_back(s.ahead);
        s.block_next = s.next;
    }
    for (auto& r : routes) {
        r.block.clear();
        if (r.cls == RouteClass::departure && r.beyond != SectionId::none) r.block.push_back(r.beyond);
        r.block_signal = r.next_signal;
    }
    for (const auto id : four_aspect) signals[ix(id)].four_aspect = true;
    if (through.empty()) return;
    std::set<std::pair<StretchId, std::uint8_t>> longer; // the stretches' tracks with such a signal
    for (const auto id : through) {
        auto& s = signals[ix(id)];
        s.through = true;
        s.block.clear();
        s.block_next = SignalId::none;
        if (s.stretch != StretchId::none) longer.insert({s.stretch, s.stretch_track});
    }
    // The block from a node: along the stretch's track, over the switches that stand on it.
    const auto walk = [&](std::uint32_t node, const int dir, const StretchId stretch, const std::uint8_t track, std::vector<SectionId>& block, SignalId& next) {
        const auto on_track = [&](const std::uint32_t edge) {
            const auto& sec = sections[ix(edges[edge].section)];
            return sec.kind == SectionKind::block && sec.stretch == stretch && sec.stretch_track == track;
        };
        // The way out of a node that stays on the track: of two, the one that comes back to it.
        const auto plus_of = [&](const std::uint32_t at) {
            const auto* ways = out(at, dir);
            const auto sw = nodes[at].sw;
            if (ways[1] == no_edge || sw == SwitchId::none) return ways[0];
            const auto& w = switches[ix(sw)];
            return (w.trap ? w.plus : w.minus) == ways[0] ? ways[1] : ways[0];
        };
        const auto onward = [&](const std::uint32_t at) {
            const auto* ways = out(at, dir);
            if (ways[0] == no_edge || ways[1] == no_edge) return ways[0];
            for (const auto way : {ways[0], ways[1]}) {
                auto edge = way;
                for (int step = 0; step < 16 && edge != no_edge; ++step) {
                    if (on_track(edge)) return way;
                    edge = plus_of(far_node(edge, dir));
                }
            }
            return plus_of(at);
        };
        std::vector<SectionId> found;
        std::size_t blocks = 0; // `found` up to its last section of the stretch: a station's throat is no block's
        for (std::size_t step = 0; step < edges.size(); ++step) {
            const auto edge = onward(node);
            if (edge == no_edge || sections[ix(edges[edge].section)].kind == SectionKind::track) break;
            if (found.empty() || found.back() != edges[edge].section) found.push_back(edges[edge].section);
            if (sections[ix(found.back())].kind == SectionKind::block) blocks = found.size();
            node = far_node(edge, dir);
            const auto at = signal_at(node, dir);
            if (at == SignalId::none || signals[ix(at)].kind == SignalKind::shunt || signals[ix(at)].through) continue;
            if (blocks == found.size()) next = at;
            break;
        }
        if (blocks == 0) return;
        found.resize(blocks);
        block = std::move(found);
    };
    for (auto& s : signals)
        if (s.kind == SignalKind::block && !s.through && longer.contains({s.stretch, s.stretch_track})) walk(s.node, s.dir, s.stretch, s.stretch_track, s.block, s.block_next);
    for (auto& r : routes) {
        if (r.cls != RouteClass::departure || r.path.empty() || !longer.contains({r.stretch, r.stretch_track})) continue;
        r.block_signal = SignalId::none;
        walk(far_node(r.path.back(), r.end_dir()), r.end_dir(), r.stretch, r.stretch_track, r.block, r.block_signal);
    }
}

void Infrastructure::set_road_crossings(std::vector<RoadCrossing> crossings_given) {
    road_crossings = std::move(crossings_given);
    find_roads();
    find_leads();
}

void Infrastructure::set_humps(std::vector<Hump> given) {
    humps = std::move(given);
    hump_switch_.clear();
    if (!humps.empty()) hump_switch_.assign(switches.size(), false);
    for (const auto& hump : humps)
        for (const auto sw : hump.tree)
            if (ix(sw) < hump_switch_.size()) hump_switch_[ix(sw)] = true;
}

const Hump* Infrastructure::hump_of(const StationId station) const {
    const auto it = std::find_if(humps.begin(), humps.end(), [&](const Hump& h) { return h.station == station; });
    return it != humps.end() ? &*it : nullptr;
}

void Infrastructure::set_author(AuthorRules rules) {
    author = std::move(rules);
    std::sort(author.routes.begin(), author.routes.end(), [](const auto& a, const auto& b) { return a.route < b.route; });
    std::sort(author.tracks.begin(), author.tracks.end(), [](const auto& a, const auto& b) { return a.section < b.section; });
    index_routes();
    find_guards();
    find_leads();
    find_bans();
}

const AuthorRules::OfRoute* Infrastructure::author_of(const RouteId id) const {
    const auto it = std::lower_bound(author.routes.begin(), author.routes.end(), id, [](const AuthorRules::OfRoute& r, const RouteId route) { return r.route < route; });
    return it != author.routes.end() && it->route == id ? &*it : nullptr;
}

RouteId Infrastructure::switched_off_between(const SignalId start, const SignalId end_signal, const SectionId end_section, const RouteKind kind) const {
    for (const auto& of : author.routes)
        if (const auto& r = routes[ix(of.route)]; of.off && r.start == start && r.kind == kind && r.ends_at(end_signal, end_section)) return of.route;
    return RouteId::none;
}

std::span<const BanId> Infrastructure::bans_of(const RouteId id) const {
    return ix(id) < bans_of_.size() ? std::span<const BanId>(bans_of_[ix(id)]) : std::span<const BanId>();
}

void Infrastructure::find_bans() {
    bans_of_.clear();
    if (author.bans.empty()) return;
    bans_of_.assign(routes.size(), {});
    for (std::size_t b = 0; b < author.bans.size(); ++b)
        for (std::size_t i = 0; i < routes.size(); ++i)
            if (routes[i].start == author.bans[b].signal && (author.bans[b].route == RouteId::none || author.bans[b].route == static_cast<RouteId>(i)))
                bans_of_[i].push_back(static_cast<BanId>(b));
}

// The routes by their start signal, in the table's order; those its author has switched off are not found.
void Infrastructure::index_routes() {
    const auto counts = [&](const std::size_t i) { return ix(routes[i].start) < signals.size() && !routes[i].beyond_entry && !switched_off(static_cast<RouteId>(i)); };
    routes_from_.assign(signals.size() + 1, 0);
    for (std::size_t i = 0; i < routes.size(); ++i)
        if (counts(i)) ++routes_from_[ix(routes[i].start) + 1];
    for (std::size_t i = 1; i < routes_from_.size(); ++i) routes_from_[i] += routes_from_[i - 1];
    routes_by_start_.assign(routes.size(), RouteId::none);
    auto next = routes_from_;
    for (std::size_t i = 0; i < routes.size(); ++i)
        if (counts(i)) routes_by_start_[next[ix(routes[i].start)]++] = static_cast<RouteId>(i);
}

std::span<const RoadPass> Infrastructure::roads_of(const RouteId id) const {
    return ix(id) < roads_of_.size() ? std::span<const RoadPass>(roads_of_[ix(id)]) : std::span<const RoadPass>();
}

RoadsAt roads_at(const Infrastructure& in) {
    RoadsAt at_edge;
    for (std::size_t c = 0; c < in.road_crossings.size(); ++c)
        for (const auto& p : in.road_crossings[c].places) at_edge[p.edge].push_back(static_cast<RoadId>(c));
    return at_edge;
}

std::vector<RoadPass> roads_over(const Infrastructure& in, const RoadsAt& at_edge, const WayOver& way) {
    std::vector<RoadPass> passes;
    for (const auto* list : way.edges)
        for (std::size_t i = 0; list && i < list->size(); ++i) {
            const auto e = (*list)[i];
            const auto it = at_edge.find(e);
            if (it == at_edge.end()) continue;
            const auto sec = std::find(way.sections.begin(), way.sections.end(), in.edges[e].section);
            const auto k = static_cast<std::uint32_t>(sec - way.sections.begin());
            for (const auto road : it->second)
                if (std::none_of(passes.begin(), passes.end(), [&](const RoadPass& x) { return x.road == road; })) passes.push_back({road, k});
        }
    return passes;
}

// The level crossings each route runs over: by its locked edges, and by its destination's where it locks that too.
void Infrastructure::find_roads() {
    roads_of_.clear();
    if (road_crossings.empty()) return;
    const auto at_edge = roads_at(*this);
    roads_of_.reserve(routes.size());
    for (const auto& r : routes) roads_of_.push_back(roads_over(*this, at_edge, {{&r.path, &r.tail}, r.sections, r.switches, r.destination}));
}

std::span<const RouteBeside> Infrastructure::beside_of(const RouteId id) const {
    return ix(id) < beside_of_.size() ? std::span<const RouteBeside>(beside_of_[ix(id)]) : std::span<const RouteBeside>();
}

BesideAt beside_at(const Infrastructure& in) {
    BesideAt by_way;
    for (const auto& j : in.tight) {
        RouteBeside b{.section = j.section, .at = j.sw};
        // The section's own switch the joint's track comes to.
        int dir = j.dir;
        auto edge = j.edge;
        for (std::size_t step = 0; step < in.edges.size() && edge != no_edge && in.edges[edge].section == j.section; ++step) {
            const auto node = in.far_node(edge, dir);
            if (const auto sw = in.nodes[node].sw; sw != SwitchId::none) {
                const auto& w = in.at(sw);
                if (edge != w.stem && w.section == j.section) {
                    b.toward = sw;
                    b.toward_minus = edge == w.minus;
                }
                break;
            }
            edge = in.ways(node, dir, edge)[0];
        }
        by_way[{j.sw, !j.minus}].push_back(b);
    }
    return by_way;
}

std::vector<RouteBeside> beside_over(const Infrastructure& in, const BesideAt& by_way, const WayOver& way) {
    std::vector<RouteBeside> found;
    for (const auto& w : way.switches) {
        const auto it = w.flank ? by_way.end() : by_way.find({w.sw, w.minus});
        if (it == by_way.end()) continue;
        const auto place = std::find(way.sections.begin(), way.sections.end(), in.at(w.sw).section);
        if (place == way.sections.end()) continue;
        for (auto b : it->second) {
            // A section of the way itself is looked at as one.
            if (std::find(way.sections.begin(), way.sections.end(), b.section) != way.sections.end() || way.destination == b.section) continue;
            b.place = static_cast<std::uint32_t>(place - way.sections.begin());
            found.push_back(b);
        }
    }
    return found;
}

// The sections past the joints that do not clear, by the routes over the other way of their switch.
void Infrastructure::find_beside() {
    beside_of_.clear();
    if (tight.empty()) return;
    const auto by_way = beside_at(*this);
    beside_of_.reserve(routes.size());
    for (const auto& r : routes) beside_of_.push_back(beside_over(*this, by_way, {{&r.path, &r.tail}, r.sections, r.switches, r.destination}));
}

CrossingsAt crossings_at(const Infrastructure& in) {
    CrossingsAt at_edge;
    for (std::size_t c = 0; c < in.crossings.size(); ++c)
        for (std::uint8_t k = 0; k < 2; ++k)
            for (const auto e : in.crossings[c].sides[k]) at_edge[e].push_back({static_cast<std::uint32_t>(c), k});
    return at_edge;
}

std::vector<CrossingPass> crossings_over(const Infrastructure& in, const CrossingsAt& at_edge, const WayOver& way) {
    std::vector<CrossingPass> passes;
    for (const auto* list : way.edges)
        for (std::size_t i = 0; list && i < list->size(); ++i) {
            const auto e = (*list)[i];
            const auto it = at_edge.find(e);
            if (it == at_edge.end()) continue;
            for (const auto& [c, k] : it->second) {
                auto p = std::find_if(passes.begin(), passes.end(), [&](const CrossingPass& x) { return x.crossing == c && x.side == k; });
                if (p == passes.end()) {
                    passes.push_back({c, k, {}});
                    p = passes.end() - 1;
                }
                if (std::find(p->sections.begin(), p->sections.end(), in.edges[e].section) == p->sections.end()) p->sections.push_back(in.edges[e].section);
            }
        }
    return passes;
}

void Infrastructure::finish() {
    core::HashBuilder h;
    const auto fill = [&](auto& keys, const auto& objects, auto key_of) {
        keys.clear();
        for (std::size_t i = 0; i < objects.size(); ++i) {
            keys[key_of(objects[i])] = static_cast<std::uint32_t>(i);
            h.add(std::string_view(key_of(objects[i])));
        }
    };
    fill(section_keys_, sections, [](const Section& s) -> const std::string& { return s.key; });
    // A section's other names (a block two stations' diagrams draw): found by them too.
    for (std::size_t i = 0; i < sections.size(); ++i)
        for (const auto& other : sections[i].also) {
            section_keys_.emplace(other, static_cast<std::uint32_t>(i));
            h.add(std::string_view(other));
        }
    fill(switch_keys_, switches, [](const Switch& s) -> const std::string& { return s.key; });
    fill(signal_keys_, signals, [](const Signal& s) -> const std::string& { return s.key; });
    // The routes' keys; the ways out past the entry signals are found by theirs and are not in the hash
    // (infrastructure.hpp, Route::beyond_entry).
    route_keys_.clear();
    for (std::size_t i = 0; i < routes.size(); ++i) {
        route_keys_[routes[i].key] = static_cast<std::uint32_t>(i);
        if (!routes[i].beyond_entry) h.add(std::string_view(routes[i].key));
    }
    fill(station_keys_, stations, [](const Station& s) -> const std::string& { return s.name; });
    fill(stretch_keys_, stretches, [](const Stretch& s) -> const std::string& { return s.name; });
    signals_at_.clear();
    for (std::size_t i = 0; i < signals.size(); ++i)
        signals_at_[static_cast<std::uint64_t>(signals[i].node) * 2 + (signals[i].dir > 0 ? 1 : 0)] = static_cast<SignalId>(i);
    for (const auto& e : edges) {
        h.add(static_cast<std::uint64_t>(e.a));
        h.add(static_cast<std::uint64_t>(e.b));
        h.add(static_cast<std::uint64_t>(e.length_mm));
        h.add(static_cast<std::uint64_t>(ix(e.section)));
    }
    for (const auto& w : switches) {
        h.add(static_cast<std::uint64_t>(w.stem));
        h.add(static_cast<std::uint64_t>(w.plus));
        h.add(static_cast<std::uint64_t>(w.minus));
    }
    for (const auto& s : signals) {
        h.add(static_cast<std::uint64_t>(s.node));
        h.add(static_cast<std::uint64_t>(s.dir > 0 ? 1 : 0));
        h.add(static_cast<std::uint64_t>(s.kind));
    }
    for (const auto& r : routes) {
        if (r.beyond_entry) continue; // not routes of the table (infrastructure.hpp)
        for (const auto e : r.path) h.add(static_cast<std::uint64_t>(e));
        for (const auto& w : r.switches) h.add(static_cast<std::uint64_t>(ix(w.sw) * 4 + (w.minus ? 1 : 0) + (w.flank ? 2 : 0)));
    }
    for (std::size_t i = 0; i < stretches.size(); ++i)
        for (std::size_t t = 0; t < stretches[i].tracks.size(); ++t)
            if (stretches[i].tracks[t].one_way) h.add(static_cast<std::uint64_t>(0x6f6e655f77617900ull + i * 16 + t));
    for (std::size_t i = 0; i < stretches.size(); ++i)
        for (std::size_t t = 0; t < stretches[i].tracks.size(); ++t)
            if (stretches[i].tracks[t].semi_automatic) h.add(static_cast<std::uint64_t>(0x73656d695f617500ull + i * 16 + t));
    index_routes();
    // The receptions with three yellows: every way between the two ends. Not in the hash (infrastructure.hpp).
    for (auto& r : routes) r.three_yellows = false;
    for (const auto& d : three_yellows)
        for (const auto id : routes_from(d.signal)) {
            auto& r = routes[ix(id)];
            if (r.kind == RouteKind::train && r.destination == d.part) r.three_yellows = true;
        }
    find_turns();
    for (auto& r : routes) r.turns = turns_along(r.path, r.dir);
    find_blocks();
    // A shunting route onto a track or behind a signal: that last section's edges past the route's own
    // (Route::tail), to where the section ends.
    for (auto& r : routes) {
        r.tail.clear();
        if (!r.locks_destination() || r.path.empty() || ix(r.destination) >= sections.size()) continue;
        int dir = r.dir_at(r.path.size() - 1);
        auto came = r.path.back();
        for (int step = 0; step < 256; ++step) {
            const auto next = ways(far_node(came, dir), dir, came);
            if (next[0] == no_edge || next[1] != no_edge || edges[next[0]].section != r.destination) break; // the buffer, a switch, another section
            r.tail.push_back(next[0]);
            came = next[0];
        }
    }
    // The diamond crossings: in the hash, and each route's passes over them (its path and its tail).
    crossings_of_.assign(routes.size(), {});
    if (!crossings.empty()) {
        for (std::size_t c = 0; c < crossings.size(); ++c)
            for (std::uint8_t k = 0; k < 2; ++k)
                for (const auto e : crossings[c].sides[k]) {
                    h.add(static_cast<std::uint64_t>(0x63726f7373000000ull + c * 2 + k));
                    h.add(static_cast<std::uint64_t>(e));
                }
        const auto at_edge = crossings_at(*this);
        for (std::size_t i = 0; i < routes.size(); ++i)
            crossings_of_[i] = crossings_over(*this, at_edge, {{&routes[i].path, &routes[i].tail}, routes[i].sections, routes[i].switches, routes[i].destination});
    }
    find_roads(); // not in the hash, as the two below
    find_guards();
    find_beside();
    find_leads();
    find_bans();
    const auto digest = h.digest();
    char text[40];
    std::snprintf(text, sizeof text, "%016llx%016llx", static_cast<unsigned long long>(digest[1]), static_cast<unsigned long long>(digest[0]));
    hash = text;
    place_variants(*this); // after the hash: from the routes alone
}

} // namespace openrts::signalling
