// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/magnet.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace openrts::track {

namespace {

constexpr double degrees = std::numbers::pi / 180.0;

double plan_distance(const glm::dvec3& a, const glm::dvec3& b) {
    const double dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

double reach_of(const MagnetSettings& settings, const double metres_per_pixel) {
    return (std::max)(settings.radius, settings.radius_pixels * (std::max)(metres_per_pixel, 0.0));
}

} // namespace

std::vector<MagnetTarget> free_targets(const std::span<const NetworkConnector> connectors, const scene::ObjectId except) {
    std::vector<MagnetTarget> out;
    for (const auto& c : connectors)
        if (!c.joint.joined() && c.object != except) out.push_back({c.connector, c.object, c.index});
    return out;
}

PiecePlacement piece_at(const glm::dvec3& position, const double heading) {
    return {position, glm::angleAxis(heading, glm::dvec3(0.0, 1.0, 0.0))};
}

double placement_heading(const glm::dquat& rotation) {
    const auto ahead = rotation * glm::dvec3(0.0, 0.0, 1.0);
    return std::atan2(ahead.x, ahead.z);
}

PiecePlacement piece_on_connector(const TrackPieceDefinition& piece, const std::uint32_t own, const Connector& target) {
    if (own >= piece.connectors.size()) return {};
    const auto& c = piece.connectors[own];
    const double out_heading = target.heading + std::numbers::pi;
    const double out_grade = -target.grade;
    // Its connector's heading turned onto +z, tilted to the grade, turned
    // to the heading out.
    const glm::dvec3 up(0.0, 1.0, 0.0), right(1.0, 0.0, 0.0);
    const glm::dquat rotation = glm::angleAxis(out_heading, up) * glm::angleAxis(-std::atan(out_grade), right)
                                * glm::angleAxis(-static_cast<double>(c.heading) * degrees, up);
    return {target.position - rotation * glm::dvec3(c.position), glm::normalize(rotation)};
}

std::optional<PieceSnap> snap_piece(const TrackPieceDefinition& piece, const PiecePlacement& at, const std::span<const MagnetTarget> targets,
                                    const MagnetSettings& settings, const double metres_per_pixel) {
    if (!settings.on || targets.empty()) return std::nullopt;
    const double reach = reach_of(settings, metres_per_pixel);
    const double tolerance = (std::max)(settings.angle, 0.0) * degrees;
    const double heading = placement_heading(at.rotation);
    const auto connectors = piece_connectors(piece, at.position, at.rotation);
    std::optional<PieceSnap> best;
    double best_score = std::numeric_limits<double>::infinity();
    for (std::uint32_t own = 0; own < connectors.size(); ++own) {
        for (std::size_t t = 0; t < targets.size(); ++t) {
            const double distance = plan_distance(connectors[own].position, targets[t].connector.position);
            if (distance > reach) continue;
            const auto placed = piece_on_connector(piece, own, targets[t].connector);
            const double turn = std::abs(wrap_angle(placement_heading(placed.rotation) - heading));
            bool round = false;
            double moved = turn;
            if (turn > tolerance) {
                if (std::numbers::pi - turn > tolerance) continue;
                round = true;
                moved = std::numbers::pi - turn;
            }
            const double score = distance / reach + (tolerance > 0.0 ? moved / tolerance : 0.0);
            if (score < best_score) {
                best_score = score;
                best = PieceSnap{.placement = placed, .own = own, .target = t, .distance = distance, .turn = moved, .turned_round = round};
            }
        }
    }
    return best;
}

std::optional<std::size_t> snap_point(const glm::dvec3& point, const std::span<const MagnetTarget> targets, const MagnetSettings& settings,
                                      const double metres_per_pixel) {
    if (!settings.on) return std::nullopt;
    const double reach = reach_of(settings, metres_per_pixel);
    std::optional<std::size_t> best;
    double nearest = reach;
    for (std::size_t t = 0; t < targets.size(); ++t) {
        const double d = plan_distance(point, targets[t].connector.position);
        if (d <= nearest) {
            nearest = d;
            best = t;
        }
    }
    return best;
}

} // namespace openrts::track
