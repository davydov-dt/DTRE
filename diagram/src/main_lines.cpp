// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The main lines through a station (builder_work.hpp, main_lines): what a
// dispatcher's diagram draws straight from one side to the other, the rest
// of the station round them (a dispatcher among the testers, 2026-12-27:
// «главные пути не должны иметь отклонений», on Околицы's 2БВ and 1БВ, which
// went on level and then slanted away to 2А and 1А).
//
// Found on the graph, not by the tracks' names: a main track goes under many
// («II», «2БВ», «2А» are one line at Околицы). What counts first is the
// switches passed straight: «стрелками и по стрелкам ломать нельзя», the same
// dispatcher; a main track may bend between its switches, the way that turns
// off at one is the branch. Краснодар-1's IIА goes straight over 3 to 1 so,
// and its IА over 4 to 42.

#include "builder_work.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <tuple>

namespace openrts::diagram::detail {
namespace {

constexpr double minus_metres = 3000.0; // a switch by the minus weighs as much way
constexpr double main_share = 0.5;      // a main track's metres count so
constexpr double odd_pair = minus_metres / 2; // from one track of a double line to the other's: less than a switch by the minus
constexpr std::size_t most_minus = 1;   // by two or more it goes over a crossover: no line passes that straight
constexpr double no_way_out = 1.5 * minus_metres; // straight on to the rails' end: a way out over one of them before it

struct Way {
    double cost = 0.0;
    std::size_t minus = 0;
    std::uint32_t from = none, to = none; // the ways out (to none: the rails' end)
    std::vector<std::uint32_t> edges;
};

} // namespace

std::vector<std::vector<std::uint32_t>> main_lines(const Work& w) {
    const auto port = [&](const std::uint32_t v, const std::uint32_t e) {
        for (int p = 0; p < 3; ++p)
            if (w.nodes[v].ports[p] == e) return p;
        return -1;
    };
    // The edges one may go on by from the edge e at its node v, each with its switch by the minus.
    const auto onward = [&](const std::uint32_t v, const std::uint32_t e, const auto& take) {
        const auto& n = w.nodes[v];
        if (n.kind == Node::Kind::joint) {
            for (const auto o : w.adjacent[v])
                if (o != e) take(o, false);
        } else if (n.kind == Node::Kind::switch_) {
            const int p = port(v, e);
            if (p == 0) {
                if (n.ports[1] != none) take(n.ports[1], false);
                if (n.ports[2] != none) take(n.ports[2], true);
            } else if (p > 0 && n.ports[0] != none) {
                take(n.ports[0], p == 2);
            }
        }
    };
    // The main tracks: I, IIА… by their number; where the station has none so, 1 and 2 with any letter.
    std::vector<char> mains;
    if (w.slice) {
        for (const auto& t : w.slice->tracks) mains.push_back(t.main);
        if (std::find(mains.begin(), mains.end(), 1) == mains.end())
            for (std::size_t t = 0; t < mains.size(); ++t) {
                const auto& track = w.slice->tracks[t];
                const auto& n = track.number;
                mains[t] = track.park.empty() && !n.empty() && (n[0] == '1' || n[0] == '2') && (n.size() == 1 || n[1] < '0' || n[1] > '9');
            }
    }
    const auto is_main = [&](const Edge& e) { return e.track >= 0 && static_cast<std::size_t>(e.track) < mains.size() && mains[static_cast<std::size_t>(e.track)]; };
    const auto weight = [&](const Edge& e) { return e.length * (is_main(e) ? main_share : 1.0); };
    // The ways out on the left: the station lies to the right of them.
    const auto out_left = [&](const std::uint32_t v) {
        const auto e = w.adjacent[v].front();
        return w.nodes[w.other(w.edges[e], v)].s >= w.nodes[v].s;
    };
    std::vector<std::uint32_t> left, right;
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v)
        if (w.nodes[v].kind == Node::Kind::cut && !w.adjacent[v].empty()) (out_left(v) ? left : right).push_back(v);

    // A way out's entry signal: a double line's track that trains come in by (0), or go out by, its
    // signal the wrong track's (1); -1: none, or nothing to tell them by.
    const auto side_of = [&](const std::uint32_t v) {
        if (!w.slice || w.nodes[v].slice_node == none) return -1;
        const int g = w.slice->nodes[w.nodes[v].slice_node].signal;
        return g < 0 ? -1 : w.slice->signals[static_cast<std::size_t>(g)].wrong_track ? 1 : 0;
    };
    const auto double_line = [&](const std::vector<std::uint32_t>& side) {
        return std::any_of(side.begin(), side.end(), [&](const auto v) { return side_of(v) == 1; });
    };
    // Where both sides are double lines, the track trains come in by on one side is the one they go
    // out by on the other (Н to ЧД, НД to Ч), where the switches lead there straight.
    const bool doubles = double_line(left) && double_line(right);

    std::set<std::uint32_t> ends, runs;
    const std::size_t E = w.edges.size();
    const auto taken = [&](const std::uint32_t e) { return w.edges[e].run != none && runs.contains(w.edges[e].run); };
    // The least way from the way out `start` to a free one on the right, past the lines found.
    const auto way_from = [&](const std::uint32_t start) -> std::optional<Way> {
        std::vector<double> best(2 * E, 1e300); // to an edge's far end, by the edge and the way along it (0: a to b)
        std::vector<std::uint32_t> before(2 * E, none);
        std::vector<std::size_t> minus(2 * E, 0);
        using Item = std::tuple<double, std::uint32_t>;
        std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
        const auto first = w.adjacent[start].front();
        if (taken(first)) return std::nullopt;
        const std::uint32_t at = 2 * first + (w.edges[first].a == start ? 0u : 1u);
        best[at] = weight(w.edges[first]);
        queue.push({best[at], at});
        std::optional<Way> out;
        while (!queue.empty()) {
            const auto [cost, k] = queue.top();
            queue.pop();
            if (cost > best[k]) continue;
            const std::uint32_t e = k / 2;
            const std::uint32_t v = k % 2 == 0 ? w.edges[e].b : w.edges[e].a;
            if (w.nodes[v].kind == Node::Kind::cut) {
                if (ends.contains(v) || std::find(right.begin(), right.end(), v) == right.end() || minus[k] > most_minus) continue;
                const int a = side_of(start), b = side_of(v);
                const double whole = cost + (doubles && a >= 0 && a == b ? odd_pair : 0.0);
                if (out && out->cost <= whole) continue;
                out = Way{whole, minus[k], start, v, {}};
                for (auto x = k; x != none; x = before[x]) out->edges.push_back(x / 2);
                std::reverse(out->edges.begin(), out->edges.end());
                continue;
            }
            onward(v, e, [&](const std::uint32_t o, const bool by_minus) {
                if (taken(o)) return;
                const std::uint32_t next = 2 * o + (w.edges[o].a == v ? 0u : 1u);
                const double c = cost + weight(w.edges[o]) + (by_minus ? minus_metres : 0.0);
                if (c >= best[next]) return;
                best[next] = c;
                before[next] = k;
                minus[next] = minus[k] + (by_minus ? 1 : 0);
                queue.push({c, next});
            });
        }
        return out;
    };
    std::vector<std::vector<std::uint32_t>> lines;
    const auto add = [&](const std::vector<std::uint32_t>& edges) {
        std::vector<std::uint32_t> line;
        for (const auto e : edges)
            if (const auto r = w.edges[e].run; r != none && (line.empty() || line.back() != r)) line.push_back(r);
        runs.insert(line.begin(), line.end());
        lines.push_back(std::move(line));
    };
    // Straight on from a way out to the rails' end, or to where it joins another line.
    const auto straight_from = [&](const std::uint32_t start) -> std::optional<Way> {
        Way way{no_way_out, 0, start, none, {}};
        std::uint32_t v = start, e = w.adjacent[start].front();
        for (std::size_t step = 0; step < E && e != none && !taken(e); ++step) {
            way.cost += weight(w.edges[e]);
            way.edges.push_back(e);
            v = w.other(w.edges[e], v);
            if (w.nodes[v].kind == Node::Kind::turn) way.cost += no_way_out; // it goes on there, back: past every other way
            std::uint32_t on = none;
            onward(v, e, [&](const std::uint32_t o, const bool by_minus) {
                if (!by_minus) on = o;
            });
            e = on;
        }
        return way.edges.empty() ? std::nullopt : std::optional(std::move(way));
    };
    const auto has_main = [&](const Way& way) {
        return std::any_of(way.edges.begin(), way.edges.end(), [&](const auto e) { return is_main(w.edges[e]); });
    };
    // The least way of all first, then the least of the rest past it. A main line has a main track on
    // it, unless it goes straight from side to side.
    for (;;) {
        std::optional<Way> least;
        const auto take = [&](std::optional<Way> way) {
            if (way && ((way->to != none && way->minus == 0) || has_main(*way)) && (!least || way->cost < least->cost)) least = std::move(way);
        };
        for (const auto start : left)
            if (!ends.contains(start)) take(way_from(start));
        for (const auto* side : {&left, &right})
            for (const auto start : *side)
                if (!ends.contains(start)) take(straight_from(start));
        if (!least) break;
        add(least->edges);
        ends.insert(least->from);
        if (least->to != none) ends.insert(least->to);
    }
    return lines;
}

std::size_t main_steps(const Work& w, const std::vector<std::vector<std::uint32_t>>& lines, std::vector<std::pair<std::uint32_t, std::uint32_t>>* joints) {
    std::size_t steps = 0;
    for (std::uint32_t l = 0; l < lines.size(); ++l) {
        int last = -1;
        for (std::uint32_t k = 0; k < lines[l].size(); ++k) {
            const int u = w.runs[lines[l][k]].unit;
            if (u < 0) continue;
            const int by = last < 0 ? 0 : std::abs(w.units[static_cast<std::size_t>(u)].row - w.units[static_cast<std::size_t>(last)].row);
            if (by > 0 && joints) joints->emplace_back(l, k);
            steps += static_cast<std::size_t>(by);
            last = u;
        }
    }
    return steps;
}

int main_port(const Work& w, const std::uint32_t v) {
    const auto& n = w.nodes[v];
    if (w.main_edges.empty() || n.kind != Node::Kind::switch_ || n.ports[0] == none || !w.main_edges[n.ports[0]]) return 0;
    for (const auto& sp : w.slips)
        if (sp.lw == v || sp.le == v || sp.dw == v || sp.de == v) return 0;
    for (const int p : {1, 2})
        if (n.ports[p] != none && w.main_edges[n.ports[p]]) return p;
    return 0;
}

std::size_t main_turns(const Work& w, std::vector<std::string>* at) {
    if (w.main_edges.empty()) return 0;
    const auto lines = drawn_edges(w);
    std::size_t turns = 0;
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const int p = main_port(w, v);
        if (p == 0) continue;
        for (const int k : {0, p}) {
            const auto e = w.nodes[v].ports[k];
            const auto& line = lines[e].points;
            if (line.size() < 2) continue;
            const bool low = w.low(w.edges[e]) == v;
            const auto &a = low ? line[0] : line[line.size() - 1], &b = low ? line[1] : line[line.size() - 2];
            if (std::abs(a.y - b.y) < 1e-9) continue;
            ++turns;
            if (at) at->push_back(w.nodes[v].number);
        }
    }
    return turns;
}

} // namespace openrts::diagram::detail
