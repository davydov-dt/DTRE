// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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

// The point `d` metres along a line from its front.
std::array<double, 2> along_line(const std::vector<std::array<double, 2>>& l, const double d) {
    double acc = 0.0;
    for (std::size_t i = 1; i < l.size(); ++i) {
        const double seg = std::hypot(l[i][0] - l[i - 1][0], l[i][1] - l[i - 1][1]);
        if (acc + seg >= d && seg > 0.0) {
            const double f = (d - acc) / seg;
            return {l[i - 1][0] + (l[i][0] - l[i - 1][0]) * f, l[i - 1][1] + (l[i][1] - l[i - 1][1]) * f};
        }
        acc += seg;
    }
    return l.back();
}

// How far a run strays across the line of body R continued past its end
// `v`, over its first `limit` metres from its end `near` (every 10 m): the
// most, metres.
double stray(const Work& w, const Run& R, const std::uint32_t v, const Run& R2, const std::uint32_t near, const double limit) {
    auto l = run_line(w, R2);
    if (near != R2.first) std::reverse(l.begin(), l.end());
    if (l.empty()) return 0.0;
    double most = 0.0;
    const double upto = std::min(limit, R2.length);
    for (double d = 0.0;; d += 10.0) {
        const auto p = along_line(l, std::min(d, upto));
        most = std::max(most, std::abs(lateral_past_end(w, R, v, p)));
        if (d >= upto) break;
    }
    return most;
}

// Do two lines cross in plan (not at an end)?
bool lines_cross(const std::vector<std::array<double, 2>>& a, const std::vector<std::array<double, 2>>& b) {
    for (std::size_t i = 0; i + 1 < a.size(); ++i)
        for (std::size_t j = 0; j + 1 < b.size(); ++j) {
            const auto &p = a[i], &q = a[i + 1], &r = b[j], &t = b[j + 1];
            const double d1x = q[0] - p[0], d1z = q[1] - p[1], d2x = t[0] - r[0], d2z = t[1] - r[1];
            const double den = d1x * d2z - d1z * d2x;
            if (std::abs(den) < 1e-12) continue;
            const double u = ((r[0] - p[0]) * d2z - (r[1] - p[1]) * d2x) / den;
            const double k = ((r[0] - p[0]) * d1z - (r[1] - p[1]) * d1x) / den;
            if (u > 1e-6 && u < 1.0 - 1e-6 && k > 1e-6 && k < 1.0 - 1e-6) return true;
        }
    return false;
}

// The way edge e leaves node v: toward its point `d` metres along.
std::array<double, 2> leaving(const Work& w, const std::uint32_t e, const std::uint32_t v, const double d) {
    auto l = w.edges[e].line;
    if (w.edges[e].a != v) std::reverse(l.begin(), l.end());
    if (l.size() < 2) return {1.0, 0.0};
    return unit_vec(l.front(), along_line(l, d));
}

// The run the line a switch's stem leads on to is (`is`), through the straight
// ways (stem and plus) of the switches between, up to 160 m; none.
template <class Is>
std::uint32_t line_run(const Work& w, const std::uint32_t v, const Is& is) {
    std::uint32_t node = v;
    std::uint32_t next = w.nodes[v].ports[0];
    double walked = 0.0;
    for (int step = 0; step < 10 && next != none; ++step) {
        const auto r = w.edges[next].run;
        if (r == none) return none;
        const auto& R = w.runs[r];
        if (is(R)) return r;
        walked += R.length;
        if (walked > through_limit) return none;
        const auto far = R.first == node ? R.last : R.first;
        if (w.nodes[far].kind != Node::Kind::switch_) return none;
        const auto e_far = R.first == node ? R.edges.back() : R.edges.front();
        const int p = port_of(w.nodes[far], e_far);
        if (p != 0 && p != 1) return none;
        node = far;
        next = w.nodes[far].ports[p == 0 ? 1 : 0];
    }
    return none;
}

// Its unit; -1 none.
int line_unit(const Work& w, const std::uint32_t v) {
    const auto r = line_run(w, v, [](const Run& R) { return R.unit >= 0; });
    return r == none ? -1 : w.runs[r].unit;
}

} // namespace

std::size_t humps(const Work& w, const double metres) {
    // The through piece of each slip's switch.
    std::map<std::uint32_t, std::uint32_t> through;
    for (const auto& sp : w.slips) {
        through[sp.lw] = through[sp.le] = sp.level;
        through[sp.dw] = through[sp.de] = sp.cross;
    }
    // The way on from switch v, straight, for one that comes by edge e.
    const auto on = [&](const std::uint32_t v, const std::uint32_t e) -> std::uint32_t {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_) return none;
        const int p = port_of(n, e);
        if (const auto t = through.find(v); t != through.end()) return p == 0 ? t->second : e == t->second ? n.ports[0] : none;
        return p == 0 ? n.ports[1] : p == 1 ? n.ports[0] : none;
    };
    const auto row_past = [&](std::uint32_t v, std::uint32_t e, const int unit) -> std::optional<int> {
        double walked = 0.0;
        for (int step = 0; step < 10; ++step) {
            const auto next = on(v, e);
            if (next == none || w.edges[next].run == none) return std::nullopt;
            const auto& R = w.runs[w.edges[next].run];
            if (R.unit == unit) return std::nullopt;
            if (R.unit >= 0) return w.units[static_cast<std::size_t>(R.unit)].row;
            walked += R.length;
            if (walked > through_limit) return std::nullopt;
            const bool first = R.first == v;
            e = first ? R.edges.back() : R.edges.front();
            v = first ? R.last : R.first;
        }
        return std::nullopt;
    };
    std::size_t sum = 0;
    for (std::size_t u = 0; u < w.units.size(); ++u) {
        const auto& U = w.units[u];
        if (U.s_hi - U.s_lo >= metres) continue;
        std::optional<int> west, east;
        double s_west = 1e300, s_east = -1e300;
        for (const auto r : U.runs) {
            const auto& R = w.runs[r];
            if (R.first == R.last) continue;
            for (const bool first : {true, false}) {
                const auto v = first ? R.first : R.last;
                const double s = w.nodes[v].s;
                const auto row = row_past(v, end_edge(R, v, first), static_cast<int>(u));
                if (!row) continue;
                if (s <= w.nodes[first ? R.last : R.first].s) {
                    if (s < s_west) {
                        s_west = s;
                        west = row;
                    }
                } else if (s > s_east) {
                    s_east = s;
                    east = row;
                }
            }
        }
        if (!west || !east) continue;
        const int a = U.row - *west, b = U.row - *east;
        if (a * b > 0) sum += static_cast<std::size_t>(std::min(std::abs(a), std::abs(b)));
    }
    // A line that goes over a slip's level line to cross it from there, with no stretch of its own on the row
    // over it (Матвеев Курган's 7-3 up over 6 and down again at 17-21): what it goes too far at either end.
    for (const auto& sp : w.slips) {
        if (sp.unit < 0) continue;
        const int level = w.units[static_cast<std::size_t>(sp.unit)].row;
        if (const auto west = row_past(sp.dw, sp.cross, -2)) sum += static_cast<std::size_t>(std::max(0, sp.side * (level + sp.side - *west)));
        if (const auto east = row_past(sp.de, sp.cross, -2)) sum += static_cast<std::size_t>(std::max(0, sp.side * (*east - level + sp.side)));
    }
    return sum;
}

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

void set_slip_lines(Work& w, Slip& sp, const std::uint32_t level, const std::uint32_t crossing) {
    sp.level = level;
    sp.cross = crossing;
    const auto& EL = w.edges[level];
    const auto& ED = w.edges[crossing];
    sp.lw = w.low(EL);
    sp.le = w.high(EL);
    sp.dw = w.low(ED);
    sp.de = w.high(ED);
    // Where the crossing line's low end lies from the level line: over it, a row up.
    const auto& lw = w.nodes[sp.lw];
    const auto& le = w.nodes[sp.le];
    const auto& dw = w.nodes[sp.dw];
    const auto t = unit_vec({lw.x, lw.z}, {le.x, le.z});
    sp.side = cross(t, {dw.x - lw.x, dw.z - lw.z}) >= 0.0 ? +1 : -1;
    w.edges[level].slip_cross = false;
    w.edges[crossing].slip_cross = true;
}

bool slip_ways_cross(const Work& w, const Slip& a, const Slip& b) {
    if (!w.real_edge_pairs) return false;
    const auto ways = [&](const Slip& sp) {
        std::array<std::uint32_t, 2> out{none, none};
        for (const int k : {0, 1})
            if (const auto e = w.nodes[k == 0 ? sp.dw : sp.de].ports[0]; e != none) out[static_cast<std::size_t>(k)] = w.edges[e].run;
        return out;
    };
    const auto of_a = ways(a), of_b = ways(b);
    const auto in = [](const std::array<std::uint32_t, 2>& runs, const std::uint32_t r) { return r != none && (runs[0] == r || runs[1] == r); };
    return std::any_of(w.real_edge_pairs->begin(), w.real_edge_pairs->end(), [&](const auto& p) {
        const auto r1 = w.edges[p.first].run, r2 = w.edges[p.second].run;
        return (in(of_a, r1) && in(of_b, r2)) || (in(of_a, r2) && in(of_b, r1));
    });
}

std::vector<Scissors> scissors(const Work& w) {
    // The switch the way k of a switch leads to, over its joints, and that way's run: a branch of both.
    struct Way {
        std::uint32_t far = none, run = none;
    };
    const auto way = [&](const std::uint32_t v, const int k) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_ || n.ports[0] == none || n.ports[k] == none) return Way{};
        const auto r = w.edges[n.ports[k]].run;
        if (r == none) return Way{};
        const auto& R = w.runs[r];
        const auto far = R.first == v ? R.last : R.first;
        if (far == v || R.length > through_limit || w.nodes[far].kind != Node::Kind::switch_) return Way{};
        if (port_of(w.nodes[far], R.first == v ? R.edges.back() : R.edges.front()) == 0) return Way{};
        return Way{far, r};
    };
    std::vector<Scissors> out;
    std::vector<char> done(w.nodes.size(), 0);
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        if (done[v]) continue;
        const auto a = way(v, 1), b = way(v, 2);
        if (a.far == none || b.far == none || a.far == b.far || done[a.far] || done[b.far]) continue;
        const auto other = [&](const std::uint32_t x) { // where the other branch of the switch there leads
            const auto one = way(x, 1), two = way(x, 2);
            return one.far == v ? two : two.far == v ? one : Way{};
        };
        const auto ua = other(a.far), ub = other(b.far);
        const auto u = ua.far;
        if (u == none || u != ub.far || u == v || done[u]) continue;
        const auto cross_there = [&](const std::uint32_t p, const std::uint32_t q) { return lines_cross(run_line(w, w.runs[p]), run_line(w, w.runs[q])); };
        const bool one = cross_there(a.run, ub.run);
        if (one == cross_there(b.run, ua.run)) continue;
        Scissors sc;
        if (one) sc = {{v, b.far, a.far, u}, {b.run, ua.run}, {a.run, ub.run}};
        else sc = {{v, a.far, b.far, u}, {a.run, ub.run}, {b.run, ua.run}};
        // Straight on over the crossing at two of its switches or more: a line goes that way (Нижневолжск's 36-28), or
        // it is a double slip (find_slips).
        int over = 0;
        for (const auto x : sc.at) {
            const auto& n = w.nodes[x];
            const auto stem = leaving(w, n.ports[0], x, 8.0);
            const auto turn = [&](const int k) {
                const auto d = leaving(w, n.ports[k], x, 8.0);
                return stem[0] * d[0] + stem[1] * d[1]; // -1: straight on
            };
            const auto r = w.edges[n.ports[1]].run;
            const int by = r == sc.across[0] || r == sc.across[1] ? 1 : 2;
            if (turn(by) < turn(3 - by)) ++over;
        }
        if (over > 1) continue;
        for (const auto x : sc.at) done[x] = 1;
        out.push_back(sc);
    }
    return out;
}

std::vector<BentScissors> bent_scissors(const Work& w) {
    std::vector<BentScissors> out;
    for (const auto& sc : scissors(w))
        for (const int k : {0, 1}) {
            const auto a = sc.at[static_cast<std::size_t>(2 * k)], b = sc.at[static_cast<std::size_t>(2 * k + 1)];
            if (w.nodes[a].row == w.nodes[b].row && !w.on_track.contains(a) && !w.on_track.contains(b)) continue;
            const auto over = [&](const std::uint32_t v) {
                const auto r = w.edges[w.nodes[v].ports[1]].run;
                return r == sc.across[0] || r == sc.across[1];
            };
            if (over(a) == over(b)) continue;
            const auto v = over(a) ? a : b;
            if (main_port(w, v) != 0 || (v < w.street_side.size() && w.street_side[v] != 0)) continue;
            out.push_back({v, over(a) ? b : a, {sc.along[static_cast<std::size_t>(k)], sc.across[0], sc.across[1]}});
        }
    return out;
}

void find_slips(Work& w) {
    w.slips.clear();
    for (auto& e : w.edges) e.slip_cross = e.slip_curve = false;
    constexpr double piece_max = 45.0; // a slip's pieces: about 21 m (1/9), never a crossover's
    // The switch a switch's branch k leads to directly, by a short piece.
    const auto branch_far = [&](const std::uint32_t v, const int k) -> std::uint32_t {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_ || n.ports[0] == none || n.ports[k] == none) return none;
        const auto& E = w.edges[n.ports[k]];
        if (E.a == E.b || E.length > piece_max) return none;
        const auto f = w.other(E, v);
        return w.nodes[f].kind == Node::Kind::switch_ ? f : none;
    };
    const auto piece = [&](const std::uint32_t a, const std::uint32_t b) -> std::uint32_t {
        for (const int k : {1, 2})
            if (branch_far(a, k) == b) return w.nodes[a].ports[k];
        return none;
    };
    const auto leads_to = [&](const std::uint32_t x, const std::uint32_t p, const std::uint32_t q) {
        const auto f1 = branch_far(x, 1), f2 = branch_far(x, 2);
        return (f1 == p && f2 == q) || (f1 == q && f2 == p);
    };
    // The branch that goes on straight from the stem (the other turns off).
    const auto straight = [&](const std::uint32_t v) -> std::uint32_t {
        const auto& n = w.nodes[v];
        const auto s0 = leaving(w, n.ports[0], v, 8.0);
        double best = 2.0;
        std::uint32_t out = none;
        for (const int k : {1, 2}) {
            const auto d = leaving(w, n.ports[k], v, 8.0);
            const double dot = s0[0] * d[0] + s0[1] * d[1]; // -1: straight on
            if (dot < best) {
                best = dot;
                out = n.ports[k];
            }
        }
        return out;
    };
    std::vector<char> taken(w.nodes.size(), 0);
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        if (taken[v]) continue;
        const auto a = branch_far(v, 1), b = branch_far(v, 2);
        if (a == none || b == none || a == b || a == v || b == v) continue;
        // The fourth switch: the other end of a's branches; b's lead to it too.
        std::uint32_t u = none;
        for (const int k : {1, 2})
            if (const auto f = branch_far(a, k); f != none && f != v) u = f;
        if (u == none || u == a || u == b || taken[u] || taken[a] || taken[b]) continue;
        if (!leads_to(a, v, u) || !leads_to(b, v, u) || !leads_to(u, a, b)) continue;
        const auto va = piece(v, a), vb = piece(v, b), ua = piece(u, a), ub = piece(u, b);
        // The pair of opposite pieces that cross on site is its centre.
        const bool x1 = lines_cross(w.edges[va].line, w.edges[ub].line);
        const bool x2 = lines_cross(w.edges[vb].line, w.edges[ua].line);
        if (x1 == x2) continue;
        const auto p1 = x1 ? va : vb, p2 = x1 ? ub : ua;
        // A double slip's crossing pieces go straight on at all four switches;
        // a scissors crossover's turn off (its straight pieces are its tracks).
        bool slip = true;
        for (const auto x : {v, a, b, u}) {
            const auto st = straight(x);
            slip = slip && (st == p1 || st == p2);
        }
        if (!slip) continue;
        // The level line: the through piece along the station's way there
        // (the long runs passing near), the other one crosses it.
        const std::array<double, 2> centre{(w.nodes[v].x + w.nodes[a].x + w.nodes[b].x + w.nodes[u].x) / 4,
                                           (w.nodes[v].z + w.nodes[a].z + w.nodes[b].z + w.nodes[u].z) / 4};
        std::array<double, 2> axis{0.0, 0.0};
        for (const auto& R : w.runs) {
            if (!R.body) continue;
            const auto l = run_line(w, R);
            double best = 1e300;
            std::array<double, 2> t{};
            for (std::size_t i = 1; i < l.size(); ++i) {
                const double dx = l[i][0] - l[i - 1][0], dz = l[i][1] - l[i - 1][1];
                const double len2 = dx * dx + dz * dz;
                if (len2 <= 0.0) continue;
                const double f = std::clamp(((centre[0] - l[i - 1][0]) * dx + (centre[1] - l[i - 1][1]) * dz) / len2, 0.0, 1.0);
                const double d = std::hypot(l[i - 1][0] + dx * f - centre[0], l[i - 1][1] + dz * f - centre[1]);
                if (d < best) {
                    best = d;
                    t = unit_vec(l[i - 1], l[i]);
                }
            }
            if (best > 60.0) continue;
            const double wt = 1.0 / (1.0 + best / 10.0);
            if (axis[0] * t[0] + axis[1] * t[1] < 0.0) t = {-t[0], -t[1]};
            axis = {axis[0] + wt * t[0], axis[1] + wt * t[1]};
        }
        const auto way = [&](const std::uint32_t e) { return unit_vec(w.edges[e].line.front(), w.edges[e].line.back()); };
        std::uint32_t level = p1, crossing = p2;
        if (axis[0] != 0.0 || axis[1] != 0.0) {
            const double t1 = std::abs(cross(axis, way(p1))) / std::hypot(axis[0], axis[1]);
            const double t2 = std::abs(cross(axis, way(p2))) / std::hypot(axis[0], axis[1]);
            if (t2 < t1) std::swap(level, crossing);
        }
        Slip sp;
        // The other two pieces: the slip's curves.
        int k = 0;
        for (const auto e : {va, vb, ua, ub})
            if (e != p1 && e != p2 && k < 2) sp.curves[k++] = e;
        set_slip_lines(w, sp, level, crossing);
        sp.s_lo = std::min({w.nodes[v].s, w.nodes[a].s, w.nodes[b].s, w.nodes[u].s});
        sp.s_hi = std::max({w.nodes[v].s, w.nodes[a].s, w.nodes[b].s, w.nodes[u].s});
        for (const auto c : sp.curves)
            if (c != none) w.edges[c].slip_curve = true;
        for (const auto x : {v, a, b, u}) taken[x] = 1;
        w.slips.push_back(sp);
    }
}

double row_energy(const Work& w, const Work* rows_from) {
    // A unit's row: its own, or the other way's unit's that holds its first run.
    const auto row_of = [&](const int u) {
        const auto& U = w.units[static_cast<std::size_t>(u)];
        if (rows_from && !U.runs.empty() && U.runs.front() < rows_from->runs.size()) {
            const int o = rows_from->runs[U.runs.front()].unit;
            if (o >= 0 && static_cast<std::size_t>(o) < rows_from->units.size()) return rows_from->units[static_cast<std::size_t>(o)].row;
        }
        return U.row;
    };
    double sum = 0.0;
    for (const auto& r : w.relations) {
        const int gap = row_of(r.above) - row_of(r.below) - 1;
        if (gap > 0) sum += static_cast<double>(gap) * gap / std::pow(1.0 + r.distance / 6.0, 2.0);
    }
    return sum;
}

// Each platform's side, from the ground (dispatchers 2026-12-24: «сделаны
// криво», bars on the wrong side and over the next track): the TDB's items
// do not say it (Kuban's: the same flags on every one), the room beside the
// track does. A platform stands where the next track is far: at every 20 m
// of it the nearest track to its left and to its right (lines within 35° of
// its own, their nearest point within 15 m along it and 2.5-40 m across);
// the side whose median room is 7 m or more and the other's less (an island
// 4 m wide with its clearances, a side platform's edge), or the roomier by
// half a metre where both have room. Left of the way s grows is above on the
// diagram (the rows' relations: rows.cpp, unit_point's tangent).
void platform_sides(Work& w) {
    const Slice& sl = *w.slice;
    w.platform_places.assign(sl.platforms.size(), {});
    struct Seg {
        std::uint32_t edge;
        std::array<double, 2> a, b;
    };
    std::vector<Seg> segs;
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& L = w.edges[e].line;
        for (std::size_t i = 1; i < L.size(); ++i) segs.push_back({e, L[i - 1], L[i]});
    }
    constexpr double far_away = 1e9;
    const auto median = [](std::vector<double> v) {
        if (v.empty()) return far_away;
        const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
        std::nth_element(v.begin(), mid, v.end());
        return *mid;
    };
    for (std::size_t pi = 0; pi < sl.platforms.size(); ++pi) {
        const auto& P = sl.platforms[pi];
        auto& place = w.platform_places[pi];
        std::vector<double> left, right;
        std::map<int, double> unit_metres;
        double s_lo = 1e300, s_hi = -1e300;
        for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
            const auto& E = w.edges[e];
            if (E.a == E.b || E.slice_edge == none || E.line.size() < 2) continue;
            const auto& se = sl.edges[E.slice_edge];
            const double pa = se.from + E.from, pb = se.from + E.to; // along the TDB piece at a and b
            if (std::abs(pb - pa) < 1e-9) continue;
            double total = 0.0;
            for (std::size_t i = 1; i < E.line.size(); ++i) total += std::hypot(E.line[i][0] - E.line[i - 1][0], E.line[i][1] - E.line[i - 1][1]);
            const double sa = w.nodes[E.a].s, sb = w.nodes[E.b].s;
            const double way = sb >= sa ? 1.0 : -1.0; // s grows along the line (a to b) or against it
            for (const auto& span : P.spans) {
                if (span.tdb != se.tdb) continue;
                const double lo = std::max(span.from, std::min(pa, pb)), hi = std::min(span.to, std::max(pa, pb));
                if (hi <= lo) continue;
                const double f0 = (lo - pa) / (pb - pa), f1 = (hi - pa) / (pb - pa); // from a
                s_lo = std::min({s_lo, sa + (sb - sa) * f0, sa + (sb - sa) * f1});
                s_hi = std::max({s_hi, sa + (sb - sa) * f0, sa + (sb - sa) * f1});
                if (E.run != none && w.runs[E.run].unit >= 0) unit_metres[w.runs[E.run].unit] += hi - lo;
                const int samples = std::max(1, static_cast<int>(std::ceil((hi - lo) / 20.0)));
                for (int k = 0; k < samples; ++k) {
                    const double f = std::min(f0, f1) + std::abs(f1 - f0) * (k + 0.5) / samples;
                    const double d = f * total;
                    const auto p = along_line(E.line, d);
                    auto t = unit_vec(along_line(E.line, std::max(0.0, d - 2.0)), along_line(E.line, std::min(total, d + 2.0)));
                    t = {t[0] * way, t[1] * way};
                    double to_left = far_away, to_right = far_away;
                    for (const auto& g : segs) {
                        if (g.edge == e) continue;
                        const double dx = g.b[0] - g.a[0], dz = g.b[1] - g.a[1];
                        const double l = std::hypot(dx, dz);
                        if (l < 1e-6 || std::abs((dx * t[0] + dz * t[1]) / l) < 0.82) continue; // within 35°
                        const double along = ((p[0] - g.a[0]) * dx + (p[1] - g.a[1]) * dz) / (l * l);
                        const double u = along < 0.0 ? 0.0 : along > 1.0 ? 1.0 : along;
                        const std::array<double, 2> q{g.a[0] + dx * u, g.a[1] + dz * u};
                        const std::array<double, 2> pq{q[0] - p[0], q[1] - p[1]};
                        if (std::abs(pq[0] * t[0] + pq[1] * t[1]) > 15.0) continue;
                        const double c = cross(t, pq);
                        if (c >= 2.5 && c <= 40.0) to_left = std::min(to_left, c);
                        if (c <= -2.5 && c >= -40.0) to_right = std::min(to_right, -c);
                    }
                    left.push_back(to_left);
                    right.push_back(to_right);
                }
            }
        }
        if (unit_metres.empty()) continue;
        place.unit = std::max_element(unit_metres.begin(), unit_metres.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
        place.s_lo = s_lo;
        place.s_hi = s_hi;
        const double l = median(left), r = median(right);
        constexpr double room = 7.0; // metres to the next track's centre
        if (l >= room && r < room) place.side = +1;
        else if (r >= room && l < room) place.side = -1;
        else if (l >= room && r >= room && std::abs(l - r) > 0.5) place.side = l > r ? +1 : -1;
        place.room = place.side > 0 ? l : place.side < 0 ? r : 0.0;
    }
}

namespace {

double overlap_of(const double a0, const double a1, const double b0, const double b1) { return std::min(a1, b1) - std::max(a0, b0); }

} // namespace

std::vector<PlatformFacing> platform_facing(const Work& w) {
    const std::size_t P = w.platform_places.size();
    std::vector<PlatformFacing> f(P);
    if (P == 0) return f;
    int lo_all = 1 << 30, hi_all = -(1 << 30);
    for (const auto& u : w.units) {
        lo_all = std::min(lo_all, u.row);
        hi_all = std::max(hi_all, u.row);
    }
    const double middle = (lo_all + hi_all) / 2.0;
    // The rows from `row` to the next line the `way` way along s0..s1 (0: none); its units there.
    const auto next_line = [&](const int row, const int way, const double s0, const double s1, std::vector<int>* units) {
        const double need = std::min(10.0, (s1 - s0) / 3.0);
        int best = 0;
        for (const auto& u : w.units) {
            const int d = (u.row - row) * way;
            if (d <= 0 || (best != 0 && d >= best)) continue;
            if (overlap_of(u.s_lo, u.s_hi, s0, s1) >= need) best = d;
        }
        if (units && best > 0)
            for (std::size_t u = 0; u < w.units.size(); ++u)
                if ((w.units[u].row - row) * way == best && overlap_of(w.units[u].s_lo, w.units[u].s_hi, s0, s1) >= need)
                    units->push_back(static_cast<int>(u));
        return best;
    };
    for (std::size_t i = 0; i < P; ++i) {
        const auto& pp = w.platform_places[i];
        if (pp.unit < 0 || static_cast<std::size_t>(pp.unit) >= w.units.size() || pp.s_hi < pp.s_lo) continue;
        f[i].valid = true;
        f[i].row = w.units[static_cast<std::size_t>(pp.unit)].row;
        f[i].side = pp.side;
    }
    for (std::size_t i = 0; i < P; ++i)
        for (std::size_t j = i + 1; j < P; ++j) {
            const auto& a = w.platform_places[i];
            const auto& b = w.platform_places[j];
            if (!f[i].valid || !f[j].valid || a.side != 0 || b.side != 0 || f[i].side != 0 || f[j].side != 0) continue;
            if (std::abs(f[i].row - f[j].row) != 1 || overlap_of(a.s_lo, a.s_hi, b.s_lo, b.s_hi) <= 0.0) continue;
            f[i].side = f[j].row > f[i].row ? +1 : -1;
            f[j].side = -f[i].side;
        }
    for (std::size_t i = 0; i < P; ++i) {
        if (!f[i].valid) continue;
        const auto& pp = w.platform_places[i];
        if (f[i].side == 0) {
            const bool up = next_line(f[i].row, +1, pp.s_lo, pp.s_hi, nullptr) != 1, down = next_line(f[i].row, -1, pp.s_lo, pp.s_hi, nullptr) != 1;
            f[i].side = up != down ? (up ? +1 : -1) : f[i].row >= middle ? +1 : -1;
        }
        f[i].rows = next_line(f[i].row, f[i].side, pp.s_lo, pp.s_hi, &f[i].faces);
    }
    return f;
}

// An island's platform (close_platform_gaps, wide_islands): one facing a platform on the line it
// faces, which faces back across the same gap, within 30 m of it along the station.
bool island_at(const Work& w, const std::vector<PlatformFacing>& f, const std::size_t i) {
    if (!f[i].valid || f[i].rows <= 0) return false;
    const auto& a = w.platform_places[i];
    for (std::size_t j = 0; j < f.size(); ++j) {
        if (j == i || !f[j].valid || f[j].side != -f[i].side || f[j].rows != f[i].rows) continue;
        const auto& b = w.platform_places[j];
        if (std::find(f[i].faces.begin(), f[i].faces.end(), b.unit) == f[i].faces.end()) continue;
        if (overlap_of(a.s_lo, a.s_hi, b.s_lo, b.s_hi) >= -30.0) return true;
    }
    return false;
}

std::size_t wide_islands(const Work& w) {
    const auto f = platform_facing(w);
    std::size_t n = 0;
    for (std::size_t i = 0; i < f.size(); ++i)
        if (f[i].valid && f[i].rows > 1 && island_at(w, f, i)) ++n;
    return n;
}

// Each platform's bar (dispatchers 2026-12-24, «сделаны криво», then: «одна
// островная - одна линия», no row kept for a bar, the bars in the gaps the
// rows leave; then «на схеме 3, 4 путь без платформ»: a thin bar alone in the
// middle of a gap of two rows read as nobody's). Along its track's line, on
// its side, facing the next line that way (platform_facing). An island: the
// platforms facing each other from two lines with no line between, two rows
// apart at most, with every platform on those two lines facing the other
// within 30 m of them along the station; its bars one bar island_bar thick in
// the middle of the gap (testers 2026-12-24: «слишком широкие платформы
// получились посередине, сделай их более узкими»): its edges platform_margin
// of a row off each line in a gap of one row, 0.72 in a gap of two (where
// close_platform_gaps could not bring them a row apart). Any other platform a side one, and
// so is each of an island's in a wider gap (one close_platform_gaps could not
// close): its bar platform_bar thick, its near edge platform_margin off its
// line. The labels of a line with a bar near them go to its other side
// (labels.cpp, label_items).
void place_platforms(Work& w) {
    const std::size_t P = w.platform_places.size();
    if (P == 0) return;
    const auto facing = platform_facing(w);
    std::vector<char> valid(P, 0), has_target(P, 0);
    std::vector<int> side(P, 0), row(P, 0), target(P, 0);
    for (std::size_t i = 0; i < P; ++i) {
        auto& pp = w.platform_places[i];
        pp.placed = false;
        pp.island = -1;
        if (!facing[i].valid) continue;
        valid[i] = 1;
        row[i] = facing[i].row;
        side[i] = facing[i].side;
        if (facing[i].rows > 0) {
            target[i] = row[i] + side[i] * facing[i].rows;
            has_target[i] = 1;
        }
    }
    // The platforms facing the same two lines, within 30 m of one another along the station.
    std::vector<std::size_t> parent(P);
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    const auto find = [&](std::size_t x) {
        while (parent[x] != x) x = parent[x] = parent[parent[x]];
        return x;
    };
    const auto lower = [&](const std::size_t i) { return std::min(row[i], target[i]); };
    const auto upper = [&](const std::size_t i) { return std::max(row[i], target[i]); };
    for (std::size_t i = 0; i < P; ++i)
        for (std::size_t j = i + 1; j < P; ++j) {
            if (!valid[i] || !valid[j] || !has_target[i] || !has_target[j]) continue;
            if (lower(i) != lower(j) || upper(i) != upper(j)) continue;
            const auto& a = w.platform_places[i];
            const auto& b = w.platform_places[j];
            if (overlap_of(a.s_lo, a.s_hi, b.s_lo, b.s_hi) >= -30.0) parent[find(i)] = find(j);
        }
    // An island where such a group stands on both lines.
    std::map<std::size_t, std::pair<bool, bool>> lines_of; // the group: on its lower line, on its upper
    for (std::size_t i = 0; i < P; ++i) {
        if (!valid[i] || !has_target[i]) continue;
        auto& on = lines_of[find(i)];
        (row[i] == lower(i) ? on.first : on.second) = true;
    }
    constexpr int widest = 2; // an island's gap, rows (close_platform_gaps)
    std::map<std::size_t, int> island_of;
    for (std::size_t i = 0; i < P; ++i) {
        if (!valid[i]) continue;
        auto& pp = w.platform_places[i];
        pp.placed = true;
        pp.row = row[i];
        if (has_target[i]) {
            const auto group = find(i);
            const auto& on = lines_of[group];
            if (on.first && on.second && upper(i) - lower(i) <= widest) {
                const double middle = (lower(i) + upper(i)) / 2.0;
                pp.y0 = middle - island_bar / 2;
                pp.y1 = middle + island_bar / 2;
                pp.island = island_of.try_emplace(group, static_cast<int>(island_of.size())).first->second;
                continue;
            }
        }
        pp.y0 = side[i] > 0 ? row[i] + platform_margin : row[i] - platform_margin - platform_bar;
        pp.y1 = pp.y0 + platform_bar;
    }
}

// A platform's gap, its line and the next line on its side (platform_facing), at most
// two rows (dispatchers 2026-12-24, «между 2 и 3 путём междупутье всё ещё большое»:
// Краснодар-1's island between 2 and 3 three rows high, 2 held up by the lines of the
// park east of it, 3 on the station's tracks under it; the labels that do not fit an
// island's gap go on its bar with their backing). After the rows: a block of units
// moved a row toward the gap's other line, the platform's line or the lines it faces;
// with it every unit it pushes the way it moves (no row to spare), and every unit it
// would leave behind badly: a neighbour a row off the other way overlapping it along a
// platform (or 30 m of one), a neighbour two rows off with a platform between, or one
// this pass already put a row from it. A neighbour a row off elsewhere may get one empty
// row. Of the blocks that keep the lowest and the highest row and lower the platforms'
// rows over two (summed), the one leaving the least length of such rows behind, then the
// smallest; again while one does (32 times at most).
// With island_most 1 (testers 2026-12-24: «слишком широкие платформы получились посередине»):
// an island's gap, a platform facing a platform on the line it faces (facing back across the
// same gap, within 30 m of it along the station), one row at most, any other platform's two.
std::optional<Work> close_platform_gaps(const Work& from, PlatformGapMoves& moves, const int island_most) {
    moves = {};
    constexpr int most = 2;
    const auto limit = [&](const std::vector<PlatformFacing>& f, const std::size_t i) {
        return island_most < most && island_at(from, f, i) ? std::max(island_most, 1) : most;
    };
    const auto excess = [&](const std::vector<PlatformFacing>& f, std::size_t* count) {
        std::size_t sum = 0;
        for (std::size_t i = 0; i < f.size(); ++i) {
            if (!f[i].valid) continue;
            const int cap = limit(f, i);
            if (f[i].rows > cap) {
                sum += static_cast<std::size_t>(f[i].rows - cap);
                if (count) ++*count;
            }
        }
        return sum;
    };
    auto facing = platform_facing(from);
    std::size_t measure = excess(facing, &moves.wide);
    if (measure == 0) return std::nullopt;
    Work w = from;
    const std::size_t U = w.units.size();
    std::vector<std::vector<std::pair<int, int>>> ups(U), downs(U); // (unit, gap)
    for (const auto& d : w.dag) {
        ups[static_cast<std::size_t>(d.below)].emplace_back(d.above, d.gap);
        downs[static_cast<std::size_t>(d.above)].emplace_back(d.below, d.gap);
    }
    const auto along_platform = [&](const double s0, const double s1) {
        for (const auto& q : w.platform_places)
            if (q.unit >= 0 && overlap_of(s0, s1, q.s_lo - 30.0, q.s_hi + 30.0) > 0.0) return true;
        return false;
    };
    std::set<std::pair<int, int>> opened; // (lower, upper): a row put between them by this pass
    std::vector<char> in(U, 0);
    // What a block (`in`) moving `dir` leaves behind: the unit that must come with it (the
    // longest alongside of those left badly; -1 none), the length of the rows it puts between
    // neighbours, and those neighbours (lower, upper).
    struct Behind {
        int worst = -1;
        double length = 0.0;
        std::vector<std::pair<int, int>> pairs;
    };
    std::map<std::pair<int, int>, int> beside; // (lower, upper): a platform between them, the rows its gap may have
    const auto behind = [&](const std::vector<int>& block, const int dir) {
        Behind b;
        double worst_length = -1.0;
        for (const int x : block) {
            const auto xs = static_cast<std::size_t>(x);
            for (const auto& link : dir > 0 ? downs[xs] : ups[xs]) {
                const int y = link.first;
                const auto ys = static_cast<std::size_t>(y);
                if (in[ys]) continue;
                const int apart = std::abs(w.units[xs].row - w.units[ys].row);
                const std::pair<int, int> pair = dir > 0 ? std::pair<int, int>{y, x} : std::pair<int, int>{x, y};
                const double s0 = std::max(w.units[xs].s_lo, w.units[ys].s_lo), s1 = std::min(w.units[xs].s_hi, w.units[ys].s_hi);
                const double length = std::max(0.0, s1 - s0);
                bool bad = false;
                if (const auto cap = beside.find(pair); cap != beside.end() || opened.contains(pair)) {
                    bad = apart >= (cap != beside.end() ? cap->second : most);
                } else if (apart == 1) {
                    if (along_platform(s0, s1)) {
                        bad = true;
                    } else {
                        b.length += length;
                        b.pairs.push_back(pair);
                    }
                }
                if (bad && length > worst_length) {
                    worst_length = length;
                    b.worst = y;
                }
            }
        }
        return b;
    };
    std::vector<int> block, best;
    for (int round = 0; round < 32 && measure > 0; ++round) {
        int lo_all = 1 << 30, hi_all = -(1 << 30);
        for (const auto& u : w.units) {
            lo_all = std::min(lo_all, u.row);
            hi_all = std::max(hi_all, u.row);
        }
        beside.clear();
        for (std::size_t i = 0; i < facing.size(); ++i) {
            if (!facing[i].valid) continue;
            const int own = w.platform_places[i].unit;
            const int cap = limit(facing, i);
            for (const int u : facing[i].faces) {
                const auto [it, fresh] = beside.try_emplace(std::pair<int, int>{facing[i].side > 0 ? own : u, facing[i].side > 0 ? u : own}, cap);
                if (!fresh) it->second = std::min(it->second, cap);
            }
        }
        best.clear();
        int best_dir = 0;
        double best_length = 0.0;
        for (std::size_t i = 0; i < facing.size(); ++i) {
            if (!facing[i].valid || facing[i].rows <= limit(facing, i)) continue;
            const int own = w.platform_places[i].unit;
            for (const bool own_moves : {true, false}) {
                const std::vector<int> start = own_moves ? std::vector<int>{own} : facing[i].faces;
                const std::vector<int> fixed = own_moves ? facing[i].faces : std::vector<int>{own};
                const int dir = own_moves ? facing[i].side : -facing[i].side;
                std::fill(in.begin(), in.end(), 0);
                block.clear();
                const auto add = [&](const int u) {
                    if (in[static_cast<std::size_t>(u)]) return;
                    in[static_cast<std::size_t>(u)] = 1;
                    block.push_back(u);
                };
                for (const int u : start) add(u);
                for (int grow = 0; grow < 8; ++grow) {
                    // Every unit it pushes: the way it moves with no row to spare, and so on.
                    for (std::size_t k = 0; k < block.size(); ++k) {
                        const auto x = static_cast<std::size_t>(block[k]);
                        for (const auto& link : dir > 0 ? ups[x] : downs[x]) {
                            const auto z = static_cast<std::size_t>(link.first);
                            if (!in[z] && (w.units[z].row - w.units[x].row) * dir <= link.second) add(link.first);
                        }
                    }
                    bool ok = true;
                    for (const int u : fixed) ok = ok && !in[static_cast<std::size_t>(u)];
                    for (const int x : block) {
                        const int r = w.units[static_cast<std::size_t>(x)].row + dir;
                        ok = ok && r >= lo_all && r <= hi_all;
                    }
                    // A tail or a curve not joined (soft_joins) no further from its line than 6 rows.
                    for (const auto& [f, l] : w.soft_links) {
                        const auto fs = static_cast<std::size_t>(f), ls = static_cast<std::size_t>(l);
                        if (in[fs] == in[ls]) continue;
                        const int was = std::abs(w.units[fs].row - w.units[ls].row);
                        const int now = std::abs(w.units[fs].row + (in[fs] ? dir : 0) - w.units[ls].row - (in[ls] ? dir : 0));
                        ok = ok && now <= std::max(was, 6);
                    }
                    if (!ok) break; // more units in it would not mend that
                    const Behind b = behind(block, dir);
                    if (b.worst >= 0) {
                        add(b.worst);
                        continue;
                    }
                    for (const int x : block) w.units[static_cast<std::size_t>(x)].row += dir;
                    const std::size_t after = excess(platform_facing(w), nullptr);
                    for (const int x : block) w.units[static_cast<std::size_t>(x)].row -= dir;
                    if (after < measure &&
                        (best.empty() || b.length < best_length - 1e-6 || (b.length < best_length + 1e-6 && block.size() < best.size()))) {
                        best = block;
                        best_dir = dir;
                        best_length = b.length;
                    }
                    break;
                }
            }
        }
        if (best.empty()) break;
        std::fill(in.begin(), in.end(), 0);
        for (const int x : best) in[static_cast<std::size_t>(x)] = 1;
        for (const auto& pair : behind(best, best_dir).pairs) opened.insert(pair);
        for (const int x : best) w.units[static_cast<std::size_t>(x)].row += best_dir;
        facing = platform_facing(w);
        measure = excess(facing, nullptr);
        ++moves.moves;
    }
    for (std::size_t i = 0; i < facing.size(); ++i)
        if (facing[i].valid && facing[i].rows > limit(facing, i)) ++moves.left;
    if (moves.moves == 0) return std::nullopt;
    return w;
}

void name_unit(const Work& w, Unit& u) {
    u.track = -1;
    u.main = false;
    double best = 0.0;
    for (const auto ri : u.runs) {
        const auto& r = w.runs[ri];
        if (r.track < 0) continue;
        const bool main = w.slice->tracks[static_cast<std::size_t>(r.track)].main;
        const double score = r.length + (main ? 1e6 : 0.0);
        if (score > best) {
            best = score;
            u.track = r.track;
            u.main = main;
        }
    }
}

void assign_rows(Work& w) {
    if (w.options.cancel && w.options.cancel->load(std::memory_order_relaxed)) throw Cancelled();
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
    // A shorter run in line with a body all along (a level piece between a
    // double slip and a switch, shorter than a body) is the body's line too:
    // it joins its unit, and the walks go on from it.
    constexpr double in_line_length = 40.0;
    // With soft_joins (dispatchers 2026-12-24, «Что происходит с междупутьем?»:
    // on Краснодар-1 42-43 and the fan 25-27, short groups at the east end,
    // held their rows between 1, 4 and 28 across the whole station): a line is
    // not joined through a dead end's tail (a body ending at a stop) or a piece
    // that curves away (in line over its first 60 m only), nor at a double
    // slip's switch. The tail or the curve is a unit of its own, drawn on the
    // line's row where its relations allow (the descent below), and the line no
    // longer takes its relations: the line may step a row at that switch.
    // (tail or curve's run, line's run)
    std::set<std::pair<std::uint32_t, std::uint32_t>> soft_runs;
    std::vector<char> slip_node(w.nodes.size(), 0);
    for (const auto& sp : w.slips)
        for (const auto v : {sp.lw, sp.le, sp.dw, sp.de})
            if (v < slip_node.size()) slip_node[v] = 1;
    bool grown = true;
    for (int pass = 0; pass < 4 && grown; ++pass) {
    grown = false;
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
                // Never through a double slip's crossing line: it is drawn across, not level.
                if (w.edges[next].slip_cross) break;
                auto& R2 = w.runs[r2];
                const auto near_node = R2.first == node ? R2.first : R2.last;
                if (!R2.body && R2.length >= in_line_length && R2.first != R2.last && stray(w, R, v, R2, near_node, R2.length) < 2.5) {
                    R2.body = true;
                    grown = true;
                }
                if (R2.body) {
                    const std::array<double, 2> at{w.nodes[near_node].x, w.nodes[near_node].z};
                    const auto far_node = near_node == R2.first ? R2.last : R2.first;
                    const std::array<double, 2> beyond{w.nodes[far_node].x, w.nodes[far_node].z};
                    const double lat = lateral_past_end(w, R, v, at);
                    const double lat2 = lateral_past_end(w, R, v, beyond);
                    // In line at its far end, or over its first 60 m (a line
                    // that curves away further on, toward a stretch).
                    const bool far_in_line = std::abs(lat2) < 6.0 + R2.length * 0.01;
                    const bool in_line = far_in_line || stray(w, R, v, R2, near_node, 60.0) < 3.0;
                    const auto a = find(ri), b = find(r2);
                    if (a != b && std::abs(lat) < 2.5 && in_line && overlap_ok(a, b)) {
                        const auto own_far = first_end ? R.last : R.first;
                        const bool tail2 = w.nodes[far_node].kind == Node::Kind::end, tail1 = w.nodes[own_far].kind == Node::Kind::end;
                        // Seen from either side the same: R2's far end off R's line, or R's off R2's.
                        const bool back_in_line =
                            !w.soft_joins ||
                            std::abs(lateral_past_end(w, R2, near_node, {w.nodes[own_far].x, w.nodes[own_far].z})) < 6.0 + R.length * 0.01;
                        const bool joined = w.joined_runs.contains({ri, r2}) || w.joined_runs.contains({r2, ri});
                        if (w.soft_joins && !joined && !slip_node[v] && !slip_node[near_node] && (tail1 || tail2 || !far_in_line || !back_in_line)) {
                            if (tail2 || (!tail1 && !far_in_line)) soft_runs.emplace(r2, ri);
                            else soft_runs.emplace(ri, r2);
                        } else {
                            parent[a] = b;
                            members[b].insert(members[b].end(), members[a].begin(), members[a].end());
                            members[a].clear();
                        }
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
    }
    // A double slip's level line goes straight on through it, whatever the two lines at its sides are
    // (Околицы 2026-12-28: 43 and 64 at 122-110, two tracks; the slip drawn as a crossover then, and its
    // other line, 128-112, over the first one a second time, where nothing crosses it on site).
    // Where no line runs on from it, its other line is the level one.
    if (w.join_slips)
        for (auto& sp : w.slips) {
            const auto body = [&](const std::uint32_t v) { return line_run(w, v, [](const Run& R) { return R.body; }); };
            auto west = body(sp.lw), east = body(sp.le);
            if (west == none && east == none) {
                west = body(sp.dw);
                east = body(sp.de);
                if (west == none && east == none) continue;
                set_slip_lines(w, sp, sp.cross, sp.level);
            }
            if (west == none || east == none) continue;
            const auto a = find(west), b = find(east);
            if (a == b || !overlap_ok(a, b)) continue;
            parent[a] = b;
            members[b].insert(members[b].end(), members[a].begin(), members[a].end());
            members[a].clear();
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
    for (auto& u : w.units) name_unit(w, u);
    // The tails and curves not joined (soft_joins): their units, and their lines'.
    w.soft_links.clear();
    w.soft_link_runs.clear();
    for (const auto& [f, l] : soft_runs) {
        const int uf = w.runs[f].unit, ul = w.runs[l].unit;
        if (uf < 0 || ul < 0 || uf == ul) continue;
        if (std::find(w.soft_links.begin(), w.soft_links.end(), std::pair<int, int>{uf, ul}) != w.soft_links.end()) continue;
        w.soft_links.emplace_back(uf, ul);
        w.soft_link_runs.emplace_back(f, l);
    }

    // Each double slip's level line: its unit, one line through the slip.
    // Where the lines on its two sides are two units (a line that turns away
    // behind it), or no line runs through it, the slip is no symbol: its
    // switches go by the geometry.
    for (auto& sp : w.slips) {
        const int uw = line_unit(w, sp.lw), ue = line_unit(w, sp.le);
        sp.unit = uw >= 0 && ue >= 0 && uw != ue ? -1 : uw >= 0 ? uw : ue;
    }
    for (auto& sp : w.slips)
        if (sp.unit < 0) {
            w.edges[sp.cross].slip_cross = false;
            for (const auto c : sp.curves)
                if (c != none) w.edges[c].slip_curve = false;
        }
    w.slips.erase(std::remove_if(w.slips.begin(), w.slips.end(), [](const Slip& sp) { return sp.unit < 0; }), w.slips.end());

    // Relations: who is above whom where both run, by the geometry.
    const std::size_t U = w.units.size();
    w.relations.clear();
    struct Candidate {
        int below, above;
        double distance, strength;
        bool weak;
        int gap = 1;
        std::uint32_t cut = none; // a unit past a cut (below): the cut, the unit
        int past = -1;
    };
    std::vector<Candidate> candidates;
    w.past_cut.clear();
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
            // A wye's apex: its branches lead off along the station one each
            // way (slice.cpp), side by side nowhere.
            const auto f1 = w.other(w.edges[n.ports[1]], v), f2 = w.other(w.edges[n.ports[2]], v);
            if ((w.nodes[f1].s - n.s) * (w.nodes[f2].s - n.s) < 0.0) continue;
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
    // A stretch goes on past its cut on the cut's row (its arrows, then the
    // next station): a unit past the cut, drawn on that row, would read as
    // the line going on (testers 2026-12-22: at Краснодар-2 a dead end 50 m
    // off the line past its entry signal, drawn in the line's row right
    // after the stretch's arrows). Where it lies beside the line's way on
    // (taken on from the cut's run, its curve kept, over the unit's first
    // 150 m past the cut) and near it (from within 500 m past the cut, up to
    // 150 m to its side: farther, the line's way on is a guess), the side it
    // lies on: kept for the rows below, and used only where the unit has
    // come out on the cut's row.
    std::vector<Candidate> past_cut;
    {
        std::set<std::pair<int, int>> known;
        for (const auto& c : candidates) known.insert({std::min(c.below, c.above), std::max(c.below, c.above)});
        for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
            const auto& n = w.nodes[v];
            if (n.kind != Node::Kind::cut || w.adjacent[v].empty()) continue;
            const auto& E = w.edges[w.adjacent[v].front()];
            if (E.run == none) continue;
            const auto& R = w.runs[E.run];
            if (R.unit < 0 || (R.first != v && R.last != v)) continue;
            const int out = w.nodes[w.other(E, v)].s < n.s ? +1 : -1; // the way the stretch leaves
            for (std::size_t o = 0; o < U; ++o) {
                if (static_cast<int>(o) == R.unit) continue;
                const auto& O = w.units[o];
                // Wholly past the cut (where it is beside the line's own unit, that unit's geometry tells).
                if (out > 0 ? O.s_lo < n.s - 15.0 : O.s_hi > n.s + 15.0) continue;
                if (out > 0 ? O.s_lo > n.s + 500.0 : O.s_hi < n.s - 500.0) continue;
                const double lo = out > 0 ? std::max(O.s_lo, n.s) : std::max(O.s_lo, std::min(O.s_hi, n.s) - 150.0);
                const double hi = out > 0 ? std::min(O.s_hi, std::max(O.s_lo, n.s) + 150.0) : std::min(O.s_hi, n.s);
                if (hi - lo < 5.0) continue;
                const auto pair = std::pair{std::min(R.unit, static_cast<int>(o)), std::max(R.unit, static_cast<int>(o))};
                if (known.contains(pair)) continue;
                double vote = 0.0, weights = 0.0, dist = 0.0;
                int samples = 0;
                for (int k = 0; k < 5; ++k) {
                    const auto up = unit_point(w, O, lo + (hi - lo) * (k + 0.5) / 5.0);
                    if (!up.ok) continue;
                    // Left of the way out: above where it leaves to the right, below to the left.
                    const double lat = lateral_past_end(w, R, v, up.p) * out;
                    const double d = std::abs(lat);
                    if (d < 3.0 || d > 150.0) continue; // on the line's own way on, or far off it: no side
                    const double wt = 1.0 / (1.0 + d / 50.0);
                    vote += (lat > 0 ? 1.0 : -1.0) * wt;
                    weights += wt;
                    dist += d;
                    ++samples;
                }
                if (samples == 0 || std::abs(vote) < 0.5 * weights) continue;
                known.insert(pair);
                Candidate cand;
                cand.below = vote > 0 ? R.unit : static_cast<int>(o);
                cand.above = vote > 0 ? static_cast<int>(o) : R.unit;
                cand.distance = dist / samples;
                cand.strength = std::abs(vote) / weights;
                cand.weak = false;
                cand.cut = v;
                cand.past = static_cast<int>(o);
                past_cut.push_back(cand);
            }
        }
    }
    // A double slip's crossing line takes the row over its level line at one
    // end and the row under it at the other: a unit beside the slip (running
    // past it on either side) keeps a row free between it and the level line.
    for (const auto& sp : w.slips) {
        if (sp.unit < 0) continue;
        const auto& lw = w.nodes[sp.lw];
        const auto& le = w.nodes[sp.le];
        const auto t = unit_vec({lw.x, lw.z}, {le.x, le.z});
        const double s_mid = (sp.s_lo + sp.s_hi) / 2;
        for (std::size_t o = 0; o < U; ++o) {
            if (static_cast<int>(o) == sp.unit) continue;
            const auto& O = w.units[o];
            if (O.s_hi <= sp.s_lo + 1.0 || O.s_lo >= sp.s_hi - 1.0) continue;
            // Another slip's level line, their ways crossing: a row more.
            const bool pair = w.join_slips && std::any_of(w.slips.begin(), w.slips.end(), [&](const Slip& other) {
                return other.unit == static_cast<int>(o) && slip_ways_cross(w, sp, other);
            });
            bool found = false;
            for (auto& c : candidates)
                if ((c.below == sp.unit && c.above == static_cast<int>(o)) || (c.above == sp.unit && c.below == static_cast<int>(o))) {
                    c.gap = std::max(c.gap, pair ? 3 : 2);
                    found = true;
                }
            if (found) continue;
            const auto up = unit_point(w, O, std::clamp(s_mid, O.s_lo, O.s_hi));
            if (!up.ok) continue;
            const double c = cross(t, {up.p[0] - lw.x, up.p[1] - lw.z});
            if (std::abs(c) < 0.5) continue;
            Candidate cand;
            cand.below = c > 0 ? sp.unit : static_cast<int>(o);
            cand.above = c > 0 ? static_cast<int>(o) : sp.unit;
            cand.distance = std::abs(c);
            cand.strength = 1.0;
            cand.weak = false;
            cand.gap = pair ? 3 : 2;
            candidates.push_back(cand);
        }
    }
    // The platforms' sides (platform_sides; their bars use the gaps the rows leave: no row
    // is kept for one, dispatchers 2026-12-24: the kept rows opened empty bands).
    platform_sides(w);
    // The rows from the relations: the DAG, the longest path, the descent.
    const auto solve = [&](std::vector<Candidate> cands) {
        w.relations.clear();
        std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
            return std::tie(a.weak, a.distance, a.below, a.above) < std::tie(b.weak, b.distance, b.below, b.above);
        });
        // The DAG, the nearest first; one closing a cycle is left out.
        std::vector<Bits> reach(U, Bits(U)); // reach[u]: the units above u
        w.dag.clear();
        std::size_t dropped = 0;
        for (const auto& c : cands) {
            w.relations.push_back({c.below, c.above, c.distance, c.strength});
            if (reach[static_cast<std::size_t>(c.above)].test(static_cast<std::size_t>(c.below)) || c.above == c.below) {
                ++dropped;
                continue;
            }
            if (reach[static_cast<std::size_t>(c.below)].test(static_cast<std::size_t>(c.above))) continue; // known already
            w.dag.push_back({c.below, c.above, c.gap});
            // Everything that reaches `below` (and it) now reaches `above` and all above it.
            Bits add = reach[static_cast<std::size_t>(c.above)];
            add.set(static_cast<std::size_t>(c.above));
            for (std::size_t x = 0; x < U; ++x)
                if (x == static_cast<std::size_t>(c.below) || reach[x].test(static_cast<std::size_t>(c.below))) reach[x].merge(add);
        }
        if (w.report) w.report->dropped_relations = dropped;

        // The longest path from the bottom.
        std::vector<std::vector<std::pair<int, int>>> ups(U), downs(U); // (unit, gap)
        for (const auto& d : w.dag) {
            ups[static_cast<std::size_t>(d.below)].emplace_back(d.above, d.gap);
            downs[static_cast<std::size_t>(d.above)].emplace_back(d.below, d.gap);
        }
        std::vector<int> indeg(U, 0);
        for (const auto& d : w.dag) ++indeg[static_cast<std::size_t>(d.above)];
        std::vector<int> order;
        {
            std::priority_queue<int, std::vector<int>, std::greater<>> q;
            for (std::size_t u = 0; u < U; ++u)
                if (indeg[u] == 0) q.push(static_cast<int>(u));
            while (!q.empty()) {
                const int u = q.top();
                q.pop();
                order.push_back(u);
                for (const auto& [a, gap] : ups[static_cast<std::size_t>(u)])
                    if (--indeg[static_cast<std::size_t>(a)] == 0) q.push(a);
            }
        }
        // The longest path from the bottom (from_top: from the top, each unit
        // as high as the units over it allow, the lowest row 0 again).
        const auto seed = [&](const bool from_top) {
            for (auto& u : w.units) u.row = 0;
            if (!from_top) {
                for (const int u : order)
                    for (const auto& [a, gap] : ups[static_cast<std::size_t>(u)])
                        w.units[static_cast<std::size_t>(a)].row = std::max(w.units[static_cast<std::size_t>(a)].row, w.units[static_cast<std::size_t>(u)].row + gap);
                return;
            }
            for (auto it = order.rbegin(); it != order.rend(); ++it)
                for (const auto& [b, gap] : downs[static_cast<std::size_t>(*it)])
                    w.units[static_cast<std::size_t>(b)].row = std::min(w.units[static_cast<std::size_t>(b)].row, w.units[static_cast<std::size_t>(*it)].row - gap);
            int lowest = 0;
            for (const auto& u : w.units) lowest = std::min(lowest, u.row);
            for (auto& u : w.units) u.row -= lowest;
        };
        // Then a descent: each unit as close as its order allows to its
        // neighbours (the near ones weigh most), the main tracks toward the middle.
        std::vector<std::vector<std::pair<int, double>>> near_below(U), near_above(U);
        for (const auto& r : w.relations) {
            const double wt = 1.0 / std::pow(1.0 + r.distance / 6.0, 2.0);
            near_above[static_cast<std::size_t>(r.below)].emplace_back(r.above, wt);
            near_below[static_cast<std::size_t>(r.above)].emplace_back(r.below, wt);
        }
        // A tail or a curve not joined (soft_joins) is drawn on its line's row where its own
        // relations allow; the line is not drawn toward it.
        std::vector<std::vector<int>> line_of(U);
        for (const auto& [f, l] : w.soft_links) line_of[static_cast<std::size_t>(f)].push_back(l);
        constexpr double keep_in_line = 2.0;
        const auto descend = [&] {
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
                    for (const auto& [b, gap] : downs[static_cast<std::size_t>(ui)]) lo = std::max(lo, w.units[static_cast<std::size_t>(b)].row + gap);
                    for (const auto& [a, gap] : ups[static_cast<std::size_t>(ui)]) hi = std::min(hi, w.units[static_cast<std::size_t>(a)].row - gap);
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
                    for (const int l : line_of[static_cast<std::size_t>(ui)]) {
                        num += keep_in_line * w.units[static_cast<std::size_t>(l)].row;
                        den += keep_in_line;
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
        };
        seed(false);
        descend();
        if (!w.soft_joins) return;
        // Lines that may step a row (soft_joins). The descent moves one unit at a
        // time: a line held by a group that stands on the floor under it (or hangs
        // from above) stays where it is. So whole blocks move too: a unit and every
        // unit tight over it (moving up) or under it (moving down), a row at a time,
        // where the descent's measure falls: the relations' (rows apart - 1)², the
        // main tracks' distance from the middle², a tail's or a curve's from its
        // line's row² (the line itself not drawn toward it). Then the descent again.
        std::vector<char> in_block(U, 0);
        std::vector<int> block;
        std::size_t block_moves = 0;
        const auto blocks = [&] {
            bool any = false;
            for (int round = 0; round < 8; ++round) {
                int lo_all = 1 << 30, hi_all = -(1 << 30);
                for (const auto& u : w.units) {
                    lo_all = std::min(lo_all, u.row);
                    hi_all = std::max(hi_all, u.row);
                }
                const double middle = (lo_all + hi_all) / 2.0;
                bool moved = false;
                for (const int first : order)
                    for (const int dir : {+1, -1}) {
                        block.assign(1, first);
                        in_block[static_cast<std::size_t>(first)] = 1;
                        for (std::size_t k = 0; k < block.size(); ++k) {
                            const int x = block[k];
                            const int rx = w.units[static_cast<std::size_t>(x)].row;
                            for (const auto& [y, gap] : dir > 0 ? ups[static_cast<std::size_t>(x)] : downs[static_cast<std::size_t>(x)]) {
                                if (in_block[static_cast<std::size_t>(y)]) continue;
                                const int room = dir > 0 ? w.units[static_cast<std::size_t>(y)].row - rx : rx - w.units[static_cast<std::size_t>(y)].row;
                                if (room > gap) continue;
                                in_block[static_cast<std::size_t>(y)] = 1;
                                block.push_back(y);
                            }
                        }
                        double change = 0.0;
                        const auto sq = [](const double v) { return v * v; };
                        for (const int x : block) {
                            const auto xs = static_cast<std::size_t>(x);
                            const int rx = w.units[xs].row;
                            for (const auto& [a, wt] : near_above[xs])
                                if (!in_block[static_cast<std::size_t>(a)]) {
                                    const double g = w.units[static_cast<std::size_t>(a)].row - rx - 1;
                                    change += wt * (sq(g - dir) - sq(g));
                                }
                            for (const auto& [bl, wt] : near_below[xs])
                                if (!in_block[static_cast<std::size_t>(bl)]) {
                                    const double g = rx - w.units[static_cast<std::size_t>(bl)].row - 1;
                                    change += wt * (sq(g + dir) - sq(g));
                                }
                            if (w.units[xs].main) change += 0.5 * (sq(rx + dir - middle) - sq(rx - middle));
                            for (const int l : line_of[xs])
                                if (!in_block[static_cast<std::size_t>(l)]) {
                                    const double st = rx - w.units[static_cast<std::size_t>(l)].row;
                                    change += keep_in_line * (sq(st + dir) - sq(st));
                                }
                        }
                        if (change < -1e-9) {
                            for (const int x : block) w.units[static_cast<std::size_t>(x)].row += dir;
                            moved = true;
                            ++block_moves;
                        }
                        for (const int x : block) in_block[static_cast<std::size_t>(x)] = 0;
                    }
                if (!moved) break;
                any = true;
            }
            return any;
        };
        const auto settle = [&] {
            for (int pass = 0; pass < 4 && blocks(); ++pass) descend();
        };
        settle();
        // Seeded from the top too (a group under a line then hangs from it), the
        // rows with less energy kept where they are no taller (ties: from the bottom).
        const auto height = [&] {
            int lo = 1 << 30, hi = -(1 << 30);
            for (const auto& u : w.units) {
                lo = std::min(lo, u.row);
                hi = std::max(hi, u.row);
            }
            return hi - lo;
        };
        std::vector<int> from_bottom(U);
        for (std::size_t u = 0; u < U; ++u) from_bottom[u] = w.units[u].row;
        const double bottom_energy = row_energy(w);
        const int bottom_height = height();
        const std::size_t bottom_moves = block_moves;
        seed(true);
        descend();
        settle();
        const bool top = row_energy(w) < bottom_energy - 1e-6 && height() <= bottom_height;
        if (top) {
            block_moves -= bottom_moves;
        } else {
            for (std::size_t u = 0; u < U; ++u) w.units[u].row = from_bottom[u];
            block_moves = bottom_moves;
        }
        if (w.report) {
            w.report->soft_rows.from_top = top;
            w.report->soft_rows.block_moves = block_moves;
        }
    };
    solve(candidates);
    // A unit past a cut on the cut's row: its side of the line, and the rows again (a few rounds:
    // the new rows may bring another one there).
    for (int round = 0; round < 3; ++round) {
        bool added = false;
        for (auto it = past_cut.begin(); it != past_cut.end();) {
            if (w.units[static_cast<std::size_t>(it->below)].row == w.units[static_cast<std::size_t>(it->above)].row) {
                candidates.push_back(*it);
                w.past_cut.emplace_back(it->cut, it->past);
                it = past_cut.erase(it);
                added = true;
            } else {
                ++it;
            }
        }
        if (!added) break;
        solve(candidates);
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
        for (const auto& d : w.dag) {
            auto& B = w.units[static_cast<std::size_t>(d.below)];
            auto& A = w.units[static_cast<std::size_t>(d.above)];
            if (A.row >= B.row + d.gap) continue;
            if (fixed[static_cast<std::size_t>(d.above)] && !fixed[static_cast<std::size_t>(d.below)]) B.row = A.row - d.gap;
            else A.row = B.row + d.gap;
            changed = true;
        }
        if (!changed) break;
    }
}

std::vector<LowThroat> low_throats(const Work& w) {
    constexpr double by_switch = 200.0; // metres from the switch the line comes from
    constexpr int least_rows = 4;       // nearer to it by so many
    std::vector<LowThroat> out;
    for (std::uint32_t ri = 0; ri < w.runs.size(); ++ri) {
        const auto& R = w.runs[ri];
        if (R.unit < 0 || R.first == R.last || R.edges.size() < 2 || w.main_edges[R.edges.front()]) continue;
        const int own = w.units[static_cast<std::size_t>(R.unit)].row;
        for (const bool first_end : {true, false}) {
            const auto v = first_end ? R.first : R.last;
            const auto& n = w.nodes[v];
            const auto stub_edge = n.kind == Node::Kind::switch_ ? w.trap_stub(v) : none;
            if (stub_edge == none || n.row != own || main_port(w, v) != 0 || (v < w.street_side.size() && w.street_side[v] != 0)) continue;
            LowThroat t;
            t.throat = v;
            t.stub = w.edges[stub_edge].run;
            t.way = none;
            const auto line = first_end ? R.edges.front() : R.edges.back();
            for (const auto e : n.ports)
                if (e != none && e != stub_edge && e != line) t.way = w.edges[e].run;
            if (t.way == none || t.stub == none || t.way == ri || w.runs[t.stub].unit >= 0) continue;
            const auto& W = w.runs[t.way];
            if (W.edges.size() != 1 || W.track >= 0 || W.first == W.last || w.main_edges[W.edges.front()]) continue;
            t.from = W.first == v ? W.last : W.first;
            const auto& from = w.nodes[t.from];
            const int up = own > from.row ? 1 : -1;
            if (from.kind != Node::Kind::switch_) continue;
            // The line's signals so near the switch.
            double metres = W.length;
            std::uint32_t at = v;
            for (std::size_t k = 0; k + 1 < R.edges.size(); ++k) {
                const auto e = first_end ? R.edges[k] : R.edges[R.edges.size() - 1 - k];
                metres += w.edges[e].length;
                at = w.other(w.edges[e], at);
                if (metres > by_switch) break;
                t.signals.push_back(at);
            }
            if (t.signals.empty()) continue;
            // Past the lines and the switches that lie between the rows by it.
            const double last = w.nodes[t.signals.back()].s;
            const double lo = std::min(from.s, last), hi = std::max(from.s, last);
            t.row = from.row + up;
            const auto past = [&](const int row) {
                if ((row - from.row) * up > 0 && (own - row) * up > 0 && (row - t.row) * up >= 0) t.row = row + up;
            };
            for (std::size_t u = 0; u < w.units.size(); ++u)
                if (const auto& U = w.units[u]; static_cast<int>(u) != R.unit && std::any_of(U.runs.begin(), U.runs.end(), [&](const auto r) { return r != t.way; }) && U.s_lo <= hi && U.s_hi >= lo) past(U.row);
            for (std::uint32_t o = 0; o < w.nodes.size(); ++o)
                if (o != t.from && w.nodes[o].s >= lo && w.nodes[o].s <= hi) past(w.nodes[o].row);
            if ((own - t.row) * up >= least_rows) out.push_back(std::move(t));
        }
    }
    return out;
}

void place_free_nodes(Work& w) {
    const std::size_t N = w.nodes.size();
    w.placed.assign(N, false);
    for (auto& n : w.nodes) {
        n.unit = -1;
        n.between = n.low = false;
    }
    const auto bent = w.on_track.empty() ? std::vector<BentScissors>{} : bent_scissors(w);
    for (const auto& b : bent)
        if (w.on_track.contains(b.node))
            for (const auto r : b.runs)
                if (auto& R = w.runs[r]; R.unit >= 0 && w.units[static_cast<std::size_t>(R.unit)].runs.size() > 1) {
                    std::erase(w.units[static_cast<std::size_t>(R.unit)].runs, r);
                    R.unit = -1;
                }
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
    const auto take_best = [&](const std::uint32_t v) {
        w.nodes[v].row = std::get<2>(best[v]);
        w.placed[v] = true;
        for (std::uint32_t ri = 0; ri < w.runs.size(); ++ri) {
            const auto& r = w.runs[ri];
            if (r.unit >= 0 && (r.first == v || r.last == v) && w.units[static_cast<std::size_t>(r.unit)].row == w.nodes[v].row) w.nodes[v].unit = r.unit;
        }
    };
    for (std::uint32_t v = 0; v < N; ++v)
        if (!w.placed[v] && std::get<0>(best[v]) < 9) take_best(v);
    // A switch a main line passes stands on the line's row, whatever its branch leads to; where the
    // line goes from one row to another there, on the one its branch does not have, so that the
    // branch turns off at it and not the line («стрелками и по стрелкам ломать нельзя», a
    // dispatcher among the testers, 2026-12-27: Околицы's switch 66, Апрелевка's 10). A crossover's
    // switch there, on the line's row nearer to the crossover's other switch: the line goes to its
    // other row past it, not the crossover down across the station («Съезд 63/69 можно левее перенести
    // и не делать его таким длинным», the same dispatcher).
    struct Turned {
        std::uint32_t node;
        std::uint32_t far; // the crossover's other switch
        std::pair<int, bool> units[2];
    };
    std::vector<Turned> turned;
    for (std::uint32_t v = 0; v < N; ++v) {
        const int p = main_port(w, v);
        if (p == 0) continue;
        auto& n = w.nodes[v];
        // The line's next body that way, and whether it begins here; -1 none.
        const auto line_unit = [&](const int port) {
            std::uint32_t e = n.ports[port], at = v;
            for (int step = 0; step < 64 && e != none && w.main_edges[e] && w.edges[e].run != none; ++step) {
                if (const int unit = w.runs[w.edges[e].run].unit; unit >= 0) return std::pair{unit, step == 0};
                at = w.other(w.edges[e], at);
                const auto& o = w.nodes[at];
                if (o.kind == Node::Kind::joint) {
                    e = o.ports[0] == e ? o.ports[1] : o.ports[0];
                } else {
                    const int through = main_port(w, at);
                    const int from = port_of(o, e);
                    if (through == 0 || (from != 0 && from != through)) break;
                    e = o.ports[from == 0 ? through : 0];
                }
            }
            return std::pair{-1, false};
        };
        const auto row_of = [&](const int unit) { return w.units[static_cast<std::size_t>(unit)].row; };
        const auto be = n.ports[3 - p];
        const int branch = be == none || w.edges[be].run == none ? -1 : w.runs[w.edges[be].run].unit;
        const auto on = line_unit(p), back = line_unit(0);
        std::pair<int, bool> line{-1, false};
        for (const bool free : {true, false}) // a row its branch does not have first
            for (const bool here : {true, false}) // and the row it has, if that is the line's
                for (const auto& u : {on, back})
                    if (line.first < 0 && u.first >= 0 && (!here || (w.placed[v] && row_of(u.first) == n.row)) &&
                        (!free || branch < 0 || row_of(branch) != row_of(u.first)))
                        line = u;
        if (line.first < 0) continue;
        n.row = row_of(line.first);
        n.unit = line.second ? line.first : -1;
        w.placed[v] = true;
        if (branch >= 0 || on.first < 0 || back.first < 0 || row_of(on.first) == row_of(back.first) || be == none || w.edges[be].run == none) continue;
        const auto& r = w.runs[w.edges[be].run];
        const auto far = r.first == v ? r.last : r.first;
        if (far != v && main_port(w, far) != 0 && !w.main_edges[be]) turned.push_back({v, far, {on, back}});
    }
    for (const auto& t : turned) {
        const auto apart = [&](const std::pair<int, bool>& u) { return std::abs(w.units[static_cast<std::size_t>(u.first)].row - w.nodes[t.far].row); };
        auto& n = w.nodes[t.node];
        for (const auto& u : t.units)
            if (apart(u) < std::abs(n.row - w.nodes[t.far].row)) {
                n.row = w.units[static_cast<std::size_t>(u.first)].row;
                n.unit = u.second ? u.first : -1;
            }
    }
    // A ladder's switches on the rows of the ways they send off (streets.cpp), unless an edit put those out
    // of their order; its first fans' too, which stand there by what is above.
    w.street_side.assign(N, 0);
    std::vector<char> by_street(N, 0); // a ladder's switch, or the first one of a fan it sends off
    for (const auto& street : w.streets) {
        if (!street_in_order(w, street)) continue;
        for (const auto& s : street.switches) {
            auto& n = w.nodes[s.node];
            const auto r = w.edges[n.ports[s.side]].run;
            n.row = street_row(w, s);
            n.unit = r == s.run ? w.runs[r].unit : -1;
            w.placed[s.node] = true;
            w.street_side[s.node] = static_cast<char>(s.side);
            by_street[s.node] = 1;
            if (r != s.run) by_street[w.runs[r].first == s.node ? w.runs[r].last : w.runs[r].first] = 1;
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
            std::uint32_t ladder = none; // the first switch of one on the way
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
                        best_row = ladder != none ? w.nodes[ladder].row : w.units[static_cast<std::size_t>(R2.unit)].row;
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
                if (ladder == none && w.street_side[far] != 0) ladder = far;
                node = far;
                next = w.nodes[far].ports[p2 == 0 ? 1 : 0];
            }
        }
        if (found) {
            w.nodes[v].row = best_row;
            w.placed[v] = true;
        }
    }
    // The scissors' tracks straight through them (BentScissors).
    for (const auto& b : bent)
        if (w.on_track.contains(b.node) && w.placed[b.to]) {
            w.nodes[b.node].row = w.nodes[b.to].row;
            w.nodes[b.node].unit = -1;
            w.placed[b.node] = true;
            by_street[b.node] = 1; // as a ladder's: nothing below takes it off that row
        }
    // The double slips: the level line's two switches on its row, the
    // crossing line's a row over it at one end and a row under it at the
    // other, so that its two through pieces cross as an X.
    std::vector<char> slip_node(N, 0);
    for (const auto& sp : w.slips) {
        const int r = w.units[static_cast<std::size_t>(sp.unit)].row;
        w.nodes[sp.lw].row = w.nodes[sp.le].row = r;
        w.nodes[sp.dw].row = r + sp.side;
        w.nodes[sp.de].row = r - sp.side;
        for (const auto v : {sp.lw, sp.le, sp.dw, sp.de}) {
            w.placed[v] = true;
            slip_node[v] = 1;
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
                    if ((p == 1 || p == 2) && main_port(w, far) != p) {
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
        // A signal on a connector: on the row of the run's nearer end; where
        // the run must leave both its switches on a diagonal (at each the
        // other branch keeps the row, or leads the same way to a nearer row)
        // and two rows or more lie between them, on a row between, and the
        // switches' branches go by the run's far ends (choose_drawing)
        // (testers 2026-12-21, Ведмидивка: М20 on the way from switch 28 up
        // to 34 was put on 28's row; the way was drawn level beside 28's
        // other branch, up to track 12's row, and across track 12).
        if (n.kind == Node::Kind::joint && n.ports[0] != none) {
            const auto run = w.edges[n.ports[0]].run;
            if (run != none) {
                const auto& R = w.runs[run];
                if (w.placed[R.first] && w.placed[R.last]) {
                    const bool first_nearer = std::abs(w.nodes[R.first].s - n.s) <= std::abs(w.nodes[R.last].s - n.s);
                    const auto nearer = first_nearer ? R.first : R.last;
                    const auto farther = first_nearer ? R.last : R.first;
                    const auto turns = [&](const std::uint32_t end, const std::uint32_t edge, const int far_row) {
                        const auto& sw = w.nodes[end];
                        if (sw.kind != Node::Kind::switch_ || far_row == sw.row) return false;
                        const int p = port_of(sw, edge);
                        if ((p != 1 && p != 2) || sw.ports[3 - p] == none) return false;
                        if (main_port(w, end) == 3 - p) return true; // a main line passes it level
                        const auto& SE = w.edges[sw.ports[3 - p]];
                        int srow = 0;
                        if (SE.run != none && w.runs[SE.run].unit >= 0) srow = w.units[static_cast<std::size_t>(w.runs[SE.run].unit)].row;
                        else {
                            auto far = w.other(SE, end);
                            if (SE.run != none) far = w.runs[SE.run].first == end ? w.runs[SE.run].last : w.runs[SE.run].first;
                            if (!w.placed[far]) return false;
                            srow = w.nodes[far].row;
                        }
                        const int ds = srow - sw.row, dr = far_row - sw.row;
                        return ds == 0 || ((ds > 0) == (dr > 0) && std::abs(ds) < std::abs(dr));
                    };
                    // On a ladder's way on: past the diagonal, by its next switch.
                    const auto leaves = [&](const std::uint32_t end, const std::uint32_t edge) {
                        const int p = w.street_side[end] != 0 ? port_of(w.nodes[end], edge) : 0;
                        return p > 0 && p != w.street_side[end];
                    };
                    if (const bool first = leaves(R.first, R.edges.front()); R.first != R.last && first != leaves(R.last, R.edges.back())) {
                        w.nodes[v].row = w.nodes[first ? R.last : R.first].row;
                        w.placed[v] = true;
                        continue;
                    }
                    const int rn = w.nodes[nearer].row, rf = w.nodes[farther].row;
                    int row = rn;
                    const bool main = !w.main_edges.empty() && w.main_edges[n.ports[0]];
                    const auto e_near = first_nearer ? R.edges.front() : R.edges.back(), e_far = first_nearer ? R.edges.back() : R.edges.front();
                    if (!main && R.first != R.last && std::abs(rf - rn) >= 2 && turns(nearer, e_near, rf) && turns(farther, e_far, rn)) {
                        row = rn + (rf > rn ? 1 : -1) * (std::abs(rf - rn) / 2);
                        w.nodes[v].between = true;
                    } else if (!main && R.first != R.last && w.nodes[nearer].kind == Node::Kind::switch_ && main_port(w, nearer) != 0 &&
                               turns(nearer, e_near, rf) && !turns(farther, e_far, rn)) {
                        row = rf; // it turns off the main line at once
                    }
                    w.nodes[v].row = row;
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
    // Any other slip (a scissors crossover, a single slip, a double slip with
    // no one line through it): on each side the two lie on different rows,
    // the one whose stem leads off the row a row toward it, so that its
    // lines cross as an X.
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
        if (slip_node[v]) continue;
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
    // A switch on its minus's track's row (only that body ends at it) whose
    // stem and plus both lead to switches on one row two rows or more away:
    // it stands on their line, and only its minus's track turns away
    // (testers 2026-12-21, Староминская-Тимашевская: switch 49 between 47
    // and 53, 90 m apart on site, went down to its track 13Д twenty rows
    // away, and the line 47-49-53 was drawn as a huge «V»). Where the
    // switch on its stem's side leaves the line by its other branch too,
    // the same way, to a row between (47's 2Д), that track parts from the
    // line first and lies beside it, the line's branches beyond it: that
    // switch goes onto its track's row, and the line past it, on the row of
    // the plus's side switch's nearer branch when that is within two rows
    // (so one of its branches leaves it level), else on the next row; the
    // plus's side switch with it when its branches lead on past that row
    // (testers 2026-12-21: on 47's row the branches of 49 and 53 crossed 2Д).
    for (std::uint32_t v = 0; v < N; ++v) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_ || slip_node[v] || by_street[v] || main_port(w, v) != 0 || std::get<0>(best[v]) != 2 || n.row != std::get<2>(best[v])) continue;
        int rows[2] = {0, 0};
        bool ok = true;
        for (const int k : {0, 1}) {
            const auto e = n.ports[k];
            if (e == none || w.edges[e].run == none) {
                ok = false;
                break;
            }
            const auto& R = w.runs[w.edges[e].run];
            const auto far = R.first == v ? R.last : R.first;
            if (far == v || w.nodes[far].kind != Node::Kind::switch_ || R.unit >= 0) {
                ok = false;
                break;
            }
            rows[k] = w.nodes[far].row;
        }
        if (!ok) continue;
        int to = rows[0];
        if (rows[1] != to || std::abs(to - n.row) < 2) continue;
        const int away = n.row > to ? 1 : -1; // the way v's minus leaves the line
        const auto far_of = [&](const std::uint32_t e, const std::uint32_t from) {
            const auto& R = w.runs[w.edges[e].run];
            return R.first == from ? R.last : R.first;
        };
        // The row a branch of u leads to: its body's, else its far end's.
        const auto branch_row = [&](const std::uint32_t u, const int k) -> std::optional<int> {
            const auto e = w.nodes[u].ports[k];
            if (e == none || w.edges[e].run == none) return std::nullopt;
            const auto& R = w.runs[w.edges[e].run];
            if (R.unit >= 0) return w.units[static_cast<std::size_t>(R.unit)].row;
            const auto f = far_of(e, u);
            return w.placed[f] || f == v ? std::optional<int>(w.nodes[f].row) : std::nullopt;
        };
        const auto a = far_of(n.ports[0], v), b = far_of(n.ports[1], v);
        std::uint32_t with = none; // the plus's side switch moving with v
        int a_row = to;            // the stem's side switch's row
        for (const int k : {1, 2}) {
            if (w.nodes[a].ports[k] == none || far_of(w.nodes[a].ports[k], a) != v) continue;
            const auto other = branch_row(a, 3 - k);
            if (other && (*other - to) * away > 0 && (n.row - *other) * away > 0) a_row = *other;
        }
        if (a_row != to) {
            // The plus's side switch: its stem toward v, on the line's row,
            // no body ending at it there, its branches on past a's track.
            const auto& B = w.nodes[b];
            bool moves = B.ports[0] != none && far_of(B.ports[0], b) == v && !slip_node[b] && !slip_node[a] && B.row == to;
            for (const auto& R : w.runs)
                if (moves && R.unit >= 0 && (R.first == b || R.last == b) && w.units[static_cast<std::size_t>(R.unit)].row == to) moves = false;
            int nearer = 0;
            for (const int k : {1, 2}) {
                const auto r = moves ? branch_row(b, k) : std::nullopt;
                if (moves && (!r || (*r - a_row) * away <= 0)) moves = false;
                if (moves && (nearer == 0 || std::abs(*r - a_row) < std::abs(nearer - a_row))) nearer = *r;
            }
            const int line = moves && std::abs(nearer - a_row) <= 2 ? nearer : a_row + away;
            if (!moves || occupied(line, B.s, b) || occupied(a_row, w.nodes[a].s, a)) continue;
            with = b;
            to = line;
        }
        if (std::abs(to - n.row) < 2 || occupied(to, n.s, v)) continue;
        w.nodes[v].row = to;
        w.nodes[v].unit = -1;
        if (with != none) {
            w.nodes[with].row = to;
            w.nodes[with].unit = -1;
            w.nodes[a].row = a_row;
            w.nodes[a].unit = -1;
        }
    }
    // A line that comes to a switch by a slant goes on from it the same way or level: the switch stands on the row
    // of the way nearer to where the line comes from, the farther one climbs on from there. On the farther one's row
    // the nearer way went back down beside the slant (testers 2026-12-28, Околицы's 78 and 76: «сделай везде как на
    // первом»; 2026-12-30, Коромыслово's 71-77-18: «что за треугольник?»). A main line's switch stays on its row.
    constexpr double longest_slant = 200.0; // metres
    for (int round = 0; w.slants != Work::Slants::none && round < 4; ++round) {
        bool changed = false;
        for (std::uint32_t v = 0; v < N; ++v) {
            auto& n = w.nodes[v];
            if (n.kind != Node::Kind::switch_ || slip_node[v] || by_street[v] || main_port(w, v) != 0) continue;
            int at[3] = {0, 0, 0};
            bool known = true;
            std::uint32_t link = none; // the way it is come to by, where that is a short one of a line's own row
            for (int k = 0; k < 3 && known; ++k) {
                const auto e = n.ports[k];
                const auto r = e == none ? none : w.edges[e].run;
                if (r == none || w.runs[r].first == w.runs[r].last) {
                    known = false;
                    break;
                }
                const auto& R = w.runs[r];
                const auto far = R.first == v ? R.last : R.first;
                if (R.unit < 0 && !w.placed[far]) known = false;
                at[k] = R.unit >= 0 ? w.units[static_cast<std::size_t>(R.unit)].row : w.nodes[far].row;
                // A short way from another switch, with no number, is a slant itself where that switch lies on another row.
                if (w.slants == Work::Slants::links && k == 0 && R.unit >= 0 && R.track < 0 && R.length <= longest_slant && w.placed[far] && w.nodes[far].row != at[0] &&
                    w.nodes[far].kind == Node::Kind::switch_ && !slip_node[far] && !w.main_edges[e]) {
                    link = r;
                    at[0] = w.nodes[far].row;
                }
            }
            const int came = n.row - at[0];
            if (!known || came == 0 || ((at[1] - n.row) * came >= 0 && (at[2] - n.row) * came >= 0)) continue;
            // On both sides of the line: level with it. On one side: on the nearer way's row.
            const int one = at[1] - at[0], two = at[2] - at[0];
            const int to = one * two <= 0 ? at[0] : at[0] + (std::abs(one) < std::abs(two) ? one : two);
            if (to == n.row || occupied(to, n.s, v)) continue;
            // Level with a main line's switch it is a side way of, it would have that line turn there (Околицы's 100 and 96).
            const bool beside_main = std::any_of(std::begin(n.ports), std::end(n.ports), [&](const std::uint32_t e) {
                const auto& R = w.runs[w.edges[e].run];
                const auto far = R.first == v ? R.last : R.first;
                return main_port(w, far) != 0 && w.nodes[far].row == to && !w.main_edges[R.first == v ? R.edges.back() : R.edges.front()];
            });
            if (beside_main) continue;
            if (link != none) {
                auto& R = w.runs[link];
                std::erase(w.units[static_cast<std::size_t>(R.unit)].runs, link);
                R.unit = -1;
            }
            // The signals on its short ways that stand on its row go with it.
            for (const auto e : w.adjacent[v]) {
                const auto r = w.edges[e].run;
                if (r == none || w.runs[r].unit >= 0 || w.main_edges[e]) continue;
                const auto& R = w.runs[r];
                auto at_node = v;
                for (std::size_t k = 0; k + 1 < R.edges.size(); ++k) {
                    at_node = w.other(w.edges[R.first == v ? R.edges[k] : R.edges[R.edges.size() - 1 - k]], at_node);
                    if (w.nodes[at_node].kind != Node::Kind::joint || w.nodes[at_node].row != n.row) break;
                    w.nodes[at_node].row = to;
                    w.nodes[at_node].unit = -1;
                }
            }
            n.row = to;
            n.unit = -1;
            changed = true;
        }
        if (!changed) break;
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
        for (const int line : {main_port(w, v), 0}) { // a main line's way only if the other cannot
            for (const int c : {2, 1})
                if (!k && c != line && !body[c] && w.nodes[far[c]].unit < 0 && far[c] != v && !slip_node[far[c]]) k = c;
            for (const int c : {2, 1})
                if (!k && c != line && !body[c] && !inside[far[c]] && far[c] != v && !slip_node[far[c]]) k = c;
        }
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
    // The ends of lines by the switch they come from (LowThroat).
    if (!w.low_throats.empty())
        for (const auto& t : low_throats(w)) {
            if (!w.low_throats.contains(t.throat)) continue;
            auto& way = w.runs[t.way];
            if (way.unit >= 0) std::erase(w.units[static_cast<std::size_t>(way.unit)].runs, t.way);
            way.unit = -1; // a slant from the one to the other
            const int down = t.row - w.nodes[t.throat].row;
            const auto& stub = w.runs[t.stub];
            w.nodes[stub.first == t.throat ? stub.last : stub.first].row += down;
            const auto lower = [&](const std::uint32_t v) {
                w.nodes[v].row = t.row;
                w.nodes[v].unit = -1;
                w.nodes[v].low = true;
            };
            lower(t.throat);
            for (const auto v : t.signals) lower(v);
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
    constexpr int main_lead = 2; // columns: a main line's level part by a switch before it turns
    // Where each branch of a switch goes: the row of its body, else its far
    // end; past a signal put on a row between (place_free_nodes), its run's.
    const auto target = [&](const std::uint32_t v, const std::uint32_t e) {
        const auto& E = w.edges[e];
        const int unit = E.run != none ? w.runs[E.run].unit : -1;
        const auto o = w.other(E, v);
        if (w.nodes[v].low && w.nodes[o].low) return w.nodes[o].row; // its line's end by the switch it came from
        if (unit >= 0) return w.units[static_cast<std::size_t>(unit)].row;
        if (w.nodes[o].between && E.run != none) {
            const auto& R = w.runs[E.run];
            if (R.first == v || R.last == v) return w.nodes[R.first == v ? R.last : R.first].row;
        }
        return w.nodes[o].row;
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
    // A main line passes its switches level, the other way turns off: it turns between them.
    std::vector<char> main_level(w.nodes.size(), 0);
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const int p = main_port(w, v);
        if (p == 0) continue;
        const auto& n = w.nodes[v];
        if (n.ports[3 - p] != none && target(v, n.ports[3 - p]) == n.row && target(v, n.ports[p]) != n.row) continue; // no room
        level[v] = p;
        main_level[v] = 1;
    }
    // A ladder's switch sends its way off level and goes on by the diagonal.
    for (std::uint32_t v = 0; v < w.nodes.size() && v < w.street_side.size(); ++v)
        if (const int p = w.street_side[v]; p != 0 && target(v, w.nodes[v].ports[p]) == w.nodes[v].row) level[v] = p;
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
        return p >= 1 ? level[v] == p : p == 0 && main_level[v] && w.main_edges[e];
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
        // A main line's way from one row to another: level past its switches, the diagonal between.
        const bool ml = main_level[L] && wants_level(L, ei), mh = main_level[H] && wants_level(H, ei);
        if (rl != rh && (ml || mh)) {
            const int u = run_unit >= 0 ? w.units[static_cast<std::size_t>(run_unit)].row : rl;
            if (dl || dh) {
                // It turns off another main line at one end: at once there, level at the other.
                if (dl != dh && (run_unit < 0 || (dl ? rh : rl) == u)) {
                    e.home = dl ? rh : rl;
                    (dl ? e.lead_hi : e.lead_lo) = main_lead;
                    continue;
                }
            } else if (rl == u || rh == u || (sl && sh)) {
                const double mid = (w.nodes[L].s + w.nodes[H].s) / 2;
                add_bend(e, run_unit >= 0 ? mid : crossing_s(e).value_or(mid), ml ? main_lead : 1, mh ? main_lead : 1);
                continue;
            }
        }
        if (run_unit >= 0) {
            const int u = w.nodes[L].low && w.nodes[H].low ? rl : w.units[static_cast<std::size_t>(run_unit)].row;
            e.home = u;
            // Past a scissors' switch on its track's row: on by it level, then off to its line's own.
            const auto on_track = [&](const std::uint32_t v) { return w.on_track.contains(v) && w.nodes[v].ports[0] == ei && w.nodes[v].row != u; };
            if (on_track(L) && rh == u) add_bend(e, w.nodes[L].s + 1.0, 1, 0);
            else if (on_track(H) && rl == u) add_bend(e, w.nodes[H].s - 1.0, 0, 1);
            else
            // Past the last signal of a line's end by the switch it came from: level by the signal's name, then up.
            if (w.nodes[L].low != w.nodes[H].low && rl != rh) add_bend(e, w.nodes[L].low ? w.nodes[L].s + 1.0 : w.nodes[H].s - 1.0, 1, 1);
            // A body's branch that must leave its switch level first: a bend.
            else if (ll && rh == u && rl != u) add_bend(e, (w.nodes[L].s + w.nodes[H].s) / 2, 1, 0);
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
    // A double slip's curves: along its X, level on its level line to the
    // centre, then the crossing line's diagonal (or the other way round).
    for (const auto& sp : w.slips)
        for (const auto c : sp.curves) {
            if (c == none || w.edges[c].bend != none) continue;
            w.edges[c].home = w.nodes[sp.lw].row;
            w.edges[c].pure = false;
        }
    w.bend_count = bends;
}

} // namespace openrts::diagram::detail
