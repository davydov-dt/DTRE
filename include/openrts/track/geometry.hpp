// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track's plan curves (docs/editor.md, stage 4): straights, arcs and
// clothoids, in MSTS's frame as the rest of openRTS has it: x east, z
// north, y up; a heading h runs along (sin h, cos h) in (x, z); a positive
// turn is to the right (the heading grows), as tsection.dat's arcs. A
// curvature is the heading's change per metre (1/m, right positive).

#include <cstdint>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::track {

// A point of the plan and the way the track runs there.
struct PlanPose {
    glm::dvec2 position{0.0}; // (x, z)
    double heading = 0.0;     // radians
};

// The ahead and right unit vectors of a heading, in (x, z).
[[nodiscard]] glm::dvec2 ahead(double heading) noexcept;
[[nodiscard]] glm::dvec2 right(double heading) noexcept;
// Wrapped to (-pi, pi].
[[nodiscard]] double wrap_angle(double angle) noexcept;

enum class ElementKind : std::uint8_t {
    straight,
    arc,      // constant curvature
    clothoid, // curvature linear in the distance along it
};

// One element of a curve. A straight may be skewed (an MSTS skewed
// section, `skew` radians): RTS bends it by the skew times the fraction
// run (simulation/track_geometry.cpp), and so does this.
struct Element {
    ElementKind kind = ElementKind::straight;
    double length = 0.0;
    double curvature_start = 0.0; // an arc's both ends the same
    double curvature_end = 0.0;
    double skew = 0.0;

    [[nodiscard]] static Element straight(double length) { return {ElementKind::straight, length}; }
    // `radius` > 0; `angle` radians, positive to the right.
    [[nodiscard]] static Element arc(double radius, double angle);
    [[nodiscard]] static Element clothoid(double length, double curvature_start, double curvature_end) {
        return {ElementKind::clothoid, length, curvature_start, curvature_end};
    }
    [[nodiscard]] double curvature(double s) const noexcept;
    // The heading's change over the first s metres.
    [[nodiscard]] double turn(double s) const noexcept;
};

// The pose `s` metres along an element (clamped to it) that starts at
// `start`. Arcs and skews as RTS has them; clothoids by Gauss-Legendre over
// steps of at most 2 m (within a micrometre for any track's curvature).
[[nodiscard]] PlanPose advance(const PlanPose& start, const Element& element, double s);

// A curve's pose by numerical integration of its heading (adaptive
// Simpson to `tolerance` metres): the tests' reference, and the formulas'
// sections later (TrackFormula). `heading(s)` is the heading s metres on.
template <typename Heading>
[[nodiscard]] glm::dvec2 integrate_plan(const Heading& heading, double length, double tolerance);

} // namespace openrts::track

#include <openrts/track/geometry_impl.hpp>
