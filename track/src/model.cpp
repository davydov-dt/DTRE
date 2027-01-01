// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/model.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

#include <glm/gtc/quaternion.hpp>

namespace openrts::track {

namespace {

glm::dquat rotation_of(const scene::Transform& transform) {
    const auto& q = transform.rotation;
    return glm::dquat(q.w, q.x, q.y, q.z);
}

// A direction of the object's space in the route: its heading and grade.
std::pair<double, double> heading_grade(const glm::dvec3& d) {
    const double plan = std::sqrt(d.x * d.x + d.z * d.z);
    return {std::atan2(d.x, d.z), plan > 1e-12 ? d.y / plan : 0.0};
}

} // namespace

glm::dvec3 piece_point(const scene::Transform& transform, const glm::dvec3& local) {
    return transform.position + rotation_of(transform) * (local * glm::dvec3(transform.scale));
}

std::vector<double> piece_connector_curvatures(const TrackPieceDefinition& piece) {
    std::vector<double> out(piece.connectors.size(), 0.0);
    std::vector<bool> set(piece.connectors.size(), false);
    // The main route's path first: a toe takes its curvature.
    std::vector<std::size_t> order;
    if (piece.main_route && *piece.main_route < piece.paths.size()) order.push_back(*piece.main_route);
    for (std::size_t i = 0; i < piece.paths.size(); ++i)
        if (order.empty() || order.front() != i) order.push_back(i);
    for (const auto i : order) {
        const auto& path = piece.paths[i];
        if (path.elements.empty()) continue;
        const auto last = path.elements.back().element();
        if (path.to < out.size() && !set[path.to]) {
            out[path.to] = last.curvature(last.length);
            set[path.to] = true;
        }
        const auto first = path.elements.front().element();
        if (path.from < out.size() && !set[path.from]) {
            out[path.from] = -first.curvature(0.0);
            set[path.from] = true;
        }
    }
    return out;
}

std::vector<Connector> piece_connectors(const TrackPieceDefinition& piece, const glm::dvec3& position, const glm::dquat& rotation) {
    std::vector<Connector> result;
    result.reserve(piece.connectors.size());
    constexpr double degrees = std::numbers::pi / 180.0;
    const auto curvatures = piece_connector_curvatures(piece);
    for (std::size_t i = 0; i < piece.connectors.size(); ++i) {
        const auto& c = piece.connectors[i];
        const double h = c.heading * degrees;
        const auto [heading, grade] = heading_grade(rotation * glm::dvec3(std::sin(h), 0.0, std::cos(h)));
        result.push_back({position + rotation * glm::dvec3(c.position), heading, grade, 0.0, curvatures[i]});
    }
    return result;
}

std::vector<Connector> piece_connectors(const TrackPieceDefinition& piece, const scene::Transform& transform) {
    std::vector<Connector> result;
    result.reserve(piece.connectors.size());
    const auto rotation = rotation_of(transform);
    constexpr double degrees = std::numbers::pi / 180.0;
    const auto curvatures = piece_connector_curvatures(piece);
    for (std::size_t i = 0; i < piece.connectors.size(); ++i) {
        const auto& c = piece.connectors[i];
        const double h = c.heading * degrees;
        const auto [heading, grade] = heading_grade(rotation * glm::dvec3(std::sin(h), 0.0, std::cos(h)));
        result.push_back({piece_point(transform, glm::dvec3(c.position)), heading, grade, 0.0, curvatures[i]});
    }
    return result;
}

AlignmentShape::AlignmentShape(const TrackAlignment& alignment)
    : plan(plan_alignment(alignment.points)), profile(alignment.profile) {}

TrackPose alignment_pose(const AlignmentShape& shape, const scene::Transform& transform, const double chainage) {
    const double s = std::clamp(chainage, 0.0, shape.plan.length);
    const auto plan = shape.plan.at(s);
    const auto rotation = rotation_of(transform);
    TrackPose pose;
    pose.position = transform.position + rotation * glm::dvec3(plan.position.x, shape.profile.height(s), plan.position.y);
    const auto [heading, tilt] = heading_grade(rotation * glm::dvec3(std::sin(plan.heading), 0.0, std::cos(plan.heading)));
    pose.heading = heading;
    pose.grade = shape.profile.grade(s) + tilt;
    pose.cant = shape.plan.cant(s);
    pose.curvature = shape.plan.curvature(s);
    return pose;
}

std::array<Connector, 2> alignment_connectors(const AlignmentShape& shape, const scene::Transform& transform) {
    const auto start = alignment_pose(shape, transform, 0.0);
    const auto end = alignment_pose(shape, transform, shape.plan.length);
    return {Connector{start.position, wrap_angle(start.heading + std::numbers::pi), -start.grade, start.cant, -start.curvature},
            Connector{end.position, end.heading, end.grade, end.cant, end.curvature}};
}

} // namespace openrts::track
