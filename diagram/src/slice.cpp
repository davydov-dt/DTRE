// The station's slice (builder.hpp: slice()) and the builder's first pass:
// the graph cut at the signals, each piece's way along the station and the
// coordinate s along it by least squares over the pieces' lengths (research
// G §5: never the world's x, so a station on a curve lays out as a straight one).

#include "builder_work.hpp"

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
        out.nodes.push_back(sn);
        node_of[rn] = static_cast<std::uint32_t>(out.nodes.size() - 1);
        return node_of[rn];
    };
    const auto cut_node = [&](const std::uint32_t piece, const double at) {
        Slice::Node sn;
        sn.kind = Slice::Node::Kind::cut;
        const auto p = t.point(piece, at);
        sn.x = p[0];
        sn.z = p[1];
        for (const auto& c : station.cuts)
            if (c.piece == piece && std::abs(c.at - at) < 1.0) {
                sn.signal = c.signal; // a RouteTrack signal for now; mapped below
                sn.beyond = c.beyond;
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
            e.a = from == 0.0 ? route_node(p.a) : cut_node(piece, from);
            e.b = to == p.length ? route_node(p.b) : cut_node(piece, to);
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
                const auto cut = cut_node(piece, end == 0 ? stub : p.length - stub);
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
    static thread_local std::vector<double> c;
    c = cumulative(e.line);
    return along(e.line, c, f * c.back());
}

std::array<double, 2> tangent_at_s(const Work& w, const Edge& e, const double s) {
    const double sa = w.nodes[e.a].s, sb = w.nodes[e.b].s;
    const double span = std::abs(sb - sa);
    const double step = std::min(5.0, std::max(0.5, span * 0.25));
    const double dir = sb >= sa ? 1.0 : -1.0;
    const double s0 = std::clamp(s - step, std::min(sa, sb), std::max(sa, sb));
    const double s1 = std::clamp(s + step, std::min(sa, sb), std::max(sa, sb));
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

    // The way of each edge along the station: at a switch both branches
    // leave it the same way, the stem the other; through a joint the same way.
    ParityUnion uf(w.edges.size());
    std::size_t conflicts = 0;
    const auto sigma = [&](const std::uint32_t e, const std::uint32_t v) { return w.edges[e].a == v ? 1 : -1; };
    const auto relate = [&](const std::uint32_t v, const std::uint32_t e1, const std::uint32_t e2, const int k) {
        if (e1 == none || e2 == none || e1 == e2) return;
        if (w.edges[e1].a == w.edges[e1].b || w.edges[e2].a == w.edges[e2].b) return;
        // out(e1,v) = k out(e2,v); out(e,v) = sigma o[e].
        if (!uf.unite(e1, e2, k * sigma(e1, v) * sigma(e2, v))) ++conflicts;
    };
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.kind == Node::Kind::switch_) {
            relate(v, n.ports[1], n.ports[2], +1);
            relate(v, n.ports[0], n.ports[1], -1);
            relate(v, n.ports[0], n.ports[2], -1);
        } else if (n.kind == Node::Kind::joint) {
            relate(v, n.ports[0], n.ports[1], -1);
        }
    }
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) w.edges[e].orient = uf.find(e).second;

    // Components (by the edges), each turned so that its odd signals face right.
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
    // Each union-find class decides its sign; a component may hold several
    // classes only where nothing ties them (no switch or joint between them).
    std::map<std::uint32_t, double> vote;
    std::map<std::uint32_t, double> lean; // the world's east as a tie-break
    for (std::uint32_t si = 0; si < sl.signals.size(); ++si) {
        const auto& s = sl.signals[si];
        const int oe = odd_even(s.name);
        if (oe == 0) continue;
        const double weight = s.kind == SignalKind::entry || s.kind == SignalKind::exit ? 3.0 : 1.0;
        // The signal stands on one of its slice edge's work edges; all of them share a class.
        const auto node = w.signal_node[si];
        if (node < 0) continue;
        std::uint32_t we = none;
        for (std::uint32_t e = 0; e < w.edges.size() && we == none; ++e)
            if (w.edges[e].slice_edge == s.edge) we = e;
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
    // Each component from 0, side by side.
    double offset = 0.0;
    for (int c = 0; c < components; ++c) {
        double lo = 1e300, hi = -1e300;
        for (std::size_t i = 0; i < n; ++i)
            if (comp[i] == c) {
                lo = std::min(lo, s[i]);
                hi = std::max(hi, s[i]);
            }
        for (std::size_t i = 0; i < n; ++i)
            if (comp[i] == c) w.nodes[i].s = s[i] - lo + offset;
        offset += (hi - lo) + 300.0;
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
        w.signal_dir[si] = sg.dir * orient;
    }
}

} // namespace detail
} // namespace openrts::diagram
