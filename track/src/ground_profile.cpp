// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/ground_profile.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace openrts::track {

void fit_vertical_curves(std::vector<ProfilePoint>& points, const double radius) {
    for (std::size_t k = 1; k + 1 < points.size(); ++k) {
        const auto& a = points[k - 1];
        auto& b = points[k];
        const auto& c = points[k + 1];
        const double left = b.chainage - a.chainage, right = c.chainage - b.chainage;
        if (left <= 1e-6 || right <= 1e-6) continue;
        const double change = std::abs((c.height - b.height) / right - (b.height - a.height) / left);
        if (change < 1e-6) continue;
        b.radius = (std::min)(radius, 0.9 * (std::min)(left, right) / change);
    }
}

namespace {

// Heights where there is no ground: between those beside, or the nearest.
bool fill_gaps(std::vector<std::optional<double>>& heights, std::vector<double>& out) {
    const auto n = heights.size();
    out.assign(n, 0.0);
    std::optional<std::size_t> last;
    for (std::size_t i = 0; i < n; ++i) {
        if (!heights[i]) continue;
        out[i] = *heights[i];
        const std::size_t from = last ? *last + 1 : 0;
        for (std::size_t k = from; k < i; ++k)
            out[k] = last ? out[*last] + (out[i] - out[*last]) * static_cast<double>(k - *last) / static_cast<double>(i - *last) : out[i];
        last = i;
    }
    if (!last) return false;
    for (std::size_t k = *last + 1; k < n; ++k) out[k] = out[*last];
    return true;
}

// The mean over `reach` samples each way (fewer near the ends).
std::vector<double> smoothed(const std::vector<double>& h, const std::size_t reach) {
    const auto n = h.size();
    std::vector<double> sum(n + 1, 0.0), out(n);
    for (std::size_t i = 0; i < n; ++i) sum[i + 1] = sum[i] + h[i];
    for (std::size_t i = 0; i < n; ++i) {
        const auto r = (std::min)({reach, i, n - 1 - i});
        out[i] = (sum[i + r + 1] - sum[i - r]) / static_cast<double>(2 * r + 1);
    }
    return out;
}

} // namespace

GroundProfile ground_profile(const double length, const std::function<std::optional<double>(double)>& ground, const ProfileEnd& start,
                             const ProfileEnd& end, const GroundProfileSettings& settings) {
    GroundProfile out;
    if (!(length > 0.0) || !ground) return out;
    const auto n = static_cast<std::size_t>(std::clamp(std::ceil(length / (std::max)(settings.step, 0.5)), 2.0, 20000.0));
    const double ds = length / static_cast<double>(n);
    std::vector<std::optional<double>> taken(n + 1);
    for (std::size_t i = 0; i <= n; ++i) taken[i] = ground(ds * static_cast<double>(i));
    std::vector<double> g;
    if (!fill_gaps(taken, g)) return out;

    // Where the profile is free: past the ends' own grades.
    const double kept = (std::min)(length / 3.0, 50.0);
    const double from = start.grade ? kept : 0.0, to = length - (end.grade ? kept : 0.0);
    const double from_height = start.height + (start.grade ? *start.grade * kept : 0.0);
    const double to_height = end.height - (end.grade ? *end.grade * kept : 0.0);
    double limit = (std::max)(settings.max_grade, 0.0);
    // The ends too far apart for it: as gentle as they let.
    if (const double needed = std::abs(to_height - from_height) / (to - from); needed > limit) {
        out.over_limit = needed > limit + 1e-9;
        limit = needed;
    }

    // As near the ground as a line no steeper than the limit comes: halfway
    // between the lowest such line over it and the highest under it (as
    // deep in it as high over it); through the ends.
    const auto level = smoothed(g, static_cast<std::size_t>((std::max)(settings.smooth, 0.0) / ds));
    std::vector<double> over = level, under = level;
    const double rise = limit * ds;
    for (std::size_t i = 1; i <= n; ++i) {
        under[i] = (std::min)(under[i], under[i - 1] + rise);
        over[i] = (std::max)(over[i], over[i - 1] - rise);
    }
    for (std::size_t i = n; i-- > 0;) {
        under[i] = (std::min)(under[i], under[i + 1] + rise);
        over[i] = (std::max)(over[i], over[i + 1] - rise);
    }
    const auto line = [&](const double s) {
        const double at = std::clamp(s / ds, 0.0, static_cast<double>(n));
        const auto i = (std::min)(static_cast<std::size_t>(at), n - 1);
        const double t = at - static_cast<double>(i);
        const double height = ((over[i] + under[i]) * (1.0 - t) + (over[i + 1] + under[i + 1]) * t) * 0.5;
        const double low = (std::max)(from_height - limit * (s - from), to_height - limit * (to - s));
        const double high = (std::min)(from_height + limit * (s - from), to_height + limit * (to - s));
        return std::clamp(height, low, (std::max)(low, high));
    };

    // Runs of one grade: the points a run apart, those left out that lie
    // on the line of their neighbours (a chord of a line no steeper than
    // the limit is no steeper).
    const auto runs = static_cast<std::size_t>((std::max)(std::round((to - from) / (std::max)(settings.run, 1.0)), 2.0));
    struct At {
        double s = 0.0, height = 0.0;
    };
    std::vector<At> places;
    for (std::size_t i = 0; i <= runs; ++i) {
        const double s = i == runs ? to : from + (to - from) * static_cast<double>(i) / static_cast<double>(runs);
        places.push_back({s, i == 0 ? from_height : i == runs ? to_height : line(s)});
    }
    std::vector<At> chosen{places.front()};
    for (std::size_t first = 0; first + 1 < places.size();) {
        std::size_t last = first + 1;
        for (std::size_t next = first + 2; next < places.size(); ++next) {
            const double grade = (places[next].height - places[first].height) / (places[next].s - places[first].s);
            bool near = true;
            for (std::size_t k = first + 1; k < next && near; ++k)
                near = std::abs(places[first].height + grade * (places[k].s - places[first].s) - places[k].height) <= settings.tolerance;
            if (!near) break;
            last = next;
        }
        chosen.push_back(places[last]);
        first = last;
    }
    if (start.grade) chosen.insert(chosen.begin(), {0.0, start.height});
    if (end.grade) chosen.push_back({length, end.height});

    out.points.reserve(chosen.size());
    for (const auto& p : chosen) out.points.push_back({.chainage = p.s, .height = p.height - start.height, .radius = 0.0});
    fit_vertical_curves(out.points, settings.vertical_radius);
    for (std::size_t i = 1; i < chosen.size(); ++i)
        out.steepest = (std::max)(out.steepest, std::abs(chosen[i].height - chosen[i - 1].height) / (std::max)(chosen[i].s - chosen[i - 1].s, 1e-9));
    std::size_t k = 0;
    for (std::size_t i = 0; i <= n; ++i) {
        if (!taken[i]) continue;
        const double s = ds * static_cast<double>(i);
        while (k + 2 < chosen.size() && chosen[k + 1].s < s) ++k;
        const double t = std::clamp((s - chosen[k].s) / (std::max)(chosen[k + 1].s - chosen[k].s, 1e-9), 0.0, 1.0);
        const double height = chosen[k].height + (chosen[k + 1].height - chosen[k].height) * t;
        out.cut = (std::max)(out.cut, *taken[i] - height);
        out.fill = (std::max)(out.fill, height - *taken[i]);
    }
    return out;
}

} // namespace openrts::track
