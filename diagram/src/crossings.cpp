// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The crossings (builder.hpp): where pieces cross on site (a diamond, an
// overpass: they cross in the plan) and where they cross on the diagram;
// a crossing on the diagram that is not on site is an extra one, pieces
// drawn over one another an overlap, a switch whose two ways leave it the
// same way a bad switch. Counted by runs (a run's pieces as one line), so a
// crossing drawn one piece further along is the same crossing; so is one
// drawn at a point where one of the two bends.

#include "builder_work.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace openrts::diagram::detail {
namespace {

struct P {
    double x, y;
};

double orient(const P a, const P b, const P c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

enum class Contact { none, cross, touch };

Contact contact(const P a, const P b, const P c, const P d, const double eps) {
    // Two segments well apart along either way neither cross nor touch.
    constexpr double apart = 1e-6;
    if (std::max(a.x, b.x) + apart < std::min(c.x, d.x) || std::max(c.x, d.x) + apart < std::min(a.x, b.x) || std::max(a.y, b.y) + apart < std::min(c.y, d.y) ||
        std::max(c.y, d.y) + apart < std::min(a.y, b.y))
        return Contact::none;
    const double o1 = orient(a, b, c), o2 = orient(a, b, d), o3 = orient(c, d, a), o4 = orient(c, d, b);
    const auto sgn = [&](const double v) { return v > eps ? 1 : v < -eps ? -1 : 0; };
    const int s1 = sgn(o1), s2 = sgn(o2), s3 = sgn(o3), s4 = sgn(o4);
    if (s1 * s2 < 0 && s3 * s4 < 0) return Contact::cross;
    const auto on = [&](const P p, const P q, const P r) { // r on segment pq
        return std::min(p.x, q.x) - 1e-9 <= r.x && r.x <= std::max(p.x, q.x) + 1e-9 && std::min(p.y, q.y) - 1e-9 <= r.y &&
               r.y <= std::max(p.y, q.y) + 1e-9;
    };
    if ((s1 == 0 && on(a, b, c)) || (s2 == 0 && on(a, b, d)) || (s3 == 0 && on(c, d, a)) || (s4 == 0 && on(c, d, b))) return Contact::touch;
    return Contact::none;
}

// Two lines with a stretch in common, not a point only.
bool share_a_stretch(const std::span<const P> a, const std::span<const P> b) {
    constexpr double eps = 1e-9, least = 1e-6;
    for (std::size_t i = 0; i + 1 < a.size(); ++i) {
        const P p = a[i], q = a[i + 1];
        const double l = std::hypot(q.x - p.x, q.y - p.y);
        if (l < least) continue;
        const auto along = [&](const P r) { return ((r.x - p.x) * (q.x - p.x) + (r.y - p.y) * (q.y - p.y)) / l; };
        for (std::size_t j = 0; j + 1 < b.size(); ++j) {
            if (std::abs(orient(p, q, b[j])) > eps || std::abs(orient(p, q, b[j + 1])) > eps) continue;
            const double t0 = along(b[j]), t1 = along(b[j + 1]);
            if (std::min(l, std::max(t0, t1)) - std::max(0.0, std::min(t0, t1)) > least) return true;
        }
    }
    return false;
}

using EdgePairs = std::vector<std::pair<std::uint32_t, std::uint32_t>>; // the lower first, in order, each once

// The edges' lines, one after another, and the box round each.
struct Lines {
    std::vector<P> points;
    std::vector<std::uint32_t> first{0};
    struct Box {
        double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    };
    std::vector<Box> boxes;
    [[nodiscard]] std::size_t size() const { return boxes.size(); }
    [[nodiscard]] std::span<const P> operator[](const std::size_t i) const { return {points.data() + first[i], first[i + 1] - first[i]}; }
    void add(const P p) { points.push_back(p); }
    void end_line() {
        auto& b = boxes.emplace_back();
        for (std::size_t k = first.back(); k < points.size(); ++k) {
            b.x0 = std::min(b.x0, points[k].x);
            b.y0 = std::min(b.y0, points[k].y);
            b.x1 = std::max(b.x1, points[k].x);
            b.y1 = std::max(b.y1, points[k].y);
        }
        first.push_back(static_cast<std::uint32_t>(points.size()));
    }
};

// Pairs of lines (by edge) that cross, and that touch or lie over one another.
void contacts(const Work& w, const Lines& lines, const double eps, EdgePairs& crosses, EdgePairs* touches) {
    struct Place {
        double x0;
        std::uint32_t line;
    };
    std::vector<Place> order(lines.size());
    for (std::uint32_t i = 0; i < order.size(); ++i) order[i] = {lines.boxes[i].x0, i};
    std::sort(order.begin(), order.end(), [](const Place& a, const Place& b) { return a.x0 < b.x0; });
    for (std::size_t ii = 0; ii < order.size(); ++ii) {
        const auto i = order[ii].line;
        const auto bi = lines.boxes[i];
        const auto& ei = w.edges[i];
        for (std::size_t jj = ii + 1; jj < order.size() && !(order[jj].x0 > bi.x1 + eps); ++jj) {
            const auto j = order[jj].line;
            const auto& bj = lines.boxes[j];
            if (bj.y0 > bi.y1 + eps || bi.y0 > bj.y1 + eps) continue;
            const auto& ej = w.edges[j];
            if (ei.a == ej.a || ei.a == ej.b || ei.b == ej.a || ei.b == ej.b) continue;
            const auto li = lines[i], lj = lines[j];
            bool crossed = false, touched = false;
            for (std::size_t a = 0; a + 1 < li.size() && !crossed; ++a)
                for (std::size_t b = 0; b + 1 < lj.size() && !crossed; ++b) {
                    const auto c = contact(li[a], li[a + 1], lj[b], lj[b + 1], eps);
                    if (c == Contact::cross) crossed = true;
                    else if (c == Contact::touch) touched = true;
                }
            const auto key = std::pair{std::min(i, j), std::max(i, j)};
            if (crossed) crosses.push_back(key);
            else if (touched && touches) touches->push_back(key);
        }
    }
    std::sort(crosses.begin(), crosses.end());
    if (touches) std::sort(touches->begin(), touches->end());
}

// The runs of these edges, but for the pairs of one run.
EdgePairs by_run(const Work& w, const EdgePairs& edges) {
    EdgePairs out;
    for (const auto& [a, b] : edges)
        if (const auto ra = w.edges[a].run, rb = w.edges[b].run; ra != rb) out.emplace_back(std::min(ra, rb), std::max(ra, rb));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool has(const EdgePairs& pairs, const std::uint32_t a, const std::uint32_t b) { return std::binary_search(pairs.begin(), pairs.end(), std::pair{std::min(a, b), std::max(a, b)}); }

// An edge's line as drawn, from its low end: each point in turn to `push`.
template <class Push>
void draw_edge(const Work& w, const std::uint32_t e, const bool slip_steps, const Push& push);

} // namespace

double TurnArc::off(const double y) const {
    const double d = std::min(y - below, above - y); // from the nearer of its rows
    if (d >= radius) return 0.0;
    const double up = (radius - std::max(d, 0.0)) / radius;
    return reach * (1.0 - std::sqrt(std::max(0.0, 1.0 - up * up)));
}

std::optional<TurnArc> turn_arc(const Work& w, const std::uint32_t node) {
    const auto& n = w.nodes[node];
    if (!w.options.spaced() || n.kind != Node::Kind::turn || n.ports[0] == none || n.ports[1] == none) return std::nullopt;
    const auto &A = w.edges[n.ports[0]], &B = w.edges[n.ports[1]];
    if (A.a == A.b || B.a == B.b || (w.low(A) == node) != (w.low(B) == node)) return std::nullopt;
    const auto row = [&](const Edge& e) { return e.bend != none || e.pure ? n.row : e.home; };
    TurnArc arc;
    arc.below = std::min(row(A), row(B));
    arc.above = std::max(row(A), row(B));
    if (arc.below == arc.above) return std::nullopt;
    arc.radius = std::min((arc.above - arc.below) / 2.0, turn_radius);
    arc.reach = arc.radius * w.options.yscale / w.options.xscale;
    arc.room = std::ceil(arc.reach + 0.2);
    arc.side = w.low(A) == node ? +1 : -1;
    return arc;
}

namespace {

template <class Push>
void draw_edge(const Work& w, const std::uint32_t e, const bool slip_steps, const Push& push) {
    const auto& E = w.edges[e];
    const auto L = w.low(E), H = w.high(E);
    const double xl = w.nodes[L].col, xh = w.nodes[H].col;
    const double yl = w.nodes[L].row, yh = w.nodes[H].row;
    const double h = E.home;
    const double c1 = std::abs(yl - h), c2 = std::abs(yh - h);
    // A line's turn back: its half of the arc, from the arc's outermost point to the row the line goes on by.
    const auto from_turn = [&](const TurnArc& arc, const double x, const double row) {
        const double middle = (arc.below + arc.above) / 2.0, up = row > middle ? 1.0 : -1.0;
        std::vector<Point> points{{x, middle}, {x, row - up * arc.radius}};
        const int steps = arc.radius > 1.0 ? 14 : arc.radius > 0.5 ? 9 : 6;
        for (int k = 1; k <= steps; ++k) {
            const double a = std::numbers::pi / 2 * k / steps;
            points.push_back({x + arc.side * arc.reach * (1.0 - std::cos(a)), row - up * arc.radius * (1.0 - std::sin(a))});
        }
        points.back() = {x + arc.side * arc.reach, row};
        return points;
    };
    const auto arc_lo = turn_arc(w, L), arc_hi = turn_arc(w, H);
    if (arc_lo)
        for (const auto& p : from_turn(*arc_lo, xl, E.bend != none ? yl : h)) push(p);
    else push(Point{xl, yl});
    if (E.bend != none) {
        const double xb = w.x[E.bend];
        push(Point{xb, yl});
        push(Point{xb + std::abs(yh - yl), yh});
    } else if (slip_steps && E.slip_cross && std::abs(xh - xl - 2.0) < 1e-6 && std::abs(std::abs(yh - yl) - 2.0) < 1e-6) {
        // A double slip's slanting line: a step along the level one in the middle (Slip).
        push(Point{xl + 1.0 - slip_step / 2, (yl + yh) / 2});
        push(Point{xh - 1.0 + slip_step / 2, (yl + yh) / 2});
    } else {
        // Its curves: from the level line at the step's ends.
        const double step = slip_steps && E.slip_curve && std::abs(xh - xl - 2.0) < 1e-6 && c1 <= 1.0 && c2 <= 1.0 ? slip_step / 2 : 0.0;
        if (c1 > 0 && !arc_lo) push(Point{xl + c1 - step, h});
        if (c2 > 0 && !arc_hi) push(Point{xh - c2 + step, h});
    }
    if (arc_hi) {
        const auto points = from_turn(*arc_hi, xh, E.bend != none ? yh : h);
        for (auto it = points.rbegin(); it != points.rend(); ++it) push(*it);
    } else push(Point{xh, yh});
}

// The points that are no other's place again; one alone, twice.
constexpr double one_place = 1e-9;

Lines drawn_lines(const Work& w) {
    Lines out;
    out.points.reserve(w.edges.size() * 4);
    out.first.reserve(w.edges.size() + 1);
    out.boxes.reserve(w.edges.size());
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const std::size_t from = out.points.size();
        draw_edge(w, e, false, [&](const Point p) {
            if (out.points.size() == from || std::abs(out.points.back().x - p.x) > one_place || std::abs(out.points.back().y - p.y) > one_place) out.add({p.x, p.y});
        });
        if (out.points.size() == from + 1) out.add(out.points.back());
        out.end_line();
    }
    return out;
}

} // namespace

std::vector<Polyline> drawn_edges(const Work& w, const bool slip_steps) {
    std::vector<Polyline> out;
    out.reserve(w.edges.size());
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        Polyline pl;
        pl.edge = e;
        pl.points.reserve(4);
        draw_edge(w, e, slip_steps, [&](const Point p) {
            if (pl.points.empty() || std::abs(pl.points.back().x - p.x) > one_place || std::abs(pl.points.back().y - p.y) > one_place) pl.points.push_back(p);
        });
        if (pl.points.size() == 1) pl.points.push_back(Point(pl.points.front()));
        out.push_back(std::move(pl));
    }
    return out;
}

std::set<std::pair<std::uint32_t, std::uint32_t>> real_crossing_edges(const Work& w) {
    Lines world;
    for (const auto& e : w.edges) {
        for (const auto& p : e.line) world.add({p[0], p[1]});
        if (e.line.size() == 1) world.add({e.line.front()[0], e.line.front()[1]});
        world.end_line();
    }
    EdgePairs pairs;
    contacts(w, world, 1e-9, pairs, nullptr);
    return {pairs.begin(), pairs.end()};
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> real_crossing_runs(const Work& w, const std::set<std::pair<std::uint32_t, std::uint32_t>>& edges) {
    return by_run(w, {edges.begin(), edges.end()});
}

std::vector<DeadEndAcross> dead_ends_across(const Work& w) {
    std::vector<DeadEndAcross> out;
    std::set<std::pair<std::uint32_t, std::uint32_t>> worked_out;
    if (!w.real_edge_pairs) worked_out = real_crossing_edges(w);
    std::set<std::pair<std::uint32_t, std::uint32_t>> on_site; // by runs
    for (const auto& [a, b] : w.real_edge_pairs ? *w.real_edge_pairs : worked_out)
        on_site.insert({std::min(w.edges[a].run, w.edges[b].run), std::max(w.edges[a].run, w.edges[b].run)});
    const auto ends = [&](const std::uint32_t v) { return w.nodes[v].kind == Node::Kind::end; };
    for (std::uint32_t r = 0; r < w.runs.size(); ++r) {
        const auto& R = w.runs[r];
        if (R.unit < 0 || R.edges.empty() || ends(R.first) == ends(R.last)) continue;
        DeadEndAcross d;
        d.run = r;
        d.stop = ends(R.first) ? R.first : R.last;
        d.before = w.other(w.edges[d.stop == R.first ? R.edges.front() : R.edges.back()], d.stop);
        const double from = w.x[d.stop == R.first ? R.last : R.first], to = w.x[d.stop];
        d.right = to > from;
        const int row = w.nodes[d.stop].row;
        const auto between = [&](const int a, const int b) { return (a < row && row < b) || (b < row && row < a); };
        const auto slant = [&](const std::uint32_t var, const double off, const double s) {
            const double x = w.x[var] + off;
            if (x > std::min(from, to) && x < std::max(from, to)) d.slants.push_back({var, off, x, s});
        };
        for (const auto& E : w.edges) {
            if (E.a == E.b || E.run == none || E.run == r || E.slip_cross || E.slip_curve || on_site.contains({std::min(r, E.run), std::max(r, E.run)})) continue;
            const auto L = w.low(E), H = w.high(E);
            const int yl = w.nodes[L].row, yh = w.nodes[H].row;
            if (E.bend != none) {
                if (between(yl, yh)) slant(E.bend, std::abs(row - yl), E.bend_s);
                continue;
            }
            const auto arc_lo = turn_arc(w, L), arc_hi = turn_arc(w, H);
            if (arc_lo ? E.home == arc_lo->above && between(arc_lo->below, arc_lo->above) : between(yl, E.home))
                slant(L, arc_lo ? arc_lo->off(row) : std::abs(row - yl), w.nodes[L].s);
            if (arc_hi ? E.home == arc_hi->above && between(arc_hi->below, arc_hi->above) : between(E.home, yh))
                slant(H, arc_hi ? -arc_hi->off(row) : -std::abs(yh - row), w.nodes[H].s);
        }
        if (d.slants.empty()) continue;
        std::sort(d.slants.begin(), d.slants.end(), [&](const auto& a, const auto& b) { return d.right ? a.x < b.x : a.x > b.x; });
        out.push_back(std::move(d));
    }
    return out;
}

namespace {

// What count_crossings finds, by edges and by runs.
struct Found {
    Lines lines;
    EdgePairs touching;                // of edges
    EdgePairs extra, lying;            // of runs
    std::size_t real = 0, kept = 0;    // of runs
    std::vector<std::uint32_t> bad;    // switches
};

Found find_crossings(const Work& w) {
    Found out;
    // On site: the plan's lines, worked out once a build (Work::real_runs: the plan's
    // long lines, segment by segment, took most of a station's time when every count of a
    // drawing worked them out again).
    EdgePairs worked_out;
    if (!w.real_runs) worked_out = real_crossing_runs(w, w.real_edge_pairs ? *w.real_edge_pairs : real_crossing_edges(w));
    const EdgePairs& real = w.real_runs ? *w.real_runs : worked_out;
    // On the diagram.
    out.lines = drawn_lines(w);
    EdgePairs crossing;
    contacts(w, out.lines, 1e-9, crossing, &out.touching);
    // Lines that cross on site and meet in a point where one of them bends: their crossing, drawn there.
    std::erase_if(out.touching, [&](const auto& p) {
        if (!has(real, w.edges[p.first].run, w.edges[p.second].run) || share_a_stretch(out.lines[p.first], out.lines[p.second])) return false;
        crossing.push_back(p);
        return true;
    });
    out.real = real.size();
    for (const auto& p : by_run(w, crossing)) {
        if (has(real, p.first, p.second)) ++out.kept;
        else out.extra.push_back(p);
    }
    // A double slip's two curves meet at its centre, drawn so.
    std::erase_if(out.touching, [&](const auto& p) { return w.edges[p.first].slip_curve && w.edges[p.second].slip_curve; });
    out.lying = by_run(w, out.touching);
    std::vector<std::uint32_t> slip_switches; // their ways leave them along the slip's X
    for (const auto& sp : w.slips) slip_switches.insert(slip_switches.end(), {sp.lw, sp.le, sp.dw, sp.de});
    std::sort(slip_switches.begin(), slip_switches.end());
    // A switch whose ways leave it the same way.
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_ || std::binary_search(slip_switches.begin(), slip_switches.end(), v)) continue;
        const auto first = [&](const std::uint32_t e) -> std::array<double, 2> {
            if (e == none) return {0.0, 0.0};
            const auto pts = out.lines[e];
            const bool from_low = w.low(w.edges[e]) == v;
            const P a = from_low ? pts.front() : pts.back();
            const P b = from_low ? pts[1] : pts[pts.size() - 2];
            const double dx = b.x - a.x, dy = b.y - a.y;
            const double l = std::hypot(dx, dy);
            return l > 0 ? std::array<double, 2>{dx / l, dy / l} : std::array<double, 2>{0.0, 0.0};
        };
        const auto s = first(n.ports[0]), p = first(n.ports[1]), m = first(n.ports[2]);
        const auto same = [](const std::array<double, 2>& a, const std::array<double, 2>& b) {
            return (a[0] != 0 || a[1] != 0) && std::abs(a[0] - b[0]) < 1e-6 && std::abs(a[1] - b[1]) < 1e-6;
        };
        if (same(p, m) || same(s, p) || same(s, m)) out.bad.push_back(v);
    }
    return out;
}

} // namespace

std::tuple<std::size_t, std::size_t, std::size_t> count_faults(const Work& w) {
    const auto found = find_crossings(w);
    return {found.extra.size(), found.bad.size(), found.lying.size()};
}

void count_crossings(const Work& w, Report& report, DrawnFaults* faults) {
    const auto found = find_crossings(w);
    const auto& touching = found.touching;
    report.real_crossings = found.real;
    report.kept_crossings = found.kept;
    report.extra_crossings = found.extra.size();
    report.overlaps = found.lying.size();
    report.bad_switches = found.bad.size();
    report.bad_switch_numbers.clear();
    for (const auto v : found.bad) report.bad_switch_numbers.push_back(w.nodes[v].number);
    if (faults) {
        faults->lines.insert(found.extra.begin(), found.extra.end());
        faults->lines.insert(found.lying.begin(), found.lying.end());
        faults->switches.insert(found.bad.begin(), found.bad.end());
    }
    // Where (for checks): each pair of lines once, by their ends, and a point of one on the other.
    report.overlap_places.clear();
    if (!touching.empty()) {
        const auto end_name = [&](const std::uint32_t v) -> std::string {
            const auto& n = w.nodes[v];
            if (n.kind == Node::Kind::switch_) return n.number.empty() ? std::string("?") : n.number;
            return n.kind == Node::Kind::cut ? "cut" : "end";
        };
        const auto line_name = [&](const std::uint32_t e) {
            const auto& E = w.edges[e];
            if (E.run == none || E.run >= w.runs.size()) return end_name(E.a) + "-" + end_name(E.b);
            const auto& R = w.runs[E.run];
            std::string t = end_name(R.first) + "-" + end_name(R.last);
            if (R.track >= 0 && w.slice && static_cast<std::size_t>(R.track) < w.slice->tracks.size())
                t = w.slice->tracks[static_cast<std::size_t>(R.track)].number + " (" + t + ")";
            return t;
        };
        const auto on_segment = [](const P p, const P a, const P b) {
            const double o = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
            return std::abs(o) <= 1e-9 && std::min(a.x, b.x) - 1e-9 <= p.x && p.x <= std::max(a.x, b.x) + 1e-9 &&
                   std::min(a.y, b.y) - 1e-9 <= p.y && p.y <= std::max(a.y, b.y) + 1e-9;
        };
        std::set<std::pair<std::uint32_t, std::uint32_t>> told;
        for (const auto& [a, b] : touching) {
            const auto ra = w.edges[a].run, rb = w.edges[b].run;
            if (ra == rb || !told.insert({std::min(ra, rb), std::max(ra, rb)}).second) continue;
            if (report.overlap_places.size() >= 8) break;
            const auto pa = found.lines[a], pb = found.lines[b];
            P at = pa.front();
            bool met = false;
            for (std::size_t i = 0; i + 1 < pa.size() && !met; ++i)
                for (std::size_t j = 0; j + 1 < pb.size() && !met; ++j)
                    for (const auto& [p, s0, s1] : {std::tuple{pa[i], pb[j], pb[j + 1]}, std::tuple{pa[i + 1], pb[j], pb[j + 1]},
                                                    std::tuple{pb[j], pa[i], pa[i + 1]}, std::tuple{pb[j + 1], pa[i], pa[i + 1]}})
                        if (!met && on_segment(p, s0, s1)) {
                            at = p;
                            met = true;
                        }
            char where[64];
            std::snprintf(where, sizeof where, " at %.1f,%.1f", at.x, at.y);
            report.overlap_places.push_back(line_name(a) + " / " + line_name(b) + where);
        }
    }
}

} // namespace openrts::diagram::detail
