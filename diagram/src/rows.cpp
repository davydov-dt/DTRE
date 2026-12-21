// The rows (builder.hpp; research G §5): the runs between switches, the long
// ones as bodies drawn level, bodies in line through the switches' plus as
// one unit on one row; «above/below» between units found by the local
// geometry, a DAG of them (the nearest first, what would close a cycle
// left out), the longest path and a weighted descent for the rows; the
// switches and the other free nodes on the row of the line they stand on,
// else between their neighbours by the geometry.

#include "builder_work.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <tuple>

namespace openrts::diagram::detail {
namespace {

constexpr double body_length = 140.0;
constexpr double through_limit = 160.0;
constexpr double track_spacing = 5.3;

int port_of(const Node& n, const std::uint32_t e) {
    for (int k = 0; k < 3; ++k)
        if (n.ports[k] == e) return k;
    return -1;
}

// The run's edge at one of its ends.
std::uint32_t end_edge(const Run& r, const std::uint32_t node, const bool first_end) {
    (void)node;
    return first_end ? r.edges.front() : r.edges.back();
}

// The run's line from `first` to `last`.
std::vector<std::array<double, 2>> run_line(const Work& w, const Run& r) {
    std::vector<std::array<double, 2>> out;
    std::uint32_t v = r.first;
    for (const auto e : r.edges) {
        const auto& E = w.edges[e];
        std::vector<std::array<double, 2>> l = E.line;
        if (E.a != v) std::reverse(l.begin(), l.end());
        for (const auto& p : l)
            if (out.empty() || std::hypot(out.back()[0] - p[0], out.back()[1] - p[1]) > 1e-6) out.push_back(p);
        v = w.other(E, v);
    }
    return out;
}

// A point `d` metres back from the line's end (into it).
std::array<double, 2> back_from_end(const std::vector<std::array<double, 2>>& l, double d) {
    for (std::size_t i = l.size(); i-- > 1;) {
        const double seg = std::hypot(l[i][0] - l[i - 1][0], l[i][1] - l[i - 1][1]);
        if (d <= seg) {
            const double f = seg > 0.0 ? d / seg : 0.0;
            return {l[i][0] + (l[i - 1][0] - l[i][0]) * f, l[i][1] + (l[i - 1][1] - l[i][1]) * f};
        }
        d -= seg;
    }
    return l.front();
}

std::array<double, 2> unit_vec(const std::array<double, 2>& a, const std::array<double, 2>& b) {
    const double dx = b[0] - a[0], dz = b[1] - a[1];
    const double l = std::hypot(dx, dz);
    if (l < 1e-9) return {1.0, 0.0};
    return {dx / l, dz / l};
}

double cross(const std::array<double, 2>& t, const std::array<double, 2>& d) { return t[0] * d[1] - t[1] * d[0]; }

// How far `p` lies across the line of a run continued past its end `node`,
// its curve kept: the lateral offset, metres (left positive).
double lateral_past_end(const Work& w, const Run& r, const std::uint32_t node, const std::array<double, 2>& p) {
    auto l = run_line(w, r);
    if (node == r.first) std::reverse(l.begin(), l.end());
    if (l.size() < 2) return 0.0;
    const auto& end = l.back();
    const auto near_pt = back_from_end(l, 15.0);
    const auto back_pt = back_from_end(l, 55.0);
    const auto t = unit_vec(near_pt, end);
    const auto tb = unit_vec(back_pt, back_from_end(l, 40.0));
    const double turn = std::atan2(cross(tb, t), tb[0] * t[0] + tb[1] * t[1]);
    const double k = turn / 40.0;
    const std::array<double, 2> d{p[0] - end[0], p[1] - end[1]};
    const double dist = std::hypot(d[0], d[1]);
    return cross(t, d) - k * dist * dist / 2.0;
}

struct UnitPoint {
    bool ok = false;
    std::array<double, 2> p{}, t{};
};

UnitPoint unit_point(const Work& w, const Unit& u, const double s) {
    for (const auto ri : u.runs) {
        const auto& r = w.runs[ri];
        if (s < r.s_lo - 0.01 || s > r.s_hi + 0.01) continue;
        for (const auto e : r.edges) {
            const auto& E = w.edges[e];
            const double lo = std::min(w.nodes[E.a].s, w.nodes[E.b].s), hi = std::max(w.nodes[E.a].s, w.nodes[E.b].s);
            if (s < lo - 0.01 || s > hi + 0.01) continue;
            return {true, point_at_s(w, E, s), tangent_at_s(w, E, s)};
        }
    }
    return {};
}

struct Bits {
    std::vector<std::uint64_t> words;
    explicit Bits(const std::size_t n = 0) : words((n + 63) / 64, 0) {}
    void set(const std::size_t i) { words[i / 64] |= std::uint64_t{1} << (i % 64); }
    [[nodiscard]] bool test(const std::size_t i) const { return (words[i / 64] >> (i % 64)) & 1u; }
    void merge(const Bits& o) {
        for (std::size_t i = 0; i < words.size(); ++i) words[i] |= o.words[i];
    }
};

} // namespace

double geo_row(const Work& w, const std::array<double, 2>& p, const double s) {
    struct Cand {
        double key, sd;
        int row;
    };
    std::vector<Cand> cands;
    for (const auto& u : w.units) {
        const double gap = std::max({0.0, u.s_lo - s, s - u.s_hi});
        if (gap > 300.0) continue;
        const auto up = unit_point(w, u, std::clamp(s, u.s_lo, u.s_hi));
        if (!up.ok) continue;
        const double sd = cross(up.t, {p[0] - up.p[0], p[1] - up.p[1]});
        cands.push_back({std::abs(sd) + gap * 0.05, sd, u.row});
    }
    if (cands.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.key < b.key; });
    if (cands.front().key < 2.0) return cands.front().row;
    const Cand* below = nullptr; // a unit the point is above (left of it)
    const Cand* above = nullptr;
    for (const auto& c : cands) {
        if (c.sd > 0 && !below) below = &c;
        if (c.sd < 0 && !above) above = &c;
    }
    if (below && above) {
        const double t = std::abs(above->sd) / (std::abs(above->sd) + std::abs(below->sd));
        return above->row + (below->row - above->row) * t;
    }
    const auto& c = cands.front();
    return c.row + (c.sd > 0 ? 1.0 : -1.0) * std::max(1.0, std::abs(c.sd) / 5.0);
}

std::optional<double> profile_s(const Edge& e, const double row, const bool from_low) {
    const auto& p = e.profile;
    for (std::size_t k = 1; k < p.size(); ++k) {
        const auto& a = from_low ? p[k - 1] : p[p.size() - k];
        const auto& b = from_low ? p[k] : p[p.size() - k - 1];
        if ((a[1] - row) * (b[1] - row) > 0) continue;
        if (a[1] == b[1]) return (a[0] + b[0]) / 2;
        return a[0] + (b[0] - a[0]) * (row - a[1]) / (b[1] - a[1]);
    }
    return std::nullopt;
}

void find_runs(Work& w) {
    w.runs.clear();
    for (auto& e : w.edges) e.run = none;
    const auto walk = [&](const std::uint32_t start, const std::uint32_t first_edge) {
        Run r;
        r.first = start;
        const auto id = static_cast<std::uint32_t>(w.runs.size());
        std::uint32_t v = start, e = first_edge;
        while (true) {
            r.edges.push_back(e);
            w.edges[e].run = id;
            r.length += w.edges[e].length;
            const auto u = w.other(w.edges[e], v);
            const auto& n = w.nodes[u];
            if (n.kind != Node::Kind::joint || u == start) {
                r.last = u;
                break;
            }
            const auto next = n.ports[0] == e ? n.ports[1] : n.ports[0];
            if (next == none || w.edges[next].run != none) {
                r.last = u;
                break;
            }
            v = u;
            e = next;
        }
        w.runs.push_back(std::move(r));
    };
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        if (w.nodes[v].kind == Node::Kind::joint) continue;
        // In port order (stem, plus, minus), then any other edge here.
        std::vector<std::uint32_t> order;
        for (int k = 0; k < 3; ++k)
            if (w.nodes[v].ports[k] != none) order.push_back(w.nodes[v].ports[k]);
        for (const auto e : w.adjacent[v]) order.push_back(e);
        for (const auto e : order)
            if (w.edges[e].run == none) walk(v, e);
    }
    for (std::uint32_t e = 0; e < w.edges.size(); ++e)
        if (w.edges[e].run == none) walk(w.edges[e].a, e);
    for (auto& r : w.runs) {
        r.s_lo = 1e300;
        r.s_hi = -1e300;
        std::map<int, double> by_track;
        for (const auto e : r.edges) {
            const auto& E = w.edges[e];
            for (const auto n : {E.a, E.b}) {
                r.s_lo = std::min(r.s_lo, w.nodes[n].s);
                r.s_hi = std::max(r.s_hi, w.nodes[n].s);
            }
            if (E.track >= 0) by_track[E.track] += E.length;
        }
        double best = 0.0;
        for (const auto& [t, l] : by_track)
            if (l > best && l >= 20.0) {
                best = l;
                r.track = t;
            }
        const auto k1 = w.nodes[r.first].kind, k2 = w.nodes[r.last].kind;
        const bool ends_free = k1 == Node::Kind::end || k1 == Node::Kind::cut || k2 == Node::Kind::end || k2 == Node::Kind::cut;
        r.body = r.length >= body_length || (r.track >= 0 && r.length >= 25.0) || (ends_free && r.length >= 40.0);
    }
}

void assign_rows(Work& w) {
    // Units: bodies in line through a switch's plus (stem to plus, plus to
    // stem), through short runs up to 160 m, the line's curve kept.
    std::vector<std::uint32_t> parent(w.runs.size());
    std::iota(parent.begin(), parent.end(), 0u);
    const auto find = [&](std::uint32_t r) {
        while (parent[r] != r) r = parent[r] = parent[parent[r]];
        return r;
    };
    std::vector<std::vector<std::uint32_t>> members(w.runs.size());
    for (std::uint32_t r = 0; r < w.runs.size(); ++r) members[r] = {r};
    const auto overlap_ok = [&](const std::uint32_t a, const std::uint32_t b) {
        for (const auto x : members[a])
            for (const auto y : members[b]) {
                const double o = std::min(w.runs[x].s_hi, w.runs[y].s_hi) - std::max(w.runs[x].s_lo, w.runs[y].s_lo);
                if (o > 20.0) return false;
            }
        return true;
    };
    for (std::uint32_t ri = 0; ri < w.runs.size(); ++ri) {
        if (!w.runs[ri].body) continue;
        for (const bool first_end : {true, false}) {
            const auto& R = w.runs[ri];
            const std::uint32_t v = first_end ? R.first : R.last;
            if (w.nodes[v].kind != Node::Kind::switch_) continue;
            int p = port_of(w.nodes[v], end_edge(R, v, first_end));
            if (p != 0 && p != 1) continue;
            std::uint32_t node = v;
            std::uint32_t next = w.nodes[v].ports[p == 0 ? 1 : 0];
            double walked = 0.0;
            for (int step = 0; step < 10 && next != none; ++step) {
                const auto r2 = w.edges[next].run;
                if (r2 == none || r2 == ri) break;
                const auto& R2 = w.runs[r2];
                if (R2.body) {
                    const auto near_node = R2.first == node ? R2.first : R2.last;
                    const std::array<double, 2> at{w.nodes[near_node].x, w.nodes[near_node].z};
                    const auto far_node = near_node == R2.first ? R2.last : R2.first;
                    const std::array<double, 2> beyond{w.nodes[far_node].x, w.nodes[far_node].z};
                    const double lat = lateral_past_end(w, R, v, at);
                    const double lat2 = lateral_past_end(w, R, v, beyond);
                    const auto a = find(ri), b = find(r2);
                    if (a != b && std::abs(lat) < 2.5 && std::abs(lat2) < 6.0 + R2.length * 0.01 && overlap_ok(a, b)) {
                        parent[a] = b;
                        members[b].insert(members[b].end(), members[a].begin(), members[a].end());
                        members[a].clear();
                    }
                    break;
                }
                walked += R2.length;
                if (walked > through_limit) break;
                const auto far = R2.first == node ? R2.last : R2.first;
                if (w.nodes[far].kind != Node::Kind::switch_) break;
                const auto e_far = R2.first == node ? R2.edges.back() : R2.edges.front();
                const int p2 = port_of(w.nodes[far], e_far);
                if (p2 != 0 && p2 != 1) break;
                node = far;
                next = w.nodes[far].ports[p2 == 0 ? 1 : 0];
            }
        }
    }
    w.units.clear();
    std::map<std::uint32_t, int> unit_of_root;
    for (std::uint32_t ri = 0; ri < w.runs.size(); ++ri) {
        auto& r = w.runs[ri];
        r.unit = -1;
        if (!r.body) continue;
        const auto root = find(ri);
        auto it = unit_of_root.find(root);
        if (it == unit_of_root.end()) {
            it = unit_of_root.emplace(root, static_cast<int>(w.units.size())).first;
            Unit u;
            u.s_lo = 1e300;
            u.s_hi = -1e300;
            w.units.push_back(u);
        }
        auto& u = w.units[static_cast<std::size_t>(it->second)];
        u.runs.push_back(ri);
        u.s_lo = std::min(u.s_lo, r.s_lo);
        u.s_hi = std::max(u.s_hi, r.s_hi);
        u.length += r.length;
        r.unit = it->second;
    }
    const auto& tracks = w.slice->tracks;
    for (auto& u : w.units) {
        double best = 0.0;
        for (const auto ri : u.runs) {
            const auto& r = w.runs[ri];
            if (r.track < 0) continue;
            const bool main = tracks[static_cast<std::size_t>(r.track)].main;
            const double score = r.length + (main ? 1e6 : 0.0);
            if (score > best) {
                best = score;
                u.track = r.track;
                u.main = main;
            }
        }
    }

    // Relations: who is above whom where both run, by the geometry.
    const std::size_t U = w.units.size();
    w.relations.clear();
    struct Candidate {
        int below, above;
        double distance, strength;
        bool weak;
    };
    std::vector<Candidate> candidates;
    for (std::size_t i = 0; i < U; ++i)
        for (std::size_t j = i + 1; j < U; ++j) {
            const auto& A = w.units[i];
            const auto& B = w.units[j];
            const double lo = std::max(A.s_lo, B.s_lo), hi = std::min(A.s_hi, B.s_hi);
            if (hi - lo < 15.0) continue;
            double vote = 0.0, weights = 0.0, dist = 0.0;
            int samples = 0;
            for (int k = 0; k < 7; ++k) {
                const double s = lo + 2.0 + (hi - lo - 4.0) * (k + 0.5) / 7.0;
                const auto pa = unit_point(w, A, s);
                const auto pb = unit_point(w, B, s);
                if (!pa.ok || !pb.ok) continue;
                const double c = cross(pa.t, {pb.p[0] - pa.p[0], pb.p[1] - pa.p[1]});
                const double d = std::abs(c);
                const double wt = 1.0 / (1.0 + d / 50.0);
                vote += (c > 0 ? 1.0 : c < 0 ? -1.0 : 0.0) * wt;
                weights += wt;
                dist += d;
                ++samples;
            }
            if (samples == 0 || vote == 0.0) continue;
            const double strength = std::abs(vote) / weights;
            Candidate c;
            c.below = vote > 0 ? static_cast<int>(i) : static_cast<int>(j);
            c.above = vote > 0 ? static_cast<int>(j) : static_cast<int>(i);
            c.distance = dist / samples;
            c.strength = strength;
            c.weak = strength < 0.2;
            candidates.push_back(c);
        }
    // A switch's two branches: the units they lead to (the branch's own
    // body, or the bodies past its next switch) lie on different rows, the
    // way they part there, even where they do not run side by side (a dead
    // end beside the way on, which goes on as other tracks).
    {
        std::set<std::pair<int, int>> known;
        for (const auto& c : candidates) known.insert({std::min(c.below, c.above), std::max(c.below, c.above)});
        const auto led_to = [&](const std::uint32_t v, const std::uint32_t e, std::array<double, 2>& at) {
            std::vector<int> out;
            const auto r = w.edges[e].run;
            if (r == none) return out;
            const auto& R = w.runs[r];
            const auto far = R.first == v ? R.last : R.first;
            at = {w.nodes[far].x, w.nodes[far].z};
            if (R.unit >= 0) {
                out.push_back(R.unit);
                return out;
            }
            if (w.nodes[far].kind != Node::Kind::switch_) return out;
            for (const auto e2 : w.adjacent[far]) {
                const auto r2 = w.edges[e2].run;
                if (r2 == none || r2 == r || w.runs[r2].unit < 0) continue;
                out.push_back(w.runs[r2].unit);
            }
            return out;
        };
        for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
            const auto& n = w.nodes[v];
            if (n.kind != Node::Kind::switch_ || n.ports[1] == none || n.ports[2] == none) continue;
            std::array<double, 2> p1{}, p2{};
            const auto u1 = led_to(v, n.ports[1], p1);
            const auto u2 = led_to(v, n.ports[2], p2);
            if (u1.empty() || u2.empty()) continue;
            // The way of growing s there, from the switch toward its branches.
            std::array<double, 2> t{(p1[0] + p2[0]) / 2 - n.x, (p1[1] + p2[1]) / 2 - n.z};
            const double tl = std::hypot(t[0], t[1]);
            if (tl < 1e-6) continue;
            t = {t[0] / tl, t[1] / tl};
            const auto o1 = w.other(w.edges[n.ports[1]], v);
            if (w.nodes[o1].s < n.s) t = {-t[0], -t[1]};
            const double c = cross(t, {p2[0] - p1[0], p2[1] - p1[1]});
            if (std::abs(c) < 1.0) continue;
            for (const int a : u1)
                for (const int b : u2) {
                    if (a == b || known.contains({std::min(a, b), std::max(a, b)})) continue;
                    known.insert({std::min(a, b), std::max(a, b)});
                    Candidate cand;
                    cand.below = c > 0 ? a : b;
                    cand.above = c > 0 ? b : a;
                    cand.distance = std::abs(c);
                    cand.strength = 1.0;
                    cand.weak = false;
                    candidates.push_back(cand);
                }
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return std::tie(a.weak, a.distance, a.below, a.above) < std::tie(b.weak, b.distance, b.below, b.above);
    });
    // The DAG, the nearest first; one closing a cycle is left out.
    std::vector<Bits> reach(U, Bits(U)); // reach[u]: the units above u
    w.dag.clear();
    std::size_t dropped = 0;
    for (const auto& c : candidates) {
        w.relations.push_back({c.below, c.above, c.distance, c.strength});
        if (reach[static_cast<std::size_t>(c.above)].test(static_cast<std::size_t>(c.below)) || c.above == c.below) {
            ++dropped;
            continue;
        }
        if (reach[static_cast<std::size_t>(c.below)].test(static_cast<std::size_t>(c.above))) continue; // known already
        w.dag.emplace_back(c.below, c.above);
        // Everything that reaches `below` (and it) now reaches `above` and all above it.
        Bits add = reach[static_cast<std::size_t>(c.above)];
        add.set(static_cast<std::size_t>(c.above));
        for (std::size_t x = 0; x < U; ++x)
            if (x == static_cast<std::size_t>(c.below) || reach[x].test(static_cast<std::size_t>(c.below))) reach[x].merge(add);
    }
    if (w.report) w.report->dropped_relations = dropped;

    // The longest path from the bottom.
    std::vector<std::vector<int>> ups(U), downs(U);
    for (const auto& [b, a] : w.dag) {
        ups[static_cast<std::size_t>(b)].push_back(a);
        downs[static_cast<std::size_t>(a)].push_back(b);
    }
    std::vector<int> indeg(U, 0);
    for (const auto& [b, a] : w.dag) ++indeg[static_cast<std::size_t>(a)];
    std::vector<int> order;
    {
        std::priority_queue<int, std::vector<int>, std::greater<>> q;
        for (std::size_t u = 0; u < U; ++u)
            if (indeg[u] == 0) q.push(static_cast<int>(u));
        while (!q.empty()) {
            const int u = q.top();
            q.pop();
            order.push_back(u);
            for (const int a : ups[static_cast<std::size_t>(u)])
                if (--indeg[static_cast<std::size_t>(a)] == 0) q.push(a);
        }
    }
    for (auto& u : w.units) u.row = 0;
    for (const int u : order)
        for (const int a : ups[static_cast<std::size_t>(u)])
            w.units[static_cast<std::size_t>(a)].row = std::max(w.units[static_cast<std::size_t>(a)].row, w.units[static_cast<std::size_t>(u)].row + 1);
    // Then a descent: each unit as close as its order allows to its
    // neighbours (the near ones weigh most), the main tracks toward the middle.
    std::vector<std::vector<std::pair<int, double>>> near_below(U), near_above(U);
    for (const auto& r : w.relations) {
        const double wt = 1.0 / std::pow(1.0 + r.distance / 6.0, 2.0);
        near_above[static_cast<std::size_t>(r.below)].emplace_back(r.above, wt);
        near_below[static_cast<std::size_t>(r.above)].emplace_back(r.below, wt);
    }
    for (int sweep = 0; sweep < 40; ++sweep) {
        bool changed = false;
        int lo_all = 1 << 30, hi_all = -(1 << 30);
        for (const auto& u : w.units) {
            lo_all = std::min(lo_all, u.row);
            hi_all = std::max(hi_all, u.row);
        }
        const double middle = (lo_all + hi_all) / 2.0;
        for (const int ui : order) {
            auto& u = w.units[static_cast<std::size_t>(ui)];
            int lo = -(1 << 30), hi = 1 << 30;
            for (const int b : downs[static_cast<std::size_t>(ui)]) lo = std::max(lo, w.units[static_cast<std::size_t>(b)].row + 1);
            for (const int a : ups[static_cast<std::size_t>(ui)]) hi = std::min(hi, w.units[static_cast<std::size_t>(a)].row - 1);
            if (lo > hi) continue;
            double num = 0.0, den = 0.0;
            for (const auto& [a, wt] : near_above[static_cast<std::size_t>(ui)]) {
                num += wt * (w.units[static_cast<std::size_t>(a)].row - 1);
                den += wt;
            }
            for (const auto& [b, wt] : near_below[static_cast<std::size_t>(ui)]) {
                num += wt * (w.units[static_cast<std::size_t>(b)].row + 1);
                den += wt;
            }
            if (u.main) {
                num += 0.5 * middle;
                den += 0.5;
            }
            if (den <= 0.0) continue;
            const double target = num / den;
            int best = std::clamp(static_cast<int>(std::lround(target)), lo == -(1 << 30) ? -(1 << 29) : lo, hi == (1 << 30) ? (1 << 29) : hi);
            if (lo != -(1 << 30)) best = std::max(best, lo);
            if (hi != (1 << 30)) best = std::min(best, hi);
            if (best != u.row) {
                u.row = best;
                changed = true;
            }
        }
        if (!changed) break;
    }
}

void apply_row_edits(Work& w) {
    if (w.row_edits.empty()) return;
    std::vector<bool> fixed(w.units.size(), false);
    for (const auto& [u, amount] : w.row_edits) {
        w.units[static_cast<std::size_t>(u)].row += amount;
        fixed[static_cast<std::size_t>(u)] = true;
    }
    for (int pass = 0; pass < 4 * static_cast<int>(w.units.size()) + 4; ++pass) {
        bool changed = false;
        for (const auto& [b, a] : w.dag) {
            auto& B = w.units[static_cast<std::size_t>(b)];
            auto& A = w.units[static_cast<std::size_t>(a)];
            if (A.row >= B.row + 1) continue;
            if (fixed[static_cast<std::size_t>(a)] && !fixed[static_cast<std::size_t>(b)]) B.row = A.row - 1;
            else A.row = B.row + 1;
            changed = true;
        }
        if (!changed) break;
    }
}

void place_free_nodes(Work& w) {
    const std::size_t N = w.nodes.size();
    w.placed.assign(N, false);
    for (auto& n : w.nodes) n.unit = -1;
    // The units' own nodes: inside a body run all of them; at its ends the
    // switch takes the row of its stem's line, else its plus', else its minus'.
    std::vector<std::tuple<int, double, int>> best(N, {9, 0.0, 0}); // priority, length, row
    std::vector<char> inside(N, 0); // inside a body run
    for (std::uint32_t ri = 0; ri < w.runs.size(); ++ri) {
        const auto& r = w.runs[ri];
        if (r.unit < 0) continue;
        const int row = w.units[static_cast<std::size_t>(r.unit)].row;
        std::uint32_t v = r.first;
        for (std::size_t k = 0; k < r.edges.size(); ++k) {
            const auto u = w.other(w.edges[r.edges[k]], v);
            if (k + 1 < r.edges.size()) {
                w.nodes[u].row = row;
                w.nodes[u].unit = r.unit;
                w.placed[u] = true;
                inside[u] = 1;
            }
            v = u;
        }
        for (const bool first_end : {true, false}) {
            const auto node = first_end ? r.first : r.last;
            const auto& n = w.nodes[node];
            int priority = 0;
            if (n.kind == Node::Kind::switch_) priority = port_of(n, first_end ? r.edges.front() : r.edges.back());
            if (priority < 0) priority = 3;
            auto& b = best[node];
            if (priority < std::get<0>(b) || (priority == std::get<0>(b) && r.length > std::get<1>(b))) b = {priority, r.length, row};
        }
    }
    for (std::uint32_t v = 0; v < N; ++v)
        if (!w.placed[v] && std::get<0>(best[v]) < 9) {
            w.nodes[v].row = std::get<2>(best[v]);
            w.placed[v] = true;
            for (std::uint32_t ri = 0; ri < w.runs.size(); ++ri) {
                const auto& r = w.runs[ri];
                if (r.unit >= 0 && (r.first == v || r.last == v) && w.units[static_cast<std::size_t>(r.unit)].row == w.nodes[v].row) w.nodes[v].unit = r.unit;
            }
        }
    // A switch in line with a body through short runs (stem to plus): its row.
    for (std::uint32_t v = 0; v < N; ++v) {
        if (w.placed[v] || w.nodes[v].kind != Node::Kind::switch_) continue;
        double best_walk = 1e300;
        int best_row = 0;
        bool found = false;
        for (const int start_port : {0, 1}) {
            std::uint32_t node = v;
            std::uint32_t next = w.nodes[v].ports[start_port];
            double walked = 0.0;
            for (int step = 0; step < 10 && next != none; ++step) {
                const auto r2 = w.edges[next].run;
                if (r2 == none) break;
                const auto& R2 = w.runs[r2];
                if (R2.unit >= 0) {
                    const auto near_node = R2.first == node ? R2.first : R2.last;
                    const double lat = lateral_past_end(w, R2, near_node, {w.nodes[v].x, w.nodes[v].z});
                    if (std::abs(lat) < 2.5 && walked < best_walk) {
                        best_walk = walked;
                        best_row = w.units[static_cast<std::size_t>(R2.unit)].row;
                        found = true;
                    }
                    break;
                }
                walked += R2.length;
                if (walked > through_limit) break;
                const auto far = R2.first == node ? R2.last : R2.first;
                if (w.nodes[far].kind != Node::Kind::switch_) break;
                const auto e_far = R2.first == node ? R2.edges.back() : R2.edges.front();
                const int p2 = port_of(w.nodes[far], e_far);
                if (p2 != 0 && p2 != 1) break;
                node = far;
                next = w.nodes[far].ports[p2 == 0 ? 1 : 0];
            }
        }
        if (found) {
            w.nodes[v].row = best_row;
            w.placed[v] = true;
        }
    }
    // The rest by the geometry: between the units below and above it.
    const auto occupied = [&](const int row, const double s, const std::uint32_t v) {
        for (std::size_t ui = 0; ui < w.units.size(); ++ui) {
            const auto& u = w.units[ui];
            if (u.row != row || s < u.s_lo - 3.0 || s > u.s_hi + 3.0) continue;
            // Its own line's end may be here.
            bool own = false;
            for (const auto ri : u.runs)
                if (w.runs[ri].first == v || w.runs[ri].last == v) own = true;
            if (!own) return true;
        }
        return false;
    };
    std::vector<std::uint32_t> rest;
    for (std::uint32_t v = 0; v < N; ++v)
        if (!w.placed[v]) rest.push_back(v);
    // Switches first, then the joints, then the ends and cuts; by s.
    std::stable_sort(rest.begin(), rest.end(), [&](const auto a, const auto b) {
        const auto rank = [&](const std::uint32_t v) {
            switch (w.nodes[v].kind) {
            case Node::Kind::switch_: return 0;
            case Node::Kind::joint: return 1;
            default: return 2;
            }
        };
        return std::make_tuple(rank(a), w.nodes[a].s, a) < std::make_tuple(rank(b), w.nodes[b].s, b);
    });
    for (const auto v : rest) {
        const auto& n = w.nodes[v];
        // An end or a cut of a short run: level with the run's other end.
        if (n.kind == Node::Kind::end || n.kind == Node::Kind::cut) {
            for (const auto e : w.adjacent[v]) {
                const auto r = w.edges[e].run;
                if (r == none) continue;
                const auto& R = w.runs[r];
                const auto far = R.first == v ? R.last : R.first;
                if (w.placed[far]) {
                    int row = w.nodes[far].row;
                    // A switch's branch: off the row its other branch keeps
                    // there, to the side it lies on, or both would leave it level.
                    const auto& fn = w.nodes[far];
                    const auto e_far = R.first == v ? R.edges.back() : R.edges.front();
                    const int p = fn.kind == Node::Kind::switch_ ? port_of(fn, e_far) : -1;
                    if (p == 1 || p == 2) {
                        const auto sib = fn.ports[3 - p];
                        if (sib != none) {
                            const auto& SE = w.edges[sib];
                            const auto so = w.other(SE, far);
                            const int su = SE.run != none ? w.runs[SE.run].unit : -1;
                            const bool known = su >= 0 || w.placed[so];
                            const int srow = su >= 0 ? w.units[static_cast<std::size_t>(su)].row : w.nodes[so].row;
                            if (known && srow == row) {
                                const double mine = geo_row(w, {n.x, n.z}, n.s);
                                const double theirs = geo_row(w, {w.nodes[so].x, w.nodes[so].z}, w.nodes[so].s);
                                int side = +1;
                                if (!std::isnan(mine) && !std::isnan(theirs) && mine != theirs) side = mine > theirs ? +1 : -1;
                                else if (!std::isnan(mine) && mine != row) side = mine > row ? +1 : -1;
                                if (!occupied(row + side, n.s, v)) row += side;
                                else if (!occupied(row - side, n.s, v)) row -= side;
                                else row += side;
                            }
                        }
                    }
                    w.nodes[v].row = row;
                    w.placed[v] = true;
                }
                break;
            }
            if (w.placed[v]) continue;
        }
        // A signal on a connector: on the row of the run's nearer end.
        if (n.kind == Node::Kind::joint && n.ports[0] != none) {
            const auto run = w.edges[n.ports[0]].run;
            if (run != none) {
                const auto& R = w.runs[run];
                if (w.placed[R.first] && w.placed[R.last]) {
                    const auto nearer = std::abs(w.nodes[R.first].s - n.s) <= std::abs(w.nodes[R.last].s - n.s) ? R.first : R.last;
                    w.nodes[v].row = w.nodes[nearer].row;
                    w.placed[v] = true;
                    continue;
                }
            }
        }
        double r = geo_row(w, {n.x, n.z}, n.s);
        if (std::isnan(r)) {
            // Nothing alongside: the rows of its placed neighbours.
            double sum = 0.0;
            int count = 0;
            for (const auto e : w.adjacent[v]) {
                const auto o = w.other(w.edges[e], v);
                if (w.placed[o]) {
                    sum += w.nodes[o].row;
                    ++count;
                }
            }
            r = count ? sum / count : 0.0;
        }
        const int lo = static_cast<int>(std::floor(r)), hi = static_cast<int>(std::ceil(r));
        int pick = (r - lo) <= (hi - r) ? lo : hi;
        if (occupied(pick, n.s, v)) {
            const int other = pick == lo ? hi : lo;
            if (!occupied(other, n.s, v)) pick = other;
        }
        w.nodes[v].row = pick;
        w.placed[v] = true;
    }
    // A slip (four switches, each one's two branches to the two across from
    // it): on each side the two lie on different rows, the one whose stem
    // leads off the row a row toward it, so that its lines cross as an X.
    const auto stem_row = [&](const std::uint32_t v) {
        const auto& E = w.edges[w.nodes[v].ports[0]];
        const int unit = E.run != none ? w.runs[E.run].unit : -1;
        return unit >= 0 ? w.units[static_cast<std::size_t>(unit)].row : w.nodes[w.other(E, v)].row;
    };
    const auto branches = [&](const std::uint32_t v) -> std::array<std::uint32_t, 2> {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_ || n.ports[0] == none || n.ports[1] == none || n.ports[2] == none) return {none, none};
        const auto& P = w.edges[n.ports[1]];
        const auto& M = w.edges[n.ports[2]];
        if (P.length > 60.0 || M.length > 60.0) return {none, none};
        const auto a = w.other(P, v), b = w.other(M, v);
        if (a == b || a == v || b == v) return {none, none};
        return {std::min(a, b), std::max(a, b)};
    };
    for (std::uint32_t v = 0; v < N; ++v) {
        const auto across = branches(v);
        if (across[0] == none) continue;
        const auto x1 = branches(across[0]), x2 = branches(across[1]);
        if (x1[0] == none || x1 != x2) continue;
        const auto u = x1[0] == v ? x1[1] : x1[0];
        if (x1[0] != v && x1[1] != v) continue;
        if (branches(u) != across || v > u || v > across[0]) continue; // each slip once
        for (const auto& side : {std::array<std::uint32_t, 2>{v, u}, across}) {
            auto& n0 = w.nodes[side[0]];
            auto& n1 = w.nodes[side[1]];
            if (n0.row != n1.row) continue;
            const int d0 = stem_row(side[0]) - n0.row, d1 = stem_row(side[1]) - n1.row;
            if (d0 != 0 && (d1 == 0 || std::abs(d0) >= std::abs(d1))) n0.row += d0 > 0 ? 1 : -1;
            else if (d1 != 0) n1.row += d1 > 0 ? 1 : -1;
        }
    }
    // A switch whose two branches would both leave it level (both go on on
    // its row): the one ending at a free node (else at a body's end, not
    // inside one) moves a row off, to its side.
    for (std::uint32_t v = 0; v < N; ++v) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_ || n.ports[1] == none || n.ports[2] == none) continue;
        int rows_at[3] = {0, 0, 0};
        std::uint32_t far[3] = {none, none, none};
        bool body[3] = {false, false, false};
        for (const int k : {1, 2}) {
            const auto& E = w.edges[n.ports[k]];
            far[k] = w.other(E, v);
            const int unit = E.run != none ? w.runs[E.run].unit : -1;
            body[k] = unit >= 0;
            rows_at[k] = unit >= 0 ? w.units[static_cast<std::size_t>(unit)].row : w.nodes[far[k]].row;
        }
        if (rows_at[1] != n.row || rows_at[2] != n.row) continue;
        int k = 0;
        for (const int c : {2, 1})
            if (!k && !body[c] && w.nodes[far[c]].unit < 0 && far[c] != v) k = c;
        for (const int c : {2, 1})
            if (!k && !body[c] && !inside[far[c]] && far[c] != v) k = c;
        if (!k) continue;
        const auto& mv = w.nodes[far[k]];
        const auto& st = w.nodes[far[3 - k]];
        std::array<double, 2> t{(mv.x + st.x) / 2 - n.x, (mv.z + st.z) / 2 - n.z};
        const double tl = std::hypot(t[0], t[1]);
        if (tl < 1e-6) continue;
        t = {t[0] / tl, t[1] / tl};
        if (mv.s < n.s) t = {-t[0], -t[1]};
        const double c = cross(t, {mv.x - st.x, mv.z - st.z});
        const int side = c >= 0 ? +1 : -1;
        if (!occupied(n.row + side, mv.s, far[k])) w.nodes[far[k]].row = n.row + side;
        else if (!occupied(n.row - side, mv.s, far[k])) w.nodes[far[k]].row = n.row - side;
    }
    // From row 0 up.
    int lo = 1 << 30, hi = -(1 << 30);
    for (const auto& n : w.nodes) {
        lo = std::min(lo, n.row);
        hi = std::max(hi, n.row);
    }
    if (w.nodes.empty()) lo = hi = 0;
    for (auto& n : w.nodes) n.row -= lo;
    for (auto& u : w.units) u.row -= lo;
    w.min_row = 0;
    w.max_row = hi - lo;
}

void choose_drawing(Work& w, const bool level_branches) {
    // Where each branch of a switch goes: the row of its body, else its far end.
    const auto target = [&](const std::uint32_t v, const std::uint32_t e) {
        const auto& E = w.edges[e];
        const int unit = E.run != none ? w.runs[E.run].unit : -1;
        if (unit >= 0) return w.units[static_cast<std::size_t>(unit)].row;
        return w.nodes[w.other(E, v)].row;
    };
    // Each switch's level branch: the one that keeps the switch's row, the
    // plus first; with both branches to the same side, the nearer one
    // leaves level (then turns), the other on a diagonal at once; the
    // other branch never level beside it.
    std::vector<int> level(w.nodes.size(), 0); // port 1 or 2, 0 none
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (!level_branches || n.kind != Node::Kind::switch_ || n.ports[1] == none || n.ports[2] == none) continue;
        const int d1 = target(v, n.ports[1]) - n.row, d2 = target(v, n.ports[2]) - n.row;
        if (d1 == 0) level[v] = 1;
        else if (d2 == 0) level[v] = 2;
        else if ((d1 > 0) == (d2 > 0)) level[v] = std::abs(d1) <= std::abs(d2) ? 1 : 2;
    }
    const auto port_of_edge = [&](const std::uint32_t v, const std::uint32_t e) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_) return -1;
        for (int k = 0; k < 3; ++k)
            if (n.ports[k] == e) return k;
        return -1;
    };
    // A branch that must leave its switch on a diagonal; one that must leave it level.
    const auto needs_diagonal = [&](const std::uint32_t v, const std::uint32_t e) {
        const int p = port_of_edge(v, e);
        return p >= 1 && level[v] != p;
    };
    const auto wants_level = [&](const std::uint32_t v, const std::uint32_t e) {
        const int p = port_of_edge(v, e);
        return p >= 1 && level[v] == p;
    };
    const auto minus_at = [&](const std::uint32_t v, const std::uint32_t e) { return port_of_edge(v, e) == 2; };
    std::size_t bends = 0;
    const auto add_bend = [&](Edge& e, const double s_at, const int lead_lo, const int lead_hi) {
        const auto L = w.low(e), H = w.high(e);
        e.bend_s = std::clamp(s_at, w.nodes[L].s + 0.01, w.nodes[H].s - 0.01);
        e.bend = static_cast<std::uint32_t>(w.nodes.size() + bends++);
        e.home = w.nodes[L].row;
        e.lead_lo = lead_lo;
        e.lead_hi = lead_hi;
    };
    // Where a long connector's real track passes between its rows.
    // The geometry's rows along an edge, worked out when first wanted.
    const auto profile = [&](Edge& e) {
        if (e.profile.empty() && e.a != e.b) {
            const auto L = w.low(e), H = w.high(e);
            const auto& nl = w.nodes[L];
            const auto& nh = w.nodes[H];
            const int steps = std::max(2, static_cast<int>(e.length / 10.0));
            std::vector<std::array<double, 2>> line = e.line;
            if (L != e.a) std::reverse(line.begin(), line.end());
            std::vector<double> c{0.0};
            for (std::size_t i = 1; i < line.size(); ++i) c.push_back(c.back() + std::hypot(line[i][0] - line[i - 1][0], line[i][1] - line[i - 1][1]));
            const auto at = [&](double d0) {
                d0 = std::clamp(d0, 0.0, c.back());
                for (std::size_t i = 1; i < line.size(); ++i)
                    if (d0 <= c[i] || i + 1 == line.size()) {
                        const double l = c[i] - c[i - 1];
                        const double f = l > 0 ? (d0 - c[i - 1]) / l : 0.0;
                        return std::array<double, 2>{line[i - 1][0] + (line[i][0] - line[i - 1][0]) * f, line[i - 1][1] + (line[i][1] - line[i - 1][1]) * f};
                    }
                return line.back();
            };
            for (int i = 0; i <= steps; ++i) {
                const double f = static_cast<double>(i) / steps;
                const double sq = nl.s + (nh.s - nl.s) * f;
                const double fr = geo_row(w, at(c.back() * f), sq);
                if (!std::isnan(fr)) e.profile.push_back({sq, fr});
            }
        }
    };
    // Where a long connector's real track passes between its rows.
    const auto crossing_s = [&](Edge& e) -> std::optional<double> {
        profile(e);
        return profile_s(e, (w.nodes[w.low(e)].row + w.nodes[w.high(e)].row) / 2.0, true);
    };
    for (std::uint32_t ei = 0; ei < w.edges.size(); ++ei) {
        auto& e = w.edges[ei];
        e.bend = none;
        e.pure = false;
        e.lead_lo = e.lead_hi = 0;
        e.has_home = true;
        if (e.a == e.b) {
            e.home = w.nodes[e.a].row;
            continue;
        }
        const auto L = w.low(e), H = w.high(e);
        const int rl = w.nodes[L].row, rh = w.nodes[H].row;
        const bool sl = w.nodes[L].kind == Node::Kind::switch_, sh = w.nodes[H].kind == Node::Kind::switch_;
        const bool dl = needs_diagonal(L, ei), dh = needs_diagonal(H, ei);
        const bool ll = wants_level(L, ei) && rl != rh, lh = wants_level(H, ei) && rl != rh;
        const int run_unit = e.run != none ? w.runs[e.run].unit : -1;
        if (run_unit >= 0) {
            const int u = w.units[static_cast<std::size_t>(run_unit)].row;
            e.home = u;
            // A body's branch that must leave its switch level first: a bend.
            if (ll && rh == u && rl != u) add_bend(e, (w.nodes[L].s + w.nodes[H].s) / 2, 1, 0);
            else if (lh && rl == u && rh != u) add_bend(e, (w.nodes[L].s + w.nodes[H].s) / 2, 0, 1);
            continue;
        }
        if (rl == rh) {
            e.home = rl;
            continue;
        }
        if (sl && sh) {
            if (dl && dh) {
                e.home = rh;
                e.pure = true; // one diagonal: no level part at either end
            } else if (dl) e.home = rh;
            else if (dh) e.home = rl;
            else if (ll && lh) add_bend(e, crossing_s(e).value_or((w.nodes[L].s + w.nodes[H].s) / 2), 1, 1);
            else if (ll) e.home = rl;
            else if (lh) e.home = rh;
            else e.home = (minus_at(L, ei) || !minus_at(H, ei)) ? rh : rl;
        } else if (sl) e.home = ll ? rl : rh; // the free end's row, unless the switch wants it level
        else if (sh) e.home = lh ? rh : rl;
        else e.home = rh;
        // A long connector across two rows or more with no diagonal fixed at
        // an end: its diagonal where its real track passes the middle row.
        if (e.bend == none && !e.pure && !dl && !dh && std::abs(rh - rl) >= 2 && e.length >= 60.0)
            if (const auto at = crossing_s(e)) add_bend(e, *at, ll ? 1 : 0, lh ? 1 : 0);
    }
    w.bend_count = bends;
}

} // namespace openrts::diagram::detail
