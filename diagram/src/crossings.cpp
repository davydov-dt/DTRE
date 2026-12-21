// The crossings (builder.hpp): where pieces cross on site (a diamond, an
// overpass: they cross in the plan) and where they cross on the diagram;
// a crossing on the diagram that is not on site is an extra one, pieces
// drawn over one another an overlap, a switch whose two ways leave it the
// same way a bad switch. Counted by runs (a run's pieces as one line), so a
// crossing drawn one piece further along is the same crossing.

#include "builder_work.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace openrts::diagram::detail {
namespace {

struct P {
    double x, y;
};

double orient(const P a, const P b, const P c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

enum class Contact { none, cross, touch };

Contact contact(const P a, const P b, const P c, const P d, const double eps) {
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

struct Lines {
    std::vector<std::vector<P>> lines;
    std::vector<std::array<double, 4>> boxes;
};

Lines boxes_of(std::vector<std::vector<P>> lines) {
    Lines out;
    out.lines = std::move(lines);
    for (const auto& l : out.lines) {
        std::array<double, 4> b{1e300, 1e300, -1e300, -1e300};
        for (const auto& p : l) {
            b[0] = std::min(b[0], p.x);
            b[1] = std::min(b[1], p.y);
            b[2] = std::max(b[2], p.x);
            b[3] = std::max(b[3], p.y);
        }
        out.boxes.push_back(b);
    }
    return out;
}

// Pairs of lines (by edge) that cross, and that touch or lie over one another.
void contacts(const Work& w, const Lines& l, const double eps, std::set<std::pair<std::uint32_t, std::uint32_t>>& crosses,
              std::set<std::pair<std::uint32_t, std::uint32_t>>* touches) {
    const std::size_t n = l.lines.size();
    std::vector<std::uint32_t> order(n);
    for (std::uint32_t i = 0; i < n; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](const auto a, const auto b) { return l.boxes[a][0] < l.boxes[b][0]; });
    for (std::size_t ii = 0; ii < n; ++ii) {
        const auto i = order[ii];
        for (std::size_t jj = ii + 1; jj < n; ++jj) {
            const auto j = order[jj];
            if (l.boxes[j][0] > l.boxes[i][2] + eps) break;
            if (l.boxes[j][1] > l.boxes[i][3] + eps || l.boxes[i][1] > l.boxes[j][3] + eps) continue;
            const auto& ei = w.edges[i];
            const auto& ej = w.edges[j];
            if (ei.a == ej.a || ei.a == ej.b || ei.b == ej.a || ei.b == ej.b) continue;
            bool crossed = false, touched = false;
            for (std::size_t a = 0; a + 1 < l.lines[i].size() && !crossed; ++a)
                for (std::size_t b = 0; b + 1 < l.lines[j].size() && !crossed; ++b) {
                    const auto c = contact(l.lines[i][a], l.lines[i][a + 1], l.lines[j][b], l.lines[j][b + 1], eps);
                    if (c == Contact::cross) crossed = true;
                    else if (c == Contact::touch) touched = true;
                }
            const auto key = std::pair{std::min(i, j), std::max(i, j)};
            if (crossed) crosses.insert(key);
            else if (touched && touches) touches->insert(key);
        }
    }
}

} // namespace

std::vector<Polyline> drawn_edges(const Work& w) {
    std::vector<Polyline> out;
    out.reserve(w.edges.size());
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        Polyline pl;
        pl.edge = e;
        const auto L = w.low(E), H = w.high(E);
        const double xl = w.nodes[L].col, xh = w.nodes[H].col;
        const double yl = w.nodes[L].row, yh = w.nodes[H].row;
        const double h = E.home;
        const double c1 = std::abs(yl - h), c2 = std::abs(yh - h);
        const auto push = [&](const Point p) {
            if (pl.points.empty() || std::abs(pl.points.back().x - p.x) > 1e-9 || std::abs(pl.points.back().y - p.y) > 1e-9) pl.points.push_back(p);
        };
        push({xl, yl});
        if (E.bend != none) {
            const double xb = w.x[E.bend];
            push({xb, yl});
            push({xb + std::abs(yh - yl), yh});
        } else {
            if (c1 > 0) push({xl + c1, h});
            if (c2 > 0) push({xh - c2, h});
        }
        push({xh, yh});
        if (pl.points.size() == 1) pl.points.push_back(pl.points.front());
        out.push_back(std::move(pl));
    }
    return out;
}

void count_crossings(const Work& w, Report& report) {
    // On site: the plan's lines.
    std::vector<std::vector<P>> world;
    for (const auto& e : w.edges) {
        std::vector<P> l;
        for (const auto& p : e.line) l.push_back({p[0], p[1]});
        if (l.size() == 1) l.push_back(l.front());
        world.push_back(std::move(l));
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> real_edges;
    contacts(w, boxes_of(std::move(world)), 1e-9, real_edges, nullptr);
    // On the diagram.
    std::vector<std::vector<P>> drawn;
    for (const auto& pl : drawn_edges(w)) {
        std::vector<P> l;
        for (const auto& p : pl.points) l.push_back({p.x, p.y});
        drawn.push_back(std::move(l));
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> drawn_edges_x, touching;
    contacts(w, boxes_of(std::move(drawn)), 1e-9, drawn_edges_x, &touching);
    const auto by_run = [&](const std::set<std::pair<std::uint32_t, std::uint32_t>>& pairs) {
        std::set<std::pair<std::uint32_t, std::uint32_t>> out;
        for (const auto& [a, b] : pairs) {
            const auto ra = w.edges[a].run, rb = w.edges[b].run;
            if (ra == rb) continue;
            out.insert({std::min(ra, rb), std::max(ra, rb)});
        }
        return out;
    };
    const auto real = by_run(real_edges);
    const auto schematic = by_run(drawn_edges_x);
    report.real_crossings = real.size();
    report.kept_crossings = 0;
    report.extra_crossings = 0;
    for (const auto& p : schematic) {
        if (real.contains(p)) ++report.kept_crossings;
        else ++report.extra_crossings;
    }
    report.overlaps = by_run(touching).size();
    // A switch whose ways leave it the same way.
    const auto lines = drawn_edges(w);
    std::size_t bad = 0;
    report.bad_switch_numbers.clear();
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_) continue;
        const auto first = [&](const std::uint32_t e) -> std::array<double, 2> {
            if (e == none) return {0.0, 0.0};
            const auto& pts = lines[e].points;
            const bool from_low = w.low(w.edges[e]) == v;
            const Point a = from_low ? pts.front() : pts.back();
            const Point b = from_low ? pts[1] : pts[pts.size() - 2];
            const double dx = b.x - a.x, dy = b.y - a.y;
            const double l = std::hypot(dx, dy);
            return l > 0 ? std::array<double, 2>{dx / l, dy / l} : std::array<double, 2>{0.0, 0.0};
        };
        const auto s = first(n.ports[0]), p = first(n.ports[1]), m = first(n.ports[2]);
        const auto same = [](const std::array<double, 2>& a, const std::array<double, 2>& b) {
            return (a[0] != 0 || a[1] != 0) && std::abs(a[0] - b[0]) < 1e-6 && std::abs(a[1] - b[1]) < 1e-6;
        };
        if (same(p, m) || same(s, p) || same(s, m)) {
            ++bad;
            report.bad_switch_numbers.push_back(n.number);
        }
    }
    report.bad_switches = bad;
}

} // namespace openrts::diagram::detail
