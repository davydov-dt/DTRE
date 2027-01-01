// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The rows between near neighbours (builder.hpp, SpacingGap): on a finished
// layout, whoever drew it, the stretches where two tracks standing side by
// side on the ground are drawn with a row between them and nothing on it.

#include <openrts/diagram/builder.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>

namespace openrts::diagram {

std::vector<SpacingGap> spacing_gaps(const Slice& slice, const Layout& layout, const LayoutSource& source) {
    constexpr double step = 5.0;                  // metres between the places looked at
    constexpr double nearest = 2.5, side = 8.0;   // metres across to a neighbour
    constexpr double along_most = step / 2 + 0.6; // metres along the track to the neighbour's place
    // The level pieces, each with its share of its source's stretch: the layout's pieces with
    // one source (an edge between two offsets along its TDB piece), end to end, by their lengths.
    struct Level {
        std::uint32_t edge = no_edge;
        double from = 0.0, to = 0.0; // along the slice's edge, metres from its a, at x0 and at x1
        double x0 = 0.0, x1 = 0.0;
        int row = 0;
        int track = -1;
        std::size_t line = 0; // the level line it is part of
    };
    std::vector<Level> levels;
    const std::size_t n = std::min(layout.tracks.size(), source.pieces.size());
    for (std::size_t i = 0; i < n;) {
        const auto& s = source.pieces[i];
        std::size_t j = i + 1;
        while (j < n && s.edge != no_edge && source.pieces[j].edge == s.edge && std::abs(source.pieces[j].from - s.from) < 1e-9 &&
               std::abs(source.pieces[j].to - s.to) < 1e-9 && std::abs(layout.tracks[j - 1].b.x - layout.tracks[j].a.x) < 1e-6 &&
               std::abs(layout.tracks[j - 1].b.y - layout.tracks[j].a.y) < 1e-6)
            ++j;
        if (s.edge < slice.edges.size()) {
            const auto& E = slice.edges[s.edge];
            const double way = E.to >= E.from ? 1.0 : -1.0;
            double total = 0.0;
            for (std::size_t k = i; k < j; ++k) total += std::hypot(layout.tracks[k].b.x - layout.tracks[k].a.x, layout.tracks[k].b.y - layout.tracks[k].a.y);
            double at = 0.0;
            for (std::size_t k = i; k < j && total > 1e-9; ++k) {
                const auto& t = layout.tracks[k];
                const double len = std::hypot(t.b.x - t.a.x, t.b.y - t.a.y);
                if (std::abs(t.a.y - t.b.y) < 1e-9 && len > 1e-6) {
                    Level l;
                    l.edge = s.edge;
                    l.from = ((s.from + (s.to - s.from) * at / total) - E.from) * way;
                    l.to = ((s.from + (s.to - s.from) * (at + len) / total) - E.from) * way;
                    l.x0 = t.a.x;
                    l.x1 = t.b.x;
                    l.row = static_cast<int>(std::lround(t.a.y));
                    l.track = s.track;
                    levels.push_back(l);
                }
                at += len;
            }
        }
        i = j;
    }
    // The level lines: level pieces on one row meeting end to end.
    std::vector<std::size_t> parent(levels.size());
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    const auto find = [&](std::size_t x) {
        while (parent[x] != x) x = parent[x] = parent[parent[x]];
        return x;
    };
    {
        std::map<std::pair<int, long long>, std::size_t> ends; // (row, column in thousandths): a piece ending there
        for (std::size_t i = 0; i < levels.size(); ++i)
            for (const double x : {levels[i].x0, levels[i].x1}) {
                const auto [it, fresh] = ends.try_emplace({levels[i].row, std::llround(x * 1000.0)}, i);
                if (!fresh) parent[std::max(find(i), find(it->second))] = std::min(find(i), find(it->second));
            }
    }
    for (std::size_t i = 0; i < levels.size(); ++i) levels[i].line = find(i);
    // The places along them on the ground, in squares of `cell` metres.
    struct Place {
        std::size_t level = 0;
        double x = 0.0, z = 0.0, tx = 0.0, tz = 0.0; // the track there and its way (the columns growing)
        double metres = 0.0, column = 0.0;
    };
    std::vector<Place> places;
    constexpr double cell = 10.0;
    const auto cell_of = [](const double v) { return static_cast<long long>(std::floor(v / cell)); };
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const auto& l = levels[i];
        const auto& line = slice.edges[l.edge].line;
        const double length = std::abs(l.to - l.from);
        if (line.size() < 2 || length < 1e-6) continue;
        const int samples = std::max(1, static_cast<int>(std::ceil(length / step)));
        const double way = (l.to >= l.from) == (l.x1 >= l.x0) ? 1.0 : -1.0;
        std::size_t seg = 1;
        double at = 0.0; // the line's length up to its point seg - 1
        const double lo = std::min(l.from, l.to);
        for (int k = 0; k < samples; ++k) {
            const double d = lo + length * (k + 0.5) / samples;
            double len = std::hypot(line[seg][0] - line[seg - 1][0], line[seg][1] - line[seg - 1][1]);
            while (d > at + len && seg + 1 < line.size()) {
                at += len;
                ++seg;
                len = std::hypot(line[seg][0] - line[seg - 1][0], line[seg][1] - line[seg - 1][1]);
            }
            if (len < 1e-9) continue;
            Place p;
            p.level = i;
            const double f = (d - at) / len;
            p.tx = (line[seg][0] - line[seg - 1][0]) / len * way;
            p.tz = (line[seg][1] - line[seg - 1][1]) / len * way;
            p.x = line[seg - 1][0] + (line[seg][0] - line[seg - 1][0]) * f;
            p.z = line[seg - 1][1] + (line[seg][1] - line[seg - 1][1]) * f;
            p.metres = length / samples;
            p.column = l.x0 + (l.x1 - l.x0) * (d - l.from) / (l.to - l.from);
            places.push_back(p);
        }
    }
    // The squares column by column, the filled ones only: by_column[a] .. by_column[a + 1] those of the column a, from the
    // lowest; of[square] .. of[square + 1] its places, in their order.
    struct Square {
        long long at = 0;
        std::uint32_t first = 0;
    };
    long long left = 0, right = -1;
    for (std::size_t i = 0; i < places.size(); ++i) {
        const auto c = cell_of(places[i].x);
        left = i == 0 ? c : std::min(left, c);
        right = i == 0 ? c : std::max(right, c);
    }
    std::vector<std::uint32_t> by_column, in_squares(places.size());
    std::vector<Square> squares;
    {
        struct At {
            long long i, k;
            std::uint32_t place;
        };
        std::vector<At> all;
        all.reserve(places.size());
        for (std::uint32_t q = 0; q < places.size(); ++q) all.push_back({cell_of(places[q].x), cell_of(places[q].z), q});
        std::sort(all.begin(), all.end(), [](const At& a, const At& b) { return std::tie(a.i, a.k, a.place) < std::tie(b.i, b.k, b.place); });
        by_column.assign(static_cast<std::size_t>(right - left + 2), 0);
        for (std::size_t j = 0; j < all.size(); ++j) {
            in_squares[j] = all[j].place;
            if (j > 0 && all[j].i == all[j - 1].i && all[j].k == all[j - 1].k) continue;
            squares.push_back({all[j].k, static_cast<std::uint32_t>(j)});
            ++by_column[static_cast<std::size_t>(all[j].i - left + 1)];
        }
        squares.push_back({0, static_cast<std::uint32_t>(all.size())});
        for (std::size_t c = 1; c < by_column.size(); ++c) by_column[c] += by_column[c - 1];
    }
    // The tracks over each row: between which columns.
    struct Over {
        double x0 = 0.0, x1 = 0.0;
    };
    std::map<int, std::vector<Over>> over_row;
    for (const auto& t : layout.tracks) {
        const double y0 = std::min(t.a.y, t.b.y), y1 = std::max(t.a.y, t.b.y);
        for (int r = static_cast<int>(std::ceil(y0 - 1e-6)); r <= static_cast<int>(std::floor(y1 + 1e-6)); ++r) {
            double a = t.a.x, b = t.b.x;
            if (y1 - y0 > 1e-9) a = b = t.a.x + (t.b.x - t.a.x) * (r - t.a.y) / (t.b.y - t.a.y);
            over_row[r].push_back({std::min(a, b), std::max(a, b)});
        }
    }
    // The empty rows between rows `low` and `high` over the columns x0..x1; 0 where a platform's bar stands there.
    const auto empty_rows = [&](const int low, const int high, const double x0, const double x1) {
        for (const auto& p : layout.platforms)
            if (std::max(p.a.x, p.b.x) > x0 - 0.5 && std::min(p.a.x, p.b.x) < x1 + 0.5 && std::max(p.a.y, p.b.y) > low && std::min(p.a.y, p.b.y) < high) return 0;
        int taken = 0;
        for (auto it = over_row.upper_bound(low); it != over_row.end() && it->first < high; ++it)
            if (std::any_of(it->second.begin(), it->second.end(), [&](const Over& o) { return o.x1 > x0 - 0.5 && o.x0 < x1 + 0.5; })) ++taken;
        return high - low - 1 - taken;
    };
    struct Stretch {
        double metres = 0.0, x0 = 1e300, x1 = -1e300, across = 0.0;
        int rows = 0;
        std::map<int, double> upper, lower; // the tracks along it, metres
        std::map<std::uint32_t, double> upper_edges, lower_edges;
    };
    std::map<std::tuple<std::size_t, std::size_t, int, int>, Stretch> stretches; // the two lines, their rows
    struct Beside {
        std::size_t level = 0; // a level piece
        double along = 0.0;    // the nearest place on it
        std::uint32_t place = 0;
    };
    std::vector<Beside> beside;
    for (std::uint32_t i = 0; i < places.size(); ++i) {
        const auto& p = places[i];
        const auto& L = levels[p.level];
        beside.clear();
        const auto ci = cell_of(p.x), ck = cell_of(p.z);
        for (long long a = std::max(left, ci - 1); a <= std::min(right, ci + 1); ++a) {
            const auto end = squares.begin() + by_column[static_cast<std::size_t>(a - left + 1)];
            auto square = std::lower_bound(squares.begin() + by_column[static_cast<std::size_t>(a - left)], end, ck - 1, [](const Square& s, const long long k) { return s.at < k; });
            for (; square != end && square->at <= ck + 1; ++square) {
                for (std::uint32_t j = square->first; j < (square + 1)->first; ++j) {
                    const auto q = in_squares[j];
                    const auto& Q = places[q];
                    if (levels[Q.level].row < L.row + 2) continue; // each pair from its lower line
                    const double dx = Q.x - p.x, dz = Q.z - p.z;
                    const double along = std::abs(dx * p.tx + dz * p.tz), across = std::abs(p.tx * dz - p.tz * dx);
                    if (along > along_most || across < nearest || across > side) continue;
                    if (std::abs(p.tx * Q.tx + p.tz * Q.tz) < 0.94) continue; // within 20° of its way
                    const auto at = std::find_if(beside.begin(), beside.end(), [&](const Beside& b) { return b.level == Q.level; });
                    if (at == beside.end()) beside.push_back({Q.level, along, q});
                    else if (along < at->along) *at = {Q.level, along, q};
                }
            }
        }
        std::sort(beside.begin(), beside.end(), [](const Beside& a, const Beside& b) { return a.level < b.level; });
        for (const auto& [level, along, place] : beside) {
            const auto& Q = places[place];
            const auto& U = levels[level];
            const double x0 = std::min(p.column, Q.column), x1 = std::max(p.column, Q.column);
            const int rows = empty_rows(L.row, U.row, x0, x1);
            if (rows == 0) continue;
            auto& s = stretches[{L.line, U.line, L.row, U.row}];
            s.metres += p.metres;
            s.across += p.metres * std::abs(p.tx * (Q.z - p.z) - p.tz * (Q.x - p.x));
            s.x0 = std::min(s.x0, x0);
            s.x1 = std::max(s.x1, x1);
            s.rows = std::max(s.rows, rows);
            s.lower[L.track] += p.metres;
            s.upper[U.track] += p.metres;
            s.lower_edges[L.edge] += p.metres;
            s.upper_edges[U.edge] += p.metres;
        }
    }
    const auto name = [&](const std::map<int, double>& tracks) {
        std::string text;
        for (const auto& [t, metres] : tracks)
            if (t >= 0 && static_cast<std::size_t>(t) < slice.tracks.size()) text += (text.empty() ? "" : "+") + slice.tracks[static_cast<std::size_t>(t)].number;
        return text;
    };
    const auto most = [](const std::map<std::uint32_t, double>& edges) {
        std::uint32_t best = no_edge;
        double metres = 0.0;
        for (const auto& [e, m] : edges)
            if (m > metres) {
                metres = m;
                best = e;
            }
        return best;
    };
    std::vector<SpacingGap> out;
    for (const auto& [lines, s] : stretches) {
        if (s.metres < shortest_gap) continue;
        SpacingGap g;
        g.upper = name(s.upper);
        g.lower = name(s.lower);
        g.upper_row = std::get<3>(lines);
        g.lower_row = std::get<2>(lines);
        g.rows = s.rows;
        g.metres = s.metres;
        g.across = s.across / s.metres;
        g.x0 = s.x0;
        g.x1 = s.x1;
        g.upper_edge = most(s.upper_edges);
        g.lower_edge = most(s.lower_edges);
        out.push_back(std::move(g));
    }
    std::sort(out.begin(), out.end(), [](const SpacingGap& a, const SpacingGap& b) {
        return std::tie(a.x0, a.lower_row, a.upper_row, a.x1) < std::tie(b.x0, b.lower_row, b.upper_row, b.x1);
    });
    return out;
}

} // namespace openrts::diagram
