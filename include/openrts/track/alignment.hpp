// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A TrackAlignment's geometry (docs/editor.md, stage 4): the plan of a
// chain of intersection points (each with its radius and the lengths of its
// transition curves in and out), the vertical profile (heights by chainage,
// the vertical curves' radii) and the cant (set at the intersection points,
// run out along the transitions).
//
// The plan, at an intersection point turning by D: the transition in (a
// clothoid from straight to 1/R), the arc, the transition out; the arc
// turns by D less half of each transition's length over R. Where the
// tangent points fall comes from the curve's end: the tangent lengths in
// and out solve TS + T1 * ahead(in) + T2 * ahead(out) = the curve's end
// (unequal transitions too). Between curves, straights.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <openrts/track/geometry.hpp>

namespace openrts::track {

struct AlignmentPoint;
struct ProfilePoint;

// What is wrong with an alignment's points (the "Issues" list's, later).
enum class AlignmentIssueKind : std::uint8_t {
    too_few_points,       // fewer than two
    same_point,           // two points in one place: no leg between them
    sharp_corner,         // an intersection point turns without a radius
    turns_back,           // a point turns by 180 degrees or more
    transitions_too_long, // the transitions turn more than the point: shortened
    curves_overlap,       // a curve starts before the one before it ends
};

struct AlignmentIssue {
    AlignmentIssueKind kind = AlignmentIssueKind::too_few_points;
    std::size_t point = 0; // the point it is about
};

// One element along the alignment: where it starts (chainage, plan pose)
// and the cant at its ends (mm).
struct AlignmentElement {
    Element element;
    double chainage = 0.0;
    PlanPose start;
    double cant_start = 0.0;
    double cant_end = 0.0;
    std::size_t point = 0; // of the points given: the one whose curve it is, a straight's the one it runs to
};

struct AlignmentPlan {
    std::vector<AlignmentElement> elements;
    double length = 0.0;
    // The first point, heading along the first leg (the pose with no elements).
    PlanPose origin;
    std::vector<AlignmentIssue> issues;

    // At a chainage (clamped to the alignment).
    [[nodiscard]] PlanPose at(double chainage) const;
    [[nodiscard]] double curvature(double chainage) const;
    // mm; linear along each element.
    [[nodiscard]] double cant(double chainage) const;
    [[nodiscard]] PlanPose end() const;
    // The element holding a chainage.
    [[nodiscard]] std::size_t element_at(double chainage) const;
};

// The plan of points given in a plane (x, z); the first and the last are
// the ends (their radius, transitions and cant not used).
[[nodiscard]] AlignmentPlan plan_alignment(std::span<const AlignmentPoint> points);

// The vertical profile: heights by chainage (m, above the alignment's
// origin), the grade straight between points, and at an inner point with
// a radius a vertical curve (a parabola, as railway design draws it, of
// length radius * the change of grade) centred on it. Before the first
// point and after the last the grade runs on. None: level.
class Profile {
public:
    explicit Profile(std::span<const ProfilePoint> points);
    [[nodiscard]] double height(double chainage) const;
    // Rise per metre.
    [[nodiscard]] double grade(double chainage) const;

private:
    struct Point {
        double chainage, height, radius;
    };
    std::vector<Point> points_;
    std::vector<double> grades_; // between point i and i + 1
};

} // namespace openrts::track
