// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// integrate_plan's body (geometry.hpp): adaptive Simpson on (sin, cos) of
// the heading, in steps of at most half a metre.

#include <algorithm>
#include <cmath>

namespace openrts::track {
namespace detail {

template <typename Heading>
glm::dvec2 simpson_step(const Heading& heading, const double a, const double b, const glm::dvec2& fa, const glm::dvec2& fm,
                        const glm::dvec2& fb, const glm::dvec2& whole, const double tolerance, const int depth) {
    const double m = 0.5 * (a + b);
    const double lm = 0.5 * (a + m), rm = 0.5 * (m + b);
    const auto f = [&](const double s) {
        const double h = heading(s);
        return glm::dvec2{std::sin(h), std::cos(h)};
    };
    const glm::dvec2 flm = f(lm), frm = f(rm);
    const glm::dvec2 left = (m - a) / 6.0 * (fa + 4.0 * flm + fm);
    const glm::dvec2 right = (b - m) / 6.0 * (fm + 4.0 * frm + fb);
    const glm::dvec2 error = left + right - whole;
    if (depth <= 0 || (std::abs(error.x) <= 15.0 * tolerance && std::abs(error.y) <= 15.0 * tolerance))
        return left + right + error / 15.0;
    return simpson_step(heading, a, m, fa, flm, fm, left, 0.5 * tolerance, depth - 1)
           + simpson_step(heading, m, b, fm, frm, fb, right, 0.5 * tolerance, depth - 1);
}

} // namespace detail

template <typename Heading>
glm::dvec2 integrate_plan(const Heading& heading, const double length, const double tolerance) {
    glm::dvec2 sum{0.0};
    if (!(length > 0.0)) return sum;
    const int steps = (std::max)(1, static_cast<int>(std::ceil(length / 0.5)));
    const double step = length / steps;
    const double each = tolerance / steps;
    const auto f = [&](const double s) {
        const double h = heading(s);
        return glm::dvec2{std::sin(h), std::cos(h)};
    };
    for (int i = 0; i < steps; ++i) {
        const double a = i * step, b = (i + 1 == steps) ? length : (i + 1) * step;
        const glm::dvec2 fa = f(a), fm = f(0.5 * (a + b)), fb = f(b);
        const glm::dvec2 whole = (b - a) / 6.0 * (fa + 4.0 * fm + fb);
        sum += detail::simpson_step(heading, a, b, fa, fm, fb, whole, each, 40);
    }
    return sum;
}

} // namespace openrts::track
