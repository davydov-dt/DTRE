// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track's objects in the route's metres (components.hpp): where each
// connector is, and the pose along an alignment.

#include <array>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <openrts/scene/scene.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/piece.hpp>

namespace openrts::track {

// A connector in the route: its place, the heading out of its object
// (radians), the grade going out (rise per metre), the cant (mm), the
// curvature going out (1/m, right positive along the heading out).
struct Connector {
    glm::dvec3 position{0.0};
    double heading = 0.0;
    double grade = 0.0;
    double cant = 0.0;
    double curvature = 0.0;
};

// A pose along the track in the route.
struct TrackPose {
    glm::dvec3 position{0.0};
    double heading = 0.0;
    double grade = 0.0;
    double cant = 0.0;
    double curvature = 0.0;
};

// A piece's connectors placed by a Transform (rotation and scale applied).
[[nodiscard]] std::vector<Connector> piece_connectors(const TrackPieceDefinition& piece, const scene::Transform& transform);
// Placed by a position and a rotation alone (the magnet's trials).
[[nodiscard]] std::vector<Connector> piece_connectors(const TrackPieceDefinition& piece, const glm::dvec3& position, const glm::dquat& rotation);
// Each connector's curvature going out of the piece (its paths' ends; a
// toe the main route's).
[[nodiscard]] std::vector<double> piece_connector_curvatures(const TrackPieceDefinition& piece);
// A point of a piece's own space in the route.
[[nodiscard]] glm::dvec3 piece_point(const scene::Transform& transform, const glm::dvec3& local);

// An alignment's geometry, worked out once for its points and profile.
struct AlignmentShape {
    AlignmentPlan plan;
    Profile profile;
    explicit AlignmentShape(const TrackAlignment& alignment);
};

// At a chainage, through the object's Transform: its position moves the
// alignment, its rotation turns it (the plan's x and z; heights from the
// profile above the position).
[[nodiscard]] TrackPose alignment_pose(const AlignmentShape& shape, const scene::Transform& transform, double chainage);
// Its start (connector 0) and end (1).
[[nodiscard]] std::array<Connector, 2> alignment_connectors(const AlignmentShape& shape, const scene::Transform& transform);

} // namespace openrts::track
