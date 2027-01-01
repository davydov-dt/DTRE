// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/drawing.hpp>

#include <openrts/track/ground_profile.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <utility>

namespace openrts::track {

namespace {

constexpr double min_leg = 5.0; // m: the shortest first leg off a connector
constexpr double on_line_tolerance = 0.05;  // m: a place this near a connector's line is on it
constexpr double straight_tolerance = 1e-3; // m, and
constexpr double straight_turn = 1e-4;      // rad: two connectors this near one line are joined by a straight

glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }

double plan_distance(const glm::dvec3& a, const glm::dvec3& b) { return glm::length(plan_of(a) - plan_of(b)); }

glm::dvec3 along(const glm::dvec3& from, const double heading, const double metres) {
    return {from.x + std::sin(heading) * metres, from.y, from.z + std::cos(heading) * metres};
}

// The radius each corner can have: its tangents within its legs (a leg
// shared with another corner half each).
void fit_radii(std::vector<AlignmentPoint>& points, const DrawSettings& settings) {
    const auto n = points.size();
    for (std::size_t i = 1; i + 1 < n; ++i) {
        auto& p = points[i];
        p.radius = settings.radius;
        p.transition_in = p.transition_out = settings.transition;
        const glm::dvec2 in = p.position - points[i - 1].position, out = points[i + 1].position - p.position;
        const double in_length = glm::length(in), out_length = glm::length(out);
        if (in_length < 1e-9 || out_length < 1e-9) continue;
        const double c = std::clamp(glm::dot(in, out) / (in_length * out_length), -1.0, 1.0);
        const double deflection = std::acos(c);
        if (deflection < 1e-9 || deflection > std::numbers::pi - 1e-6) continue;
        const double room = 0.98 * (std::min)(i == 1 ? in_length : in_length * 0.5, i + 2 == n ? out_length : out_length * 0.5);
        const double half_tan = std::tan(deflection * 0.5);
        double transition = settings.transition;
        double radius = (room - transition * 0.5) / half_tan;
        if (transition > 0.0 && radius < transition / (std::max)(deflection, 1e-9)) {
            // The transitions longer than the corner allows: none.
            transition = 0.0;
            radius = room / half_tan;
        }
        p.radius = std::clamp(radius, 1.0, settings.radius);
        p.transition_in = p.transition_out = transition;
    }
}

} // namespace

DrawnAlignment draw_alignment(const std::optional<Connector>& start, const std::span<const glm::dvec3> clicks, const std::optional<Connector>& end,
                              const DrawSettings& settings) {
    DrawnAlignment drawn;
    std::vector<glm::dvec3> points;
    if (start) {
        points.push_back(start->position);
        if (!clicks.empty()) {
            // The first leg along the connector's heading: the first point
            // on that line.
            const auto& q = clicks.front();
            const double d = (q.x - start->position.x) * std::sin(start->heading) + (q.z - start->position.z) * std::cos(start->heading);
            auto first = along(start->position, start->heading, (std::max)(d, min_leg));
            first.y = q.y;
            points.push_back(first);
            points.insert(points.end(), clicks.begin() + 1, clicks.end());
        }
    } else {
        points.assign(clicks.begin(), clicks.end());
    }
    if (end) {
        // A place's distance along the end connector's line (out of its
        // track) and off it.
        const auto on_end_line = [&](const glm::dvec3& q) {
            const double dx = q.x - end->position.x, dz = q.z - end->position.z;
            return std::pair{dx * std::sin(end->heading) + dz * std::cos(end->heading),
                             std::abs(dx * std::cos(end->heading) - dz * std::sin(end->heading))};
        };
        if (start && clicks.empty()) {
            // Two connectors facing each other on one line (two pieces of a
            // straight track): a straight, with no corners. The corners
            // below would make two curves a fraction of a millimetre long
            // of the least difference between the lines, each a warning in
            // the Problems list.
            const auto [ahead, off] = on_end_line(start->position);
            const double turn = std::remainder(start->heading - end->heading - std::numbers::pi, 2.0 * std::numbers::pi);
            if (ahead < min_leg || off > straight_tolerance || std::abs(turn) > straight_turn) {
                // Connector to connector: a corner on each one's line.
                const double a = (std::max)(plan_distance(start->position, end->position) / 3.0, min_leg);
                points.push_back(along(start->position, start->heading, a));
                points.push_back(along(end->position, end->heading, a));
            }
        } else if (!points.empty()) {
            // The last place on the end connector's line already (as the
            // first is put on the start's): it is the corner there. Else a
            // corner of its own on that line, halfway.
            const auto [ahead, off] = on_end_line(points.back());
            if (points.size() > 1 && ahead >= min_leg && off <= on_line_tolerance) {
                const double y = points.back().y;
                points.back() = along(end->position, end->heading, ahead);
                points.back().y = y;
            } else {
                const double t = (std::max)(plan_distance(points.back(), end->position) * 0.5, min_leg);
                points.push_back(along(end->position, end->heading, t));
            }
        }
        points.push_back(end->position);
    }
    if (points.size() < 2) {
        drawn.issues.push_back({AlignmentIssueKind::too_few_points, 0});
        return drawn;
    }
    drawn.origin = points.front();
    for (const auto& p : points) drawn.points.push_back({.position = plan_of(p) - plan_of(drawn.origin)});
    fit_radii(drawn.points, settings);
    const auto plan = plan_alignment(drawn.points);
    drawn.issues = plan.issues;
    const double length = plan.length;

    // The profile: the ends' heights, their grades kept near them.
    const double end_height = (end ? end->position.y : points.back().y) - drawn.origin.y;
    if (settings.ground && length > 1.0) {
        const auto along = ground_profile(
            length,
            [&](const double s) {
                const auto p = plan.at(s).position;
                const auto height = settings.ground(drawn.origin.x + p.x, drawn.origin.z + p.y);
                return height ? std::optional(*height - drawn.origin.y) : std::nullopt;
            },
            {.height = 0.0, .grade = start ? std::optional(start->grade) : std::nullopt},
            {.height = end_height, .grade = end ? std::optional(-end->grade) : std::nullopt},
            {.max_grade = settings.max_grade, .vertical_radius = settings.vertical_radius});
        if (along.ok()) {
            drawn.profile = along.points;
            drawn.along_ground = {.steepest = along.steepest, .cut = along.cut, .fill = along.fill, .over_limit = along.over_limit};
            return drawn;
        }
    }
    std::vector<ProfilePoint> profile{{0.0, 0.0, 0.0}};
    if (length > 3.0) {
        const double a = (std::min)(length / 3.0, 100.0);
        if (start) profile.push_back({a, start->grade * a, 0.0});
        if (end) profile.push_back({length - a, end_height + end->grade * a, 0.0});
    }
    profile.push_back({length, end_height, 0.0});
    // Vertical curves where the grade changes, as long as the room allows.
    fit_vertical_curves(profile, settings.vertical_radius);
    drawn.profile = std::move(profile);
    return drawn;
}

formats::TrackCurve sampled_curve(const std::span<const double> at, const std::function<TrackPose(double)>& pose, const glm::dvec3& origin,
                                  const int straight_side) {
    formats::TrackCurve curve;
    constexpr double rail_centres = 1.5; // m between the rails' heads, as cant is measured
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](const void* data, const std::size_t bytes) {
        const auto* b = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < bytes; ++i) {
            hash ^= b[i];
            hash *= 1099511628211ull;
        }
    };
    curve.samples.reserve(at.size());
    for (const double s : at) {
        const auto p = pose(s);
        formats::TrackCurveSample sample;
        sample.s = static_cast<float>(s);
        const auto d = p.position - origin;
        sample.position = {static_cast<float>(d.x), static_cast<float>(d.y), static_cast<float>(d.z)};
        sample.heading = static_cast<float>(p.heading);
        sample.grade = static_cast<float>(p.grade);
        // The outer rail up: a right-hand curve's left one.
        const double roll = std::atan(std::abs(p.cant) / 1000.0 / rail_centres);
        const int side = p.curvature > 0.0 ? 1 : p.curvature < 0.0 ? -1 : straight_side;
        sample.roll = static_cast<float>(side * roll);
        mix(&sample.s, sizeof(float));
        mix(sample.position.data(), sizeof(float) * 3);
        mix(&sample.heading, sizeof(float));
        mix(&sample.grade, sizeof(float));
        mix(&sample.roll, sizeof(float));
        curve.samples.push_back(sample);
    }
    curve.hash = hash;
    return curve;
}

formats::TrackCurve alignment_curve(const AlignmentShape& shape, const scene::Transform& transform, const double step) {
    const double length = shape.plan.length;
    if (!(length > 0.0)) return {};
    std::vector<double> at;
    const double spacing = std::clamp(step, 0.05, 50.0);
    for (double s = 0.0; s < length; s += spacing) at.push_back(s);
    for (const auto& e : shape.plan.elements) at.push_back(e.chainage);
    at.push_back(length);
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](const double a, const double b) { return std::abs(a - b) < 1e-6; }), at.end());
    return sampled_curve(at, [&](const double s) { return alignment_pose(shape, transform, s); }, transform.position);
}

} // namespace openrts::track
