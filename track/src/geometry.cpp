// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace openrts::track {

glm::dvec2 ahead(const double heading) noexcept { return {std::sin(heading), std::cos(heading)}; }
glm::dvec2 right(const double heading) noexcept { return {std::cos(heading), -std::sin(heading)}; }

double wrap_angle(const double angle) noexcept {
    double a = std::fmod(angle, 2.0 * std::numbers::pi);
    if (a <= -std::numbers::pi) a += 2.0 * std::numbers::pi;
    if (a > std::numbers::pi) a -= 2.0 * std::numbers::pi;
    return a;
}

Element Element::arc(const double radius, const double angle) {
    const double k = radius > 0.0 ? (angle >= 0.0 ? 1.0 : -1.0) / radius : 0.0;
    return {ElementKind::arc, std::abs(angle) * radius, k, k};
}

double Element::curvature(const double s) const noexcept {
    switch (kind) {
    case ElementKind::straight: return 0.0;
    case ElementKind::arc: return curvature_start;
    case ElementKind::clothoid:
        return length > 0.0 ? curvature_start + (curvature_end - curvature_start) * std::clamp(s, 0.0, length) / length : curvature_start;
    }
    return 0.0;
}

double Element::turn(const double at) const noexcept {
    const double s = std::clamp(at, 0.0, length);
    switch (kind) {
    case ElementKind::straight: return length > 0.0 ? skew * s / length : 0.0;
    case ElementKind::arc: return curvature_start * s;
    case ElementKind::clothoid:
        return curvature_start * s + (length > 0.0 ? (curvature_end - curvature_start) * s * s / (2.0 * length) : 0.0);
    }
    return 0.0;
}

PlanPose advance(const PlanPose& start, const Element& element, const double at) {
    const double s = std::clamp(at, 0.0, element.length);
    const double turn = element.turn(s);
    double forward = s, lateral = 0.0;
    switch (element.kind) {
    case ElementKind::straight:
        if (element.skew != 0.0) {
            // RTS's skewed section (simulation/track_geometry.cpp).
            forward = std::cos(turn) * s;
            lateral = std::sin(turn) * s;
        }
        break;
    case ElementKind::arc:
        if (std::abs(element.curvature_start) > 1e-12) {
            const double radius = 1.0 / std::abs(element.curvature_start);
            forward = radius * std::sin(std::abs(turn));
            lateral = radius * (1.0 - std::cos(turn)) * (turn > 0.0 ? 1.0 : -1.0);
        }
        break;
    case ElementKind::clothoid: {
        // Gauss-Legendre, five points a step: exact to degree 9.
        static constexpr std::array<double, 5> nodes{0.0, -0.5384693101056831, 0.5384693101056831, -0.9061798459386640,
                                                     0.9061798459386640};
        static constexpr std::array<double, 5> weights{0.5688888888888889, 0.4786286704993665, 0.4786286704993665,
                                                       0.2369268850561891, 0.2369268850561891};
        const int steps = (std::max)(1, static_cast<int>(std::ceil(s / 2.0)));
        const double step = s / steps;
        forward = lateral = 0.0;
        for (int i = 0; i < steps; ++i) {
            const double middle = (i + 0.5) * step;
            for (std::size_t n = 0; n < nodes.size(); ++n) {
                const double t = element.turn(middle + nodes[n] * step * 0.5);
                forward += weights[n] * std::cos(t) * step * 0.5;
                lateral += weights[n] * std::sin(t) * step * 0.5;
            }
        }
        break;
    }
    }
    return {start.position + ahead(start.heading) * forward + right(start.heading) * lateral, start.heading + turn};
}

} // namespace openrts::track
