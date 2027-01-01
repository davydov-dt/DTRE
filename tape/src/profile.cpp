// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/tape/profile.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace openrts::tape {
namespace {

constexpr double tile_size = 2048.0;

struct Point {
    double s{}; // m along the way
    double y{}; // m
    std::size_t line{};
};

struct Stretch {
    std::size_t a{}, b{}; // points
};

[[nodiscard]] double grade_of(const std::vector<Point>& p, const Stretch& e) {
    const double run = p[e.b].s - p[e.a].s;
    return run > 1e-6 ? (p[e.b].y - p[e.a].y) / run * 1000.0 : 0.0;
}

// The joints where the heights leave the straight by more than the
// tolerance (Douglas-Peucker on height over path): the grades' changes.
[[nodiscard]] std::vector<std::size_t> joints(const std::vector<Point>& p, const std::size_t from, const std::size_t to) {
    std::vector<bool> keep(to - from + 1, false);
    keep.front() = keep.back() = true;
    std::vector<std::pair<std::size_t, std::size_t>> stack{{from, to}};
    while (!stack.empty()) {
        const auto [a, b] = stack.back();
        stack.pop_back();
        if (b <= a + 1) continue;
        const double run = p[b].s - p[a].s;
        double worst = -1.0;
        std::size_t at = a;
        for (std::size_t i = a + 1; i < b; ++i) {
            const double t = run > 1e-9 ? (p[i].s - p[a].s) / run : 0.0;
            const double off = std::abs(p[i].y - (p[a].y + (p[b].y - p[a].y) * t));
            if (off > worst) {
                worst = off;
                at = i;
            }
        }
        if (worst > profile_height_tolerance) {
            keep[at - from] = true;
            stack.push_back({a, at});
            stack.push_back({at, b});
        }
    }
    std::vector<std::size_t> out;
    for (std::size_t i = from; i <= to; ++i)
        if (keep[i - from]) out.push_back(i);
    return out;
}

// Neighbours of near the same grade joined, stretches too short for a grade
// of their own joined to the neighbour nearer in grade.
void join(const std::vector<Point>& p, std::vector<Stretch>& stretches) {
    for (bool changed = true; changed && stretches.size() > 1;) {
        changed = false;
        for (std::size_t k = 0; k + 1 < stretches.size(); ++k) {
            if (std::abs(grade_of(p, stretches[k]) - grade_of(p, stretches[k + 1])) <= profile_grade_join) {
                stretches[k].b = stretches[k + 1].b;
                stretches.erase(stretches.begin() + static_cast<std::ptrdiff_t>(k + 1));
                changed = true;
            }
        }
        // The shortest first.
        std::size_t shortest = SIZE_MAX;
        double length = profile_shortest;
        for (std::size_t k = 0; k < stretches.size(); ++k) {
            const double run = p[stretches[k].b].s - p[stretches[k].a].s;
            if (run < length) {
                length = run;
                shortest = k;
            }
        }
        if (shortest != SIZE_MAX && stretches.size() > 1) {
            const double g = grade_of(p, stretches[shortest]);
            const bool left = shortest > 0;
            const bool right = shortest + 1 < stretches.size();
            const bool to_left =
                left && (!right || std::abs(grade_of(p, stretches[shortest - 1]) - g) <= std::abs(grade_of(p, stretches[shortest + 1]) - g));
            if (to_left) {
                stretches[shortest - 1].b = stretches[shortest].b;
            } else {
                stretches[shortest + 1].a = stretches[shortest].a;
            }
            stretches.erase(stretches.begin() + static_cast<std::ptrdiff_t>(shortest));
            changed = true;
        }
    }
}

} // namespace

TapeProfile tape_profile(const std::vector<simulation::TapeRecord>& records) {
    TapeProfile out;
    const std::size_t n = records.size();
    if (n == 0) return out;
    out.height.resize(n);
    out.grade.assign(n, std::numeric_limits<float>::quiet_NaN());
    bool placed = false;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& r = records[i];
        out.height[i] = r.y;
        placed = placed || r.tile_x != 0 || r.tile_z != 0 || r.x != 0.0f || r.z != 0.0f;
    }
    if (!placed) {
        out.status = TapeProfile::Status::no_coordinates;
        return out;
    }
    out.status = TapeProfile::Status::not_moved;

    // The way the positions trace, cut where they jump; a point each time
    // the car moved (a standing adds none).
    std::vector<Point> points;
    std::vector<std::pair<std::size_t, std::size_t>> pieces; // [first, last] points
    double s = 0.0;
    double last_x = 0.0, last_z = 0.0;
    std::size_t piece_start = 0;
    const auto close_piece = [&] {
        if (points.size() >= piece_start + 2) pieces.push_back({piece_start, points.size() - 1});
        piece_start = points.size();
    };
    for (std::size_t i = 0; i < n; ++i) {
        const auto& r = records[i];
        const double x = r.tile_x * tile_size + r.x;
        const double z = r.tile_z * tile_size + r.z;
        if (i == 0) {
            points.push_back({0.0, r.y, 0});
            last_x = x;
            last_z = z;
            continue;
        }
        const double step = std::hypot(x - last_x, z - last_z);
        const double allowed = (std::max)(std::abs(r.velocity), std::abs(records[i - 1].velocity)) * 2.0 + profile_jump;
        if (step > allowed) {
            close_piece();
            points.push_back({s, r.y, i});
            last_x = x;
            last_z = z;
            continue;
        }
        if (step < 0.05) continue;
        s += step;
        points.push_back({s, r.y, i});
        last_x = x;
        last_z = z;
    }
    close_piece();

    for (std::size_t k = 0; k < pieces.size(); ++k) {
        const auto [from, to] = pieces[k];
        const auto at = joints(points, from, to);
        std::vector<Stretch> stretches;
        for (std::size_t j = 0; j + 1 < at.size(); ++j) stretches.push_back({at[j], at[j + 1]});
        join(points, stretches);
        const std::size_t first_out = out.elements.size();
        for (const auto& e : stretches) {
            ProfileElement element;
            element.first = points[e.a].line;
            element.last = points[e.b].line;
            element.length = points[e.b].s - points[e.a].s;
            element.grade = grade_of(points, e);
            if (element.length < 1.0) continue;
            out.elements.push_back(element);
        }
        // A standing after the piece's last move is on its last grade, up
        // to where the next piece starts (or the tape ends).
        if (out.elements.size() > first_out) {
            const std::size_t next = to + 1 < points.size() ? points[to + 1].line : n;
            out.elements.back().last = (std::max)(out.elements.back().last, next > 0 ? next - 1 : 0);
        }
    }
    for (const auto& e : out.elements) {
        for (std::size_t i = e.first; i <= e.last && i < n; ++i) out.grade[i] = static_cast<float>(e.grade);
    }
    if (!out.elements.empty()) out.status = TapeProfile::Status::ok;
    out.least_height = *std::min_element(out.height.begin(), out.height.end());
    out.most_height = *std::max_element(out.height.begin(), out.height.end());
    return out;
}

} // namespace openrts::tape
