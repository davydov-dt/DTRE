// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The station's slice (builder.hpp: slice()) and the builder's first pass:
// the graph cut at the signals, each piece's way along the station and the
// coordinate s along it by least squares over the pieces' lengths (research
// G §5: never the world's x, so a station on a curve lays out as a straight one).

#include "builder_work.hpp"

#include <openrts/core/virtual_path.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <queue>
#include <tuple>

namespace openrts::diagram {
namespace {

using signalling::RouteTrack;

SignalKind kind_of(const signalling::SignalFunction f) {
    switch (f) {
    case signalling::SignalFunction::entry: return SignalKind::entry;
    case signalling::SignalFunction::exit: return SignalKind::exit;
    case signalling::SignalFunction::route: return SignalKind::route;
    case signalling::SignalFunction::block: return SignalKind::block;
    case signalling::SignalFunction::shunt:
    case signalling::SignalFunction::other: return SignalKind::shunt;
    }
    return SignalKind::shunt;
}

// A piece's line between two offsets.
std::vector<std::array<double, 2>> clip(const RouteTrack& t, const std::uint32_t piece, const double from, const double to) {
    const auto& p = t.pieces[piece];
    std::vector<std::array<double, 2>> out;
    out.push_back(t.point(piece, from));
    for (std::size_t i = 0; i < p.offsets.size(); ++i)
        if (p.offsets[i] > from + 0.25 && p.offsets[i] < to - 0.25) out.push_back(p.line[i]);
    out.push_back(t.point(piece, to));
    return out;
}

} // namespace

bool stop_platform(const std::string_view station, const std::string_view text) {
    for (const auto written : {station, text}) {
        const auto k = core::fold_case(written);
        std::size_t b = 0;
        while (b < k.size() && k[b] == ' ') ++b;
        const std::string_view v = std::string_view(k).substr(b);
        for (const std::string_view head : {"о.п.", "о.п ", "оп ", "з.п.", "з.п ", "зп.", "зп "})
            if (v.substr(0, head.size()) == head) return true;
    }
    return false;
}

Slice slice(const signalling::RouteTrack& t, const signalling::DerivedStation& station) {
    Slice out;
    out.station = station.name;
    out.parks = station.parks;
    for (const auto& tr : station.tracks) out.tracks.push_back({tr.number, tr.park, tr.purpose, tr.main, tr.platform});

    // The area by piece, merged.
    std::map<std::uint32_t, std::vector<std::pair<double, double>>> area;
    for (const auto& sp : station.area) area[sp.piece].emplace_back(sp.from, sp.to);
    for (auto& [piece, list] : area) {
        std::sort(list.begin(), list.end());
        std::vector<std::pair<double, double>> merged;
        for (const auto& iv : list) {
            if (!merged.empty() && iv.first <= merged.back().second + 0.5) merged.back().second = std::max(merged.back().second, iv.second);
            else merged.push_back(iv);
        }
        const double len = t.pieces[piece].length;
        for (auto& iv : merged) {
            if (iv.first < 0.5) iv.first = 0.0;
            if (iv.second > len - 0.5) iv.second = len;
        }
        std::erase_if(merged, [&](const auto& iv) { return iv.second - iv.first < 0.5 && !(iv.first == 0.0 && iv.second == len); });
        list = std::move(merged);
    }
    std::map<std::uint32_t, std::uint32_t> node_of; // RouteTrack node -> slice node
    const auto route_node = [&](const std::uint32_t rn) {
        if (const auto it = node_of.find(rn); it != node_of.end()) return it->second;
        const auto& n = t.nodes[rn];
        Slice::Node sn;
        sn.kind = n.junction ? Slice::Node::Kind::switch_ : Slice::Node::Kind::end;
        sn.x = n.x;
        sn.z = n.z;
        sn.tdb = n.tdb;
        sn.tile_x = n.tile_x;
        sn.tile_z = n.tile_z;
        sn.uid = n.uid;
        sn.trap = n.junction ? n.trap : std::uint8_t{0};
        sn.line_junction = n.junction && std::find(station.line_junctions.begin(), station.line_junctions.end(), rn) != station.line_junctions.end();
        out.nodes.push_back(sn);
        node_of[rn] = static_cast<std::uint32_t>(out.nodes.size() - 1);
        return node_of[rn];
    };
    const auto past_cut = [&](const signalling::StationCut& c) { return c.access ? signalling::works_title(c.beyond, station.name) : c.beyond; };
    // `cut_at`: where the station's area ends on the piece; a short stub's cut is drawn past it.
    const auto cut_node = [&](const std::uint32_t piece, const double at, const double cut_at) {
        Slice::Node sn;
        sn.kind = Slice::Node::Kind::cut;
        const auto p = t.point(piece, at);
        sn.x = p[0];
        sn.z = p[1];
        for (const auto& c : station.cuts)
            if (c.piece == piece && (std::abs(c.at - at) < 1.0 || std::abs(c.at - cut_at) < 1.0)) {
                sn.signal = c.signal; // a RouteTrack signal for now; mapped below
                sn.beyond = past_cut(c);
                sn.access = c.access;
                if (c.left_out != signalling::no_piece) sn.left_out = t.nodes[c.left_out].tdb;
            }
        out.nodes.push_back(sn);
        return static_cast<std::uint32_t>(out.nodes.size() - 1);
    };
    // The edges, a piece's intervals in order.
    std::map<std::tuple<std::uint32_t, std::uint32_t, int>, std::uint32_t> port_edge; // (route node, piece, end) -> edge
    for (const auto& [piece, list] : area) {
        const auto& p = t.pieces[piece];
        for (const auto& [from, to] : list) {
            Slice::Edge e;
            e.tdb = p.tdb;
            e.from = from;
            e.to = to;
            e.length = to - from;
            e.line = clip(t, piece, from, to);
            e.a = from == 0.0 ? route_node(p.a) : cut_node(piece, from, from);
            e.b = to == p.length ? route_node(p.b) : cut_node(piece, to, to);
            out.edges.push_back(std::move(e));
            const auto id = static_cast<std::uint32_t>(out.edges.size() - 1);
            if (from == 0.0) port_edge[{p.a, piece, 0}] = id;
            if (to == p.length) port_edge[{p.b, piece, 1}] = id;
        }
    }
    // The ports: a switch's stem, plus, minus; a branch left out of the area
    // gets a short stub to a cut of its own.
    for (const auto& [rn, sn] : std::map<std::uint32_t, std::uint32_t>(node_of)) {
        const auto& n = t.nodes[rn];
        for (std::uint8_t k = 0; k < n.count && k < 3; ++k) {
            const auto piece = n.pieces[k];
            if (piece == signalling::no_piece) continue;
            const auto& p = t.pieces[piece];
            std::uint32_t found = no_edge;
            // Which end of the piece is at this node (a piece joined at both ends: the k-th time).
            for (const int end : {0, 1}) {
                if ((end == 0 ? p.a : p.b) != rn) continue;
                const auto it = port_edge.find({rn, piece, end});
                if (it == port_edge.end()) continue;
                bool used = false;
                for (std::uint8_t j = 0; j < k; ++j) used = used || out.nodes[sn].edges[j] == it->second;
                if (!used) {
                    found = it->second;
                    break;
                }
            }
            if (found == no_edge) {
                const int end = p.a == rn ? 0 : 1;
                const double stub = std::min(30.0, p.length);
                Slice::Edge e;
                e.tdb = p.tdb;
                e.from = end == 0 ? 0.0 : p.length - stub;
                e.to = end == 0 ? stub : p.length;
                e.length = stub;
                e.line = clip(t, piece, e.from, e.to);
                const auto cut = cut_node(piece, end == 0 ? stub : p.length - stub, end == 0 ? 0.0 : p.length);
                e.a = end == 0 ? sn : cut;
                e.b = end == 0 ? cut : sn;
                out.edges.push_back(std::move(e));
                found = static_cast<std::uint32_t>(out.edges.size() - 1);
            }
            out.nodes[sn].edges[k] = found;
        }
    }
    for (std::uint32_t ei = 0; ei < out.edges.size(); ++ei) {
        for (const auto end : {out.edges[ei].a, out.edges[ei].b}) {
            auto& sn = out.nodes[end];
            if (sn.kind == Slice::Node::Kind::cut && sn.edges[0] == no_edge) sn.edges[0] = ei;
            if (sn.kind == Slice::Node::Kind::end && sn.edges[0] == no_edge) sn.edges[0] = ei;
        }
    }
    // The signals on the edges, named ones only (an unnamed one is a logical
    // head or a marker: nothing a dispatcher sets).
    std::map<std::uint32_t, std::vector<std::uint32_t>> edges_of_piece;
    for (std::uint32_t ei = 0; ei < out.edges.size(); ++ei) edges_of_piece[out.edges[ei].tdb].push_back(ei);
    std::map<int, int> signal_of; // RouteTrack signal -> slice signal
    for (std::uint32_t si = 0; si < t.signals.size(); ++si) {
        const auto& s = t.signals[si];
        if (s.name.empty()) continue;
        const auto it = edges_of_piece.find(t.pieces[s.piece].tdb);
        if (it == edges_of_piece.end()) continue;
        for (const auto ei : it->second) {
            const auto& e = out.edges[ei];
            if (s.offset < e.from - 0.25 || s.offset > e.to + 0.25) continue;
            Slice::Signal ss;
            ss.edge = ei;
            ss.at = std::clamp(s.offset - e.from, 0.0, e.length);
            ss.dir = s.dir;
            ss.name = s.name;
            ss.kind = kind_of(s.function);
            ss.lenses = s.lenses;
            ss.wrong_track = s.wrong_track;
            ss.items = s.items;
            out.signals.push_back(std::move(ss));
            signal_of[static_cast<int>(si)] = static_cast<int>(out.signals.size() - 1);
            break;
        }
    }
    for (auto& n : out.nodes)
        if (n.kind == Slice::Node::Kind::cut && n.signal >= 0) {
            const auto it = signal_of.find(n.signal);
            n.signal = it == signal_of.end() ? -1 : it->second;
        }
    // The station's platforms: a platform mark whose stretch made one of its
    // tracks (derive_stations: the same spans), that track its own; and any
    // other platform mark in the station's area for half its length at least,
    // whatever its name or its track's (a label's, the route database's, none:
    // dispatchers 2026-12-24, «проверь платформы везде», Kievskij_hod's
    // «Внуково 3 путь», «Москва-Пасс-Киевская 19 путь» on the route database's
    // tracks were on no console), its track the station's track it overlaps
    // most along their pieces (-1: none). Not a stop's (stop_platform), nor a
    // mark shorter than shortest_platform (a place's name: «Притомская» 2 m,
    // «Путевой пост 912 км [нет платформы]»). Its side and bar as any
    // platform's (rows.cpp, place_platforms).
    const auto in_area = [&](const RouteTrack::Span& sp) {
        const auto it = area.find(sp.piece);
        if (it == area.end()) return 0.0;
        const double lo = std::min(sp.from, sp.to), hi = std::max(sp.from, sp.to);
        double sum = 0.0;
        for (const auto& [a, b] : it->second) sum += std::max(0.0, std::min(hi, b) - std::max(lo, a));
        return sum;
    };
    for (std::size_t mi = 0; mi < t.marks.size(); ++mi) {
        const auto& m = t.marks[mi];
        if (m.kind != RouteTrack::Mark::Kind::platform || m.spans.empty()) continue;
        int track = -1;
        for (std::size_t ti = 0; ti < station.tracks.size() && track < 0; ++ti) {
            const auto& tr = station.tracks[ti];
            if (!tr.platform) continue;
            const bool ours = std::all_of(m.spans.begin(), m.spans.end(), [&](const RouteTrack::Span& sp) {
                return std::any_of(tr.spans.begin(), tr.spans.end(), [&](const RouteTrack::Span& o) {
                    return o.piece == sp.piece && std::abs(o.from - sp.from) < 0.01 && std::abs(o.to - sp.to) < 0.01;
                });
            });
            if (ours) track = static_cast<int>(ti);
        }
        if (track < 0) {
            if (stop_platform(m.station, m.text)) continue;
            double total = 0.0, inside = 0.0;
            for (const auto& sp : m.spans) {
                total += std::abs(sp.to - sp.from);
                inside += in_area(sp);
            }
            if (total < shortest_platform || inside < 0.5 * total) continue;
            double best = 0.0;
            for (std::size_t ti = 0; ti < station.tracks.size(); ++ti) {
                double overlap = 0.0;
                for (const auto& sp : m.spans)
                    for (const auto& o : station.tracks[ti].spans)
                        if (o.piece == sp.piece)
                            overlap += std::max(0.0, std::min(std::max(sp.from, sp.to), std::max(o.from, o.to)) -
                                                         std::max(std::min(sp.from, sp.to), std::min(o.from, o.to)));
                if (overlap > best) {
                    best = overlap;
                    track = static_cast<int>(ti);
                }
            }
        }
        Slice::Platform p;
        p.text = m.text;
        p.track = track;
        p.mark = mi;
        for (const auto& sp : m.spans) p.spans.push_back({t.pieces[sp.piece].tdb, std::min(sp.from, sp.to), std::max(sp.from, sp.to)});
        out.platforms.push_back(std::move(p));
    }
    // Each edge's track: the station's track over most of it.
    for (auto& e : out.edges) {
        double best = 0.0;
        for (std::size_t ti = 0; ti < station.tracks.size(); ++ti) {
            double overlap = 0.0;
            const double lo = std::min(e.from, e.to), hi = std::max(e.from, e.to);
            for (const auto& sp : station.tracks[ti].spans) {
                if (t.pieces[sp.piece].tdb != e.tdb) continue;
                const double a = std::max(std::min(sp.from, sp.to), lo), b = std::min(std::max(sp.from, sp.to), hi);
                if (b <= a) continue;
                overlap += b - a;
                e.parts.push_back({static_cast<int>(ti), a, b});
            }
            if (overlap > best && overlap >= std::min(0.5 * e.length, 50.0)) {
                best = overlap;
                e.track = static_cast<int>(ti);
            }
        }
    }
    return out;
}

namespace detail {
namespace {

std::vector<double> cumulative(const std::vector<std::array<double, 2>>& line) {
    std::vector<double> c{0.0};
    for (std::size_t i = 1; i < line.size(); ++i) c.push_back(c.back() + std::hypot(line[i][0] - line[i - 1][0], line[i][1] - line[i - 1][1]));
    return c;
}

std::array<double, 2> along(const std::vector<std::array<double, 2>>& line, const std::vector<double>& c, double d) {
    if (line.empty()) return {0.0, 0.0};
    if (line.size() == 1) return line.front();
    // The line's own length may differ from the edge's by its sampling: scale.
    d = std::clamp(d, 0.0, c.back());
    for (std::size_t i = 1; i < line.size(); ++i)
        if (d <= c[i] || i + 1 == line.size()) {
            const double l = c[i] - c[i - 1];
            const double f = l > 0.0 ? (d - c[i - 1]) / l : 0.0;
            return {line[i - 1][0] + (line[i][0] - line[i - 1][0]) * f, line[i - 1][1] + (line[i][1] - line[i - 1][1]) * f};
        }
    return line.back();
}

std::vector<std::array<double, 2>> sub_line(const std::vector<std::array<double, 2>>& line, const std::vector<double>& c, const double from,
                                            const double to) {
    std::vector<std::array<double, 2>> out{along(line, c, from)};
    for (std::size_t i = 0; i < line.size(); ++i)
        if (c[i] > from + 0.25 && c[i] < to - 0.25) out.push_back(line[i]);
    out.push_back(along(line, c, to));
    return out;
}

// Union-find with parity: o[e] = parity * o[root].
struct ParityUnion {
    std::vector<std::uint32_t> parent;
    std::vector<int> parity;
    explicit ParityUnion(const std::size_t n) : parent(n), parity(n, 1) { std::iota(parent.begin(), parent.end(), 0u); }
    std::pair<std::uint32_t, int> find(std::uint32_t e) {
        int p = 1;
        std::uint32_t r = e;
        while (parent[r] != r) {
            p *= parity[r];
            r = parent[r];
        }
        // Compress.
        std::uint32_t c = e;
        int pc = p;
        while (parent[c] != c) {
            const auto next = parent[c];
            const int pn = pc * parity[c];
            parent[c] = r;
            parity[c] = pc;
            c = next;
            pc = pn;
        }
        return {r, p};
    }
    // o[a] = k * o[b]; false: it contradicts what is known.
    bool unite(const std::uint32_t a, const std::uint32_t b, const int k) {
        const auto [ra, pa] = find(a);
        const auto [rb, pb] = find(b);
        if (ra == rb) return pa * pb == k;
        // o[a] = pa o[ra], o[b] = pb o[rb]; o[ra] = pa * k * pb * o[rb].
        parent[ra] = rb;
        parity[ra] = pa * k * pb;
        return true;
    }
};

// The letter a signal's name starts with, past a track's Roman numeral («IН», «IIЧ»).
int odd_even(const std::string_view name) {
    std::size_t i = 0;
    while (i < name.size() && (name[i] == 'I' || name[i] == 'V' || name[i] == 'X')) ++i;
    const auto rest = name.substr(i);
    if (rest.starts_with("Н") || rest.starts_with("H")) return +1;
    if (rest.starts_with("Ч")) return -1;
    return 0;
}

} // namespace

std::array<double, 2> point_at_s(const Work& w, const Edge& e, const double s) {
    const double sa = w.nodes[e.a].s, sb = w.nodes[e.b].s;
    const double f = std::abs(sb - sa) > 1e-9 ? std::clamp((s - sa) / (sb - sa), 0.0, 1.0) : 0.5;
    // along(line, cumulative(line), f * length), the sums kept with the edge (Edge::sums).
    const auto& line = e.line;
    if (line.empty()) return {0.0, 0.0};
    if (line.size() == 1) return line.front();
    const auto& sums = *e.sums;
    const double total = sums.back();
    const double d = std::clamp(f * total, 0.0, total);
    double before = 0.0;
    for (std::size_t i = 1; i < line.size(); ++i) {
        const double after = sums[i];
        if (d <= after || i + 1 == line.size()) {
            const double l = after - before;
            const double g = l > 0.0 ? (d - before) / l : 0.0;
            return {line[i - 1][0] + (line[i][0] - line[i - 1][0]) * g, line[i - 1][1] + (line[i][1] - line[i - 1][1]) * g};
        }
        before = after;
    }
    return line.back();
}

std::array<double, 2> tangent_at_s(const Work& w, const Edge& e, const double s) {
    const double sa = w.nodes[e.a].s, sb = w.nodes[e.b].s;
    const double span = std::abs(sb - sa);
    const double step = std::min(5.0, std::max(0.5, span * 0.25));
    const double dir = sb >= sa ? 1.0 : -1.0;
    // By value, as std::clamp does it: CI's MSVC 14.52 built std::clamp(s - step,
    // std::min(sa, sb), std::max(sa, sb)) here taking the chosen value for its
    // address (a crash, 2026-12-21; its references to temporaries).
    const double lo = std::min(sa, sb), hi = std::max(sa, sb);
    const auto within = [lo, hi](const double v) { return v < lo ? lo : hi < v ? hi : v; };
    const double s0 = within(s - step);
    const double s1 = within(s + step);
    const auto p0 = point_at_s(w, e, s0);
    const auto p1 = point_at_s(w, e, s1);
    double dx = p1[0] - p0[0], dz = p1[1] - p0[1];
    (void)dir;
    const double l = std::hypot(dx, dz);
    if (l < 1e-9) return {1.0, 0.0};
    return {dx / l, dz / l};
}

void prepare(Work& w) {
    const Slice& sl = *w.slice;
    w.nodes.clear();
    w.edges.clear();
    for (std::uint32_t i = 0; i < sl.nodes.size(); ++i) {
        const auto& sn = sl.nodes[i];
        Node n;
        n.kind = sn.kind == Slice::Node::Kind::switch_ ? Node::Kind::switch_ : sn.kind == Slice::Node::Kind::cut ? Node::Kind::cut : Node::Kind::end;
        n.slice_node = i;
        n.x = sn.x;
        n.z = sn.z;
        w.nodes.push_back(n);
    }
    w.signal_node.assign(sl.signals.size(), -1);
    w.signal_dir.assign(sl.signals.size(), 0);
    w.signal_hidden.assign(sl.signals.size(), false);
    // The edges cut at the signals: a joint where a signal stands inside an
    // edge; one within a metre of an end stands at that end.
    std::vector<std::vector<std::uint32_t>> by_edge(sl.edges.size());
    for (std::uint32_t si = 0; si < sl.signals.size(); ++si) by_edge[sl.signals[si].edge].push_back(si);
    // first and last work edge of each slice edge
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ends(sl.edges.size());
    for (std::uint32_t ei = 0; ei < sl.edges.size(); ++ei) {
        const auto& se = sl.edges[ei];
        auto& sigs = by_edge[ei];
        std::sort(sigs.begin(), sigs.end(), [&](const auto a, const auto b) { return std::tie(sl.signals[a].at, a) < std::tie(sl.signals[b].at, b); });
        std::vector<std::pair<double, std::vector<std::uint32_t>>> clusters;
        for (const auto si : sigs) {
            const double at = sl.signals[si].at;
            if (!clusters.empty() && at - clusters.back().first < 3.0) clusters.back().second.push_back(si);
            else clusters.push_back({at, {si}});
        }
        const auto c = cumulative(se.line);
        const double scale = se.length > 0.0 && c.back() > 0.0 ? c.back() / se.length : 1.0;
        std::uint32_t prev = se.a;
        double prev_at = 0.0;
        bool first = true;
        const auto add = [&](const std::uint32_t to, const double at) {
            Edge e;
            e.a = prev;
            e.b = to;
            e.length = at - prev_at;
            e.line = sub_line(se.line, c, prev_at * scale, at * scale);
            e.sums = std::make_shared<const std::vector<double>>(cumulative(e.line));
            e.slice_edge = ei;
            e.from = prev_at;
            e.to = at;
            e.track = se.track;
            if (!se.parts.empty()) {
                // The track over most of this part of the slice's edge.
                const double sign = se.to >= se.from ? 1.0 : -1.0;
                const double p0 = se.from + sign * prev_at, p1 = se.from + sign * at;
                const double lo = std::min(p0, p1), hi = std::max(p0, p1);
                std::map<int, double> overlap;
                for (const auto& part : se.parts) overlap[part.track] += std::max(0.0, std::min(part.to, hi) - std::max(part.from, lo));
                std::erase_if(overlap, [](const auto& kv) { return kv.second <= 0.0; });
                double best = 0.0;
                int track = -1;
                for (const auto& [ti, len] : overlap)
                    // Over most of it; or the only track on it, a short one
                    // (a depot's track inside a longer piece).
                    if (len > best && (len >= std::min(0.5 * (hi - lo), 50.0) || (overlap.size() == 1 && len >= 15.0))) {
                        best = len;
                        track = ti;
                    }
                e.track = track;
            }
            w.edges.push_back(std::move(e));
            const auto id = static_cast<std::uint32_t>(w.edges.size() - 1);
            if (first) ends[ei].first = id;
            ends[ei].second = id;
            first = false;
            prev = to;
            prev_at = at;
        };
        for (const auto& [at0, members] : clusters) {
            double at = 0.0;
            for (const auto si : members) at += sl.signals[si].at;
            at /= static_cast<double>(members.size());
            std::uint32_t node;
            if (at <= 1.0 && prev == se.a && prev_at == 0.0) node = se.a;
            else if (at >= se.length - 1.0) node = se.b;
            else {
                Node j;
                j.kind = Node::Kind::joint;
                const auto p = along(se.line, c, at * scale);
                j.x = p[0];
                j.z = p[1];
                w.nodes.push_back(j);
                node = static_cast<std::uint32_t>(w.nodes.size() - 1);
                add(node, at);
            }
            for (const auto si : members) {
                w.signal_node[si] = static_cast<int>(node);
                w.nodes[node].signals.push_back(si);
            }
        }
        add(se.b, se.length);
    }
    // The ports.
    for (auto& n : w.nodes) n.degree = 0;
    for (std::uint32_t i = 0; i < sl.nodes.size(); ++i) {
        const auto& sn = sl.nodes[i];
        auto& n = w.nodes[i];
        const int count = sn.kind == Slice::Node::Kind::switch_ ? 3 : 1;
        for (int k = 0; k < count; ++k) {
            const auto se = sn.edges[k];
            if (se == no_edge) continue;
            // The work edge at this node: the slice edge's first (it starts here) or last.
            const auto& s = sl.edges[se];
            std::uint32_t we = none;
            if (s.a == i && s.b == i) we = k == 0 ? ends[se].first : ends[se].second;
            else if (s.a == i) we = ends[se].first;
            else we = ends[se].second;
            n.ports[k] = we;
            n.degree = static_cast<std::uint8_t>(k + 1);
        }
    }
    for (std::uint32_t ei = 0; ei < w.edges.size(); ++ei) {
        for (const auto end : {w.edges[ei].a, w.edges[ei].b}) {
            auto& n = w.nodes[end];
            if (n.kind != Node::Kind::joint) continue;
            if (n.ports[0] == none) n.ports[0] = ei;
            else if (n.ports[1] == none && n.ports[0] != ei) n.ports[1] = ei;
            n.degree = static_cast<std::uint8_t>(n.ports[1] != none ? 2 : 1);
        }
    }

    // Components (by the edges).
    std::vector<int> comp(w.nodes.size(), -1);
    int components = 0;
    std::vector<std::vector<std::uint32_t>> adj(w.nodes.size());
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        adj[w.edges[e].a].push_back(e);
        if (w.edges[e].b != w.edges[e].a) adj[w.edges[e].b].push_back(e);
    }
    w.adjacent = adj;
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        if (comp[v] >= 0) continue;
        std::queue<std::uint32_t> q;
        q.push(v);
        comp[v] = components;
        while (!q.empty()) {
            const auto u = q.front();
            q.pop();
            for (const auto e : adj[u]) {
                const auto o = w.other(w.edges[e], u);
                if (comp[o] < 0) {
                    comp[o] = components;
                    q.push(o);
                }
            }
        }
        ++components;
    }
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) w.nodes[v].component = comp[v];

    // The way of each edge along the station: at a switch both branches
    // leave it the same way, the stem the other; through a joint the same way.
    // Two passes: in the pieces' plain order first, its s kept for the
    // switches' numbers (number_s: a station's numbers do not move with the
    // drawing's rule for a loop below), then in the order of trust for the
    // drawing. Each component turned so that its odd signals face right.
    std::size_t conflicts = 0;
    for (const bool trusted : {false, true}) {
    // A loop of pieces whose switches cannot all agree (a wye: its apex's two
    // branches lead round to opposite sides) breaks where it agrees least:
    // the switches whose stem lies along the station's way there first (a
    // wye's two switches on the line), those across it last (its apex, its
    // tail leaving the line), so the apex's branches part along the
    // station, one each way, and it stands between the other two.
    const auto along_station = [&](const std::uint32_t v) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_ || n.ports[0] == none) return 2.0;
        // The station's way near it: the pieces within 300 m, as axes, by their lengths.
        double c2 = 0.0, s2 = 0.0;
        for (const auto& E : w.edges)
            for (std::size_t i = 1; i < E.line.size(); ++i) {
                const auto& p = E.line[i - 1];
                const auto& q = E.line[i];
                const double mx = (p[0] + q[0]) / 2 - n.x, mz = (p[1] + q[1]) / 2 - n.z;
                if (mx * mx + mz * mz > 300.0 * 300.0) continue;
                const double l = std::hypot(q[0] - p[0], q[1] - p[1]);
                if (l < 1e-6) continue;
                const double a = std::atan2(q[1] - p[1], q[0] - p[0]);
                c2 += l * std::cos(2 * a);
                s2 += l * std::sin(2 * a);
            }
        if (c2 == 0.0 && s2 == 0.0) return 1.0;
        const double a = std::atan2(s2, c2) / 2;
        // The stem's way from the switch, over its first 20 m.
        const auto& S = w.edges[n.ports[0]];
        auto l = S.line;
        if (S.a != v) std::reverse(l.begin(), l.end());
        std::array<double, 2> to = l.back();
        double run = 0.0;
        for (std::size_t i = 1; i < l.size(); ++i) {
            run += std::hypot(l[i][0] - l[i - 1][0], l[i][1] - l[i - 1][1]);
            if (run >= 20.0) {
                to = l[i];
                break;
            }
        }
        const double dx = to[0] - n.x, dz = to[1] - n.z;
        const double d = std::hypot(dx, dz);
        return d > 1e-6 ? std::abs(dx * std::cos(a) + dz * std::sin(a)) / d : 1.0;
    };
    std::vector<std::pair<double, std::uint32_t>> by_trust;
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v)
        if (w.nodes[v].kind == Node::Kind::switch_ || w.nodes[v].kind == Node::Kind::joint) by_trust.emplace_back(trusted ? -along_station(v) : 0.0, v);
    if (trusted) std::stable_sort(by_trust.begin(), by_trust.end());
    // The edges' ways tied together. With `turned` an edge cut in two in its middle, the line going back there:
    // its part by its b is the edge w.edges.size().
    const auto part_at = [&](const std::uint32_t e, const std::uint32_t v, const std::uint32_t turned) {
        return e == turned && w.edges[e].b == v ? static_cast<std::uint32_t>(w.edges.size()) : e;
    };
    const auto tie = [&](ParityUnion& uf, const std::uint32_t turned) {
        std::size_t against = 0;
        const auto sigma = [&](const std::uint32_t e, const std::uint32_t v) { return w.edges[e].a == v ? 1 : -1; };
        const auto relate = [&](const std::uint32_t v, const std::uint32_t e1, const std::uint32_t e2, const int k) {
            if (e1 == none || e2 == none || e1 == e2) return;
            if (w.edges[e1].a == w.edges[e1].b || w.edges[e2].a == w.edges[e2].b) return;
            // out(e1,v) = k out(e2,v); out(e,v) = sigma o[e].
            if (!uf.unite(part_at(e1, v, turned), part_at(e2, v, turned), k * sigma(e1, v) * sigma(e2, v))) ++against;
        };
        for (std::uint32_t v = 0; v < w.nodes.size(); ++v)
            if (w.nodes[v].kind == Node::Kind::turn) relate(v, w.nodes[v].ports[0], w.nodes[v].ports[1], +1);
        if (turned != none) uf.unite(turned, static_cast<std::uint32_t>(w.edges.size()), -1);
        for (const auto& [trust, v] : by_trust) {
            const auto& n = w.nodes[v];
            if (n.kind == Node::Kind::switch_) {
                relate(v, n.ports[1], n.ports[2], +1);
                relate(v, n.ports[0], n.ports[1], -1);
                relate(v, n.ports[0], n.ports[2], -1);
            } else if (n.kind == Node::Kind::joint) {
                relate(v, n.ports[0], n.ports[1], -1);
            }
        }
        return against;
    };
    // Where such a loop is left, a switch has its stem and a branch on one side, and all the track from it on is
    // drawn the other way than its signals say: Ильичёвск-I's 1Б, which leads from the park's throat round to the
    // main one's, turned back at switch 13 with its Ч1Б at the far right, a kilometre from Ч10, beside which it
    // stands (a dispatcher among the testers, 2026-12-30). The line goes back amid a track instead, where the most of
    // the «Н» signals then face right and of the «Ч» ones left, by an entry or exit signal's worth more at least; of
    // as many, on the longest. Of that line's pieces from switch to switch it is on the middle one then, or the
    // nearest to it where the signals agree by as much more still: each signal stays on the side of the switch it
    // stands by (Ильичёвск-I's ЧМ2Б, 129 m from switch 55, had the turn between the two and stood at the other end
    // of the drawing; the same dispatcher, 2026-12-31).
    if (trusted) {
        constexpr double min_gain = 6.0;
        const auto agreeing = [&](ParityUnion& uf, const std::uint32_t turned) {
            std::map<std::uint32_t, double> votes;
            for (std::uint32_t si = 0; si < sl.signals.size(); ++si) {
                const auto& s = sl.signals[si];
                const int oe = odd_even(s.name);
                if (oe == 0 || w.signal_node[si] < 0) continue;
                const auto v = static_cast<std::uint32_t>(w.signal_node[si]);
                for (const auto e : w.adjacent[v]) {
                    if (w.edges[e].slice_edge != s.edge) continue;
                    const auto [root, parity] = uf.find(part_at(e, v, turned));
                    votes[root] += (s.kind == SignalKind::entry || s.kind == SignalKind::exit ? 3.0 : 1.0) * oe * s.dir * parity;
                    break;
                }
            }
            double sum = 0.0;
            for (const auto& [root, vote] : votes) sum += std::abs(vote);
            return sum;
        };
        for (int guard = 0; guard < 8; ++guard) {
            ParityUnion now(w.edges.size());
            const auto against = tie(now, none);
            if (against == 0) break;
            const double as_is = agreeing(now, none);
            std::uint32_t best = none;
            double most = 0.0;
            std::vector<char> may(w.edges.size(), 0); // enough of the signals agree with the turn there
            for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
                const auto& E = w.edges[e];
                if (E.a == E.b || E.line.size() < 2 || w.nodes[E.a].kind == Node::Kind::end || w.nodes[E.b].kind == Node::Kind::end) continue;
                ParityUnion uf(w.edges.size() + 1);
                if (tie(uf, e) >= against) continue;
                const double agree = agreeing(uf, e);
                if (agree < as_is + min_gain) continue;
                may[e] = 1;
                if (agree < most || (agree == most && best != none && E.length <= w.edges[best].length)) continue;
                best = e;
                most = agree;
            }
            if (best == none) break;
            double at = w.edges[best].length / 2; // along the piece, from its a
            {
                // The line through its signals, from the switch (or the station's end) at one end to the other's.
                std::vector<std::uint32_t> line{best};
                for (const bool back : {true, false}) {
                    auto e = best, v = back ? w.edges[best].a : w.edges[best].b;
                    while (w.nodes[v].kind == Node::Kind::joint && line.size() <= w.edges.size()) {
                        const auto& ports = w.nodes[v].ports;
                        const auto next = ports[0] == e ? ports[1] : ports[0];
                        if (next == none || next == e) break;
                        line.insert(back ? line.begin() : line.end(), next);
                        v = w.other(w.edges[next], v);
                        e = next;
                    }
                }
                // The pieces between two signals of one slice edge all run its way: the line's first node is its first piece's a.
                double whole = 0.0, from = 0.0, nearest = 1e300;
                for (const auto e : line) whole += w.edges[e].length;
                for (const auto e : line) {
                    const double l = w.edges[e].length;
                    const double off = std::max({0.0, from - whole / 2, whole / 2 - from - l}); // from the line's middle
                    if (may[e] && off < nearest) {
                        best = e;
                        nearest = off;
                        at = std::clamp(whole / 2 - from, std::min(l / 4, 50.0), l - std::min(l / 4, 50.0));
                    }
                    from += l;
                }
            }
            const auto id = static_cast<std::uint32_t>(w.edges.size()), t = static_cast<std::uint32_t>(w.nodes.size());
            Edge rest = w.edges[best];
            auto& E = w.edges[best];
            const auto c = cumulative(E.line);
            const double cut = E.length > 0.0 ? c.back() * at / E.length : 0.0; // along its sampled line
            const auto p = along(E.line, c, cut);
            Node n;
            n.kind = Node::Kind::turn;
            n.x = p[0];
            n.z = p[1];
            n.ports[0] = best;
            n.ports[1] = id;
            n.degree = 2;
            n.component = w.nodes[E.a].component;
            n.number_s = (w.nodes[E.a].number_s + w.nodes[E.b].number_s) / 2;
            for (auto& port : w.nodes[E.b].ports)
                if (port == best) port = id;
            for (auto& x : w.adjacent[E.b])
                if (x == best) x = id;
            w.adjacent.push_back({best, id});
            comp.push_back(comp[E.a]);
            rest.a = t;
            rest.length = E.length - at;
            rest.from = E.from + at;
            rest.line = sub_line(E.line, c, cut, c.back());
            rest.sums = std::make_shared<const std::vector<double>>(cumulative(rest.line));
            E.line = sub_line(E.line, c, 0.0, cut);
            E.sums = std::make_shared<const std::vector<double>>(cumulative(E.line));
            E.b = t;
            E.length = at;
            E.to = rest.from;
            w.nodes.push_back(n);
            w.edges.push_back(std::move(rest));
        }
    }
    ParityUnion uf(w.edges.size());
    conflicts = tie(uf, none);
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) w.edges[e].orient = uf.find(e).second;

    // One of its slice edge's work edges the signal stands at.
    const auto edge_of = [&](const std::uint32_t si, const bool there) {
        const auto of = sl.signals[si].edge;
        if (there && w.signal_node[si] >= 0)
            for (const auto e : w.adjacent[static_cast<std::size_t>(w.signal_node[si])])
                if (w.edges[e].slice_edge == of) return e;
        for (std::uint32_t e = 0; e < w.edges.size(); ++e)
            if (w.edges[e].slice_edge == of) return e;
        return none;
    };
    // Each union-find class decides its sign; a component may hold several
    // classes only where nothing ties them (no switch or joint between them).
    std::map<std::uint32_t, double> vote;
    std::map<std::uint32_t, double> lean; // the world's east as a tie-break
    for (std::uint32_t si = 0; si < sl.signals.size(); ++si) {
        const auto& s = sl.signals[si];
        const int oe = odd_even(s.name);
        if (oe == 0) continue;
        const double weight = s.kind == SignalKind::entry || s.kind == SignalKind::exit ? 3.0 : 1.0;
        // The signal stands on one of its slice edge's work edges; all of them share a class, those up to a turn a way.
        const auto node = w.signal_node[si];
        if (node < 0) continue;
        const auto we = edge_of(si, trusted);
        if (we == none) continue;
        const auto [root, parity] = uf.find(we);
        vote[root] += weight * oe * s.dir * parity;
    }
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto [root, parity] = uf.find(e);
        const auto& line = w.edges[e].line;
        lean[root] += parity * (line.back()[0] - line.front()[0]);
    }
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto [root, parity] = uf.find(e);
        const double v = vote[root];
        const int sign = v > 0.0 ? +1 : v < 0.0 ? -1 : (lean[root] >= 0.0 ? +1 : -1);
        w.edges[e].orient = parity * sign;
    }

    // s by least squares: s_b - s_a = orient * length over every edge, each
    // edge a spring as stiff as it is short: where a loop's lengths disagree
    // (a wye, a bypass longer than the line it bypasses) every piece of the
    // loop stretches by the same share, and a short piece keeps its way.
    // A piece still drawn against its way gets stiffer, a few times over.
    const std::size_t n = w.nodes.size();
    std::vector<double> stiff(w.edges.size(), 0.0);
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) stiff[e] = 1.0 / std::max(w.edges[e].length, 1.0);
    std::vector<double> s(n, 0.0);
    for (int round = 0; round < 6; ++round) {
        std::vector<double> rhs(n, 0.0), deg(n, 0.0);
        for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
            const auto& E = w.edges[e];
            if (E.a == E.b) continue;
            const double d = E.orient * E.length * stiff[e];
            rhs[E.b] += d;
            rhs[E.a] -= d;
            deg[E.a] += stiff[e];
            deg[E.b] += stiff[e];
        }
        const double eps = 1e-9;
        const auto apply = [&](const std::vector<double>& x, std::vector<double>& out) {
            for (std::size_t i = 0; i < n; ++i) out[i] = (deg[i] + eps) * x[i];
            for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
                const auto& E = w.edges[e];
                if (E.a == E.b) continue;
                out[E.a] -= stiff[e] * x[E.b];
                out[E.b] -= stiff[e] * x[E.a];
            }
        };
        // Conjugate gradients with the diagonal as the preconditioner.
        std::vector<double> r(n), z(n), p(n), ap(n);
        apply(s, ap);
        for (std::size_t i = 0; i < n; ++i) r[i] = rhs[i] - ap[i];
        for (std::size_t i = 0; i < n; ++i) z[i] = r[i] / (deg[i] + eps);
        p = z;
        double rz = 0.0, r0 = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            rz += r[i] * z[i];
            r0 += r[i] * r[i];
        }
        for (std::size_t it = 0; it < 4 * n + 50 && rz > 1e-20 && r0 > 0.0; ++it) {
            apply(p, ap);
            double pap = 0.0;
            for (std::size_t i = 0; i < n; ++i) pap += p[i] * ap[i];
            if (pap <= 0.0) break;
            const double alpha = rz / pap;
            double rr = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                s[i] += alpha * p[i];
                r[i] -= alpha * ap[i];
                rr += r[i] * r[i];
            }
            if (rr < 1e-18 * r0) break;
            double rz2 = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                z[i] = r[i] / (deg[i] + eps);
                rz2 += r[i] * z[i];
            }
            const double beta = rz2 / rz;
            rz = rz2;
            for (std::size_t i = 0; i < n; ++i) p[i] = z[i] + beta * p[i];
        }
        bool against = false;
        for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
            const auto& E = w.edges[e];
            if (E.a == E.b || E.length <= 0.0) continue;
            if ((s[E.b] - s[E.a]) * E.orient < 0.25 * E.length) {
                stiff[e] *= 8.0;
                against = true;
            }
        }
        if (!against) break;
    }
    // Each component from 0, side by side, in the order their pieces came: the switches' numbers
    // the dispatchers know stay so. But a park out on the line (testers 2026-12-21: its junction's
    // stem and other branch a stretch's track, derive_stations' line_junctions) stands where the
    // track (else the world) puts it along the station's way, 300 m clear of the rest at least: Краснодар-2's yard
    // of tracks 31–35 lies 2.2 km out toward Краснодар-1. Side by side it stood past the station's
    // far end, and every switch of the station took another number; drawn so before, joined by
    // main track I, it had its place and the station its numbers.
    std::vector<char> on_line(components, 0);
    for (std::uint32_t v = 0; v < n; ++v)
        if (w.nodes[v].kind == Node::Kind::switch_ && w.nodes[v].slice_node != none && w.nodes[v].slice_node < sl.nodes.size() &&
            sl.nodes[w.nodes[v].slice_node].line_junction)
            on_line[comp[v]] = 1;
    std::vector<double> c_lo(components, 1e300), c_hi(components, -1e300);
    for (std::size_t i = 0; i < n; ++i) {
        c_lo[comp[i]] = std::min(c_lo[comp[i]], s[i]);
        c_hi[comp[i]] = std::max(c_hi[comp[i]], s[i]);
    }
    std::vector<double> start(components, 0.0); // where each begins
    double offset = 0.0;
    int biggest = -1;
    std::vector<std::size_t> nodes_of(components, 0);
    for (std::size_t i = 0; i < n; ++i) ++nodes_of[comp[i]];
    for (int c = 0; c < components; ++c) {
        if (on_line[c]) continue;
        start[c] = offset;
        offset += (c_hi[c] - c_lo[c]) + 300.0;
        if (biggest < 0 || nodes_of[c] > nodes_of[biggest]) biggest = c;
    }
    if (biggest < 0) // nothing but parks out on the line: side by side as they come
        for (int c = 0; c < components; ++c) {
            on_line[c] = 0;
            start[c] = offset;
            offset += (c_hi[c] - c_lo[c]) + 300.0;
        }
    double ux = 0.0, uz = 0.0; // the station's way in the world: where s grows
    for (const auto& E : w.edges) {
        if (E.a == E.b || E.line.size() < 2 || comp[E.a] != biggest) continue;
        ux += E.orient * (E.line.back()[0] - E.line.front()[0]);
        uz += E.orient * (E.line.back()[1] - E.line.front()[1]);
    }
    const double ul = std::hypot(ux, uz);
    // A component's begin along the station's way in the world: its nodes' places less their s.
    const auto world_begin = [&](const int c) {
        double sum = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            if (comp[i] == c) sum += (w.nodes[i].x * ux + w.nodes[i].z * uz) / ul - s[i];
        return sum / static_cast<double>(std::max<std::size_t>(nodes_of[c], 1)) + c_lo[c];
    };
    // Better, by the track: a cut of the park and one of the station on one TDB piece (the stretch's
    // main track between them), the metres along it as the main track gave them when it joined them.
    struct CutAt {
        std::uint32_t tdb = 0;
        double pos = 0.0; // along the TDB piece
        int k = 0;        // s grows with pos (+1) or against it (-1)
    };
    const auto cut_at = [&](const std::uint32_t v) -> std::optional<CutAt> {
        const auto& N = w.nodes[v];
        if (N.kind != Node::Kind::cut || N.ports[0] == none || N.slice_node == none || N.slice_node >= sl.nodes.size()) return std::nullopt;
        const auto se_id = sl.nodes[N.slice_node].edges[0];
        if (se_id == no_edge || se_id >= sl.edges.size()) return std::nullopt;
        const auto& se = sl.edges[se_id];
        const int sign = se.to >= se.from ? +1 : -1;
        return CutAt{se.tdb, se.a == N.slice_node ? se.from : se.to, w.edges[N.ports[0]].orient * sign};
    };
    const auto by_track = [&](const int c) -> std::optional<double> {
        std::optional<double> best, gap;
        for (std::uint32_t u = 0; u < n; ++u) {
            if (comp[u] != c) continue;
            const auto cu = cut_at(u);
            if (!cu) continue;
            for (std::uint32_t v = 0; v < n; ++v) {
                if (on_line[comp[v]]) continue;
                const auto cv = cut_at(v);
                if (!cv || cv->tdb != cu->tdb || cv->k != cu->k) continue;
                const double d = std::abs(cu->pos - cv->pos);
                if (gap && d >= *gap) continue;
                gap = d;
                const double s_v = s[v] - c_lo[comp[v]] + start[comp[v]];
                best = s_v + cu->k * (cu->pos - cv->pos) - s[u] + c_lo[c];
            }
        }
        return best;
    };
    std::vector<std::pair<double, double>> taken; // the placed ones' s, from and to
    for (int c = 0; c < components; ++c)
        if (!on_line[c]) taken.emplace_back(start[c], start[c] + c_hi[c] - c_lo[c]);
    for (int c = 0; c < components; ++c) {
        if (!on_line[c]) continue;
        const double len = c_hi[c] - c_lo[c];
        double at = offset;
        if (const auto along = by_track(c)) at = *along;
        else if (ul > 0.0) at = world_begin(c) - world_begin(biggest) + start[biggest];
        bool clear = true;
        double lo_all = 0.0, hi_all = 0.0;
        for (const auto& [from, to] : taken) {
            clear = clear && (at + len + 300.0 <= from || at >= to + 300.0);
            lo_all = std::min(lo_all, from);
            hi_all = std::max(hi_all, to);
        }
        if (!clear) at = at + len / 2 < (start[biggest] * 2 + c_hi[biggest] - c_lo[biggest]) / 2 ? lo_all - 300.0 - len : hi_all + 300.0;
        start[c] = at;
        taken.emplace_back(at, at + len);
    }
    double first = 0.0;
    for (int c = 0; c < components; ++c) first = std::min(first, start[c]);
    for (std::size_t i = 0; i < n; ++i) w.nodes[i].s = s[i] - c_lo[comp[i]] + start[comp[i]] - first;
    if (!trusted)
        for (auto& node : w.nodes) node.number_s = node.s;
    }
    double residual = 0.0;
    for (const auto& e : w.edges)
        if (e.a != e.b) residual = std::max(residual, std::abs(w.nodes[e.b].s - w.nodes[e.a].s - e.orient * e.length));
    if (w.report) {
        w.report->orientation_conflicts = conflicts;
        w.report->s_residual_max = residual;
    }
    // The signals' way on the diagram: right where their trains run toward higher s.
    for (std::uint32_t si = 0; si < sl.signals.size(); ++si) {
        const auto& sg = sl.signals[si];
        int orient = +1;
        for (const auto& e : w.edges)
            if (e.slice_edge == sg.edge) {
                orient = e.orient;
                break;
            }
        if (w.signal_node[si] >= 0) // past a turn the other way
            for (const auto e : w.adjacent[static_cast<std::size_t>(w.signal_node[si])])
                if (w.edges[e].slice_edge == sg.edge) {
                    orient = w.edges[e].orient;
                    break;
                }
        w.signal_dir[si] = sg.dir * orient;
    }
}

} // namespace detail
} // namespace openrts::diagram
