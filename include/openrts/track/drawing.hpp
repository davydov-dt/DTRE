// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Drawing track freely (docs/editor.md, stage 4): an alignment through
// points clicked on the ground, from a connector and/or to one (the
// magnet's), and an alignment's centre line sampled for the game to draw
// (formats::TrackCurve: the dynamic track's piece bent along it).

#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/model.hpp>

namespace openrts::track {

struct DrawSettings {
    double radius = 300.0;    // m, each corner's (less where its legs are short)
    double transition = 0.0;  // m, each curve's transitions in and out
    double vertical_radius = 5000.0; // m, where the grade changes (less where short)
    // The profile along the ground (track/ground_profile.hpp), no steeper
    // than `max_grade` (rise over run): the ground's height at a route
    // place, nothing where there is none. Not given: straight between the
    // ends' heights.
    std::function<std::optional<double>(double x, double z)> ground{};
    double max_grade = 0.010;
};

// An alignment drawn: its origin (the first point, in the route's metres),
// its points and profile from it, and what is wrong with its plan.
struct DrawnAlignment {
    glm::dvec3 origin{0.0};
    std::vector<AlignmentPoint> points;
    std::vector<ProfilePoint> profile;
    std::vector<AlignmentIssue> issues;
    // Its profile along the ground (none: there is none, or not asked).
    struct AlongGround {
        double steepest = 0.0;        // rise over run
        double cut = 0.0, fill = 0.0; // m: the deepest under the ground, the highest over it
        bool over_limit = false;      // the ends' heights are too far apart for the limit
    };
    std::optional<AlongGround> along_ground;
    [[nodiscard]] bool ok() const noexcept { return points.size() >= 2; }
    // Into an alignment's component (its joints left as they are).
    void apply(TrackAlignment& alignment) const {
        alignment.points = points;
        alignment.profile = profile;
    }
};

// Through `points` (route metres, each a corner at the settings' radius,
// less where its legs are too short for it): from `start` (a connector the
// alignment goes on from: the first leg along its heading, the first point
// put on that line) and/or to `end` (the last leg into it, a corner added
// on its line). Heights: from the start's and the end's, their grades kept
// near them, between them along the ground as the settings say, else
// straight; without an end, the last point's. Its joints are left free
// (join() them to the connectors).
[[nodiscard]] DrawnAlignment draw_alignment(const std::optional<Connector>& start, std::span<const glm::dvec3> points,
                                            const std::optional<Connector>& end, const DrawSettings& settings);

// Its centre line for the game, every `step` metres and at each element's
// ends: from the object's origin in the route's axes (its rotation turned
// in), with its heading, grade and the cant as a roll (the outer rail up).
[[nodiscard]] formats::TrackCurve alignment_curve(const AlignmentShape& shape, const scene::Transform& transform, double step = 1.0);

// A centre line from its poses in the route at the chainages `at` (in
// order), its samples from `origin`; the cant rolls to the curve's outer
// side, where it runs straight to `straight_side`'s (+1 right, -1 left, 0
// none). Its hash over all the samples.
[[nodiscard]] formats::TrackCurve sampled_curve(std::span<const double> at, const std::function<TrackPose(double)>& pose,
                                                const glm::dvec3& origin, int straight_side = 0);

} // namespace openrts::track
