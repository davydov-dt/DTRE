// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/alignment.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

#include <openrts/track/components.hpp>

namespace openrts::track {

namespace {

constexpr double tiny = 1e-9;
constexpr double overlap_allowed = 1e-3;

double heading_of(const glm::dvec2& d) { return std::atan2(d.x, d.y); }

} // namespace

AlignmentPlan plan_alignment(const std::span<const AlignmentPoint> points) {
    AlignmentPlan plan;
    // The points apart from the one before them.
    std::vector<std::size_t> used;
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (!used.empty() && glm::length(points[i].position - points[used.back()].position) < 1e-6) {
            plan.issues.push_back({AlignmentIssueKind::same_point, i});
            continue;
        }
        used.push_back(i);
    }
    if (used.empty()) {
        plan.issues.push_back({AlignmentIssueKind::too_few_points, 0});
        return plan;
    }
    plan.origin.position = points[used.front()].position;
    if (used.size() < 2) {
        plan.issues.push_back({AlignmentIssueKind::too_few_points, used.front()});
        return plan;
    }
    const std::size_t count = used.size();
    std::vector<double> legs(count - 1);
    for (std::size_t j = 0; j + 1 < count; ++j) legs[j] = heading_of(points[used[j + 1]].position - points[used[j]].position);
    plan.origin.heading = legs.front();

    double chainage = 0.0;
    PlanPose at = plan.origin;
    const auto add = [&](const Element& element, const double cant_start, const double cant_end, const std::size_t point) {
        if (!(element.length > tiny)) return;
        plan.elements.push_back({element, chainage, at, cant_start, cant_end, point});
        at = advance(at, element, element.length);
        chainage += element.length;
    };
    const auto straight_to = [&](const glm::dvec2& target, const std::size_t point) {
        const double run = glm::dot(target - at.position, ahead(at.heading));
        // Within the track's 1 mm a curve may start where the last ended.
        if (run < -overlap_allowed) plan.issues.push_back({AlignmentIssueKind::curves_overlap, point});
        add(Element::straight(run), 0.0, 0.0, point);
    };

    for (std::size_t j = 1; j + 1 < count; ++j) {
        const auto& p = points[used[j]];
        const double in = legs[j - 1], out = legs[j];
        const double deflection = wrap_angle(out - in);
        if (std::abs(deflection) < tiny) continue; // straight on
        if (std::abs(deflection) >= std::numbers::pi - 1e-9) plan.issues.push_back({AlignmentIssueKind::turns_back, used[j]});
        const double radius = p.radius;
        if (!(radius > 0.0) || std::abs(deflection) >= std::numbers::pi - 1e-9) {
            if (radius <= 0.0) plan.issues.push_back({AlignmentIssueKind::sharp_corner, used[j]});
            straight_to(p.position, used[j]);
            at.position = p.position;
            at.heading = out;
            continue;
        }
        double l1 = (std::max)(0.0, p.transition_in), l2 = (std::max)(0.0, p.transition_out);
        const double turn = std::abs(deflection);
        if ((l1 + l2) / (2.0 * radius) > turn) {
            // (A part of a curve that is a transition alone turns just so
            // much: a rounding's worth over is no mistake.)
            if ((l1 + l2) / (2.0 * radius) > turn + 1e-8) plan.issues.push_back({AlignmentIssueKind::transitions_too_long, used[j]});
            const double scale = turn * 2.0 * radius / (l1 + l2);
            l1 *= scale;
            l2 *= scale;
        }
        const double side = deflection > 0.0 ? 1.0 : -1.0;
        const double k = side / radius;
        const double arc = (std::max)(0.0, turn - (l1 + l2) / (2.0 * radius));
        std::vector<Element> curve;
        if (l1 > tiny) curve.push_back(Element::clothoid(l1, 0.0, k));
        if (arc * radius > tiny) curve.push_back(Element::arc(radius, side * arc));
        if (l2 > tiny) curve.push_back(Element::clothoid(l2, k, 0.0));
        // The curve's end from its start at the origin, heading in; the
        // tangent lengths from that.
        PlanPose local{{0.0, 0.0}, in};
        for (const auto& e : curve) local = advance(local, e, e.length);
        const glm::dvec2 a_in = ahead(in), a_out = ahead(out);
        const double det = a_in.x * a_out.y - a_in.y * a_out.x;
        const glm::dvec2 e = local.position;
        const double t1 = (e.x * a_out.y - e.y * a_out.x) / det;
        const glm::dvec2 ts = p.position - t1 * a_in;
        straight_to(ts, used[j]);
        at.position = ts; // the straight's end within its rounding
        at.heading = in;
        const double cant = p.cant;
        for (const auto& element : curve) {
            if (element.kind == ElementKind::arc) {
                add(element, cant, cant, used[j]);
            } else if (element.curvature_start == 0.0) {
                add(element, 0.0, cant, used[j]);
            } else {
                add(element, cant, 0.0, used[j]);
            }
        }
        at.heading = out;
    }
    straight_to(points[used.back()].position, used.back());
    plan.length = chainage;
    return plan;
}

std::size_t AlignmentPlan::element_at(const double chainage) const {
    if (elements.empty()) return 0;
    const auto it = std::upper_bound(elements.begin(), elements.end(), chainage,
                                     [](const double c, const AlignmentElement& e) { return c < e.chainage; });
    return it == elements.begin() ? 0 : static_cast<std::size_t>(it - elements.begin() - 1);
}

PlanPose AlignmentPlan::at(const double chainage) const {
    if (elements.empty()) return origin;
    const auto& e = elements[element_at(chainage)];
    return advance(e.start, e.element, std::clamp(chainage - e.chainage, 0.0, e.element.length));
}

double AlignmentPlan::curvature(const double chainage) const {
    if (elements.empty()) return 0.0;
    const auto& e = elements[element_at(chainage)];
    return e.element.curvature(chainage - e.chainage);
}

double AlignmentPlan::cant(const double chainage) const {
    if (elements.empty()) return 0.0;
    const auto& e = elements[element_at(chainage)];
    const double f = e.element.length > 0.0 ? std::clamp((chainage - e.chainage) / e.element.length, 0.0, 1.0) : 0.0;
    return e.cant_start + (e.cant_end - e.cant_start) * f;
}

PlanPose AlignmentPlan::end() const { return at(length); }

Profile::Profile(const std::span<const ProfilePoint> points) {
    for (const auto& p : points) points_.push_back({p.chainage, p.height, (std::max)(0.0, p.radius)});
    std::stable_sort(points_.begin(), points_.end(), [](const Point& a, const Point& b) { return a.chainage < b.chainage; });
    // Two points at one chainage: the first kept.
    points_.erase(std::unique(points_.begin(), points_.end(),
                              [](const Point& a, const Point& b) { return std::abs(a.chainage - b.chainage) < 1e-6; }),
                  points_.end());
    for (std::size_t i = 0; i + 1 < points_.size(); ++i)
        grades_.push_back((points_[i + 1].height - points_[i].height) / (points_[i + 1].chainage - points_[i].chainage));
}

namespace {

// The vertical curve around inner point j: its length (0: none).
double curve_length(const std::vector<double>& grades, const double radius, const double before, const double after,
                    const std::size_t j) {
    if (!(radius > 0.0)) return 0.0;
    const double length = radius * std::abs(grades[j] - grades[j - 1]);
    return (std::min)({length, 2.0 * before, 2.0 * after});
}

} // namespace

double Profile::height(const double chainage) const {
    if (points_.empty()) return 0.0;
    if (points_.size() == 1) return points_.front().height;
    for (std::size_t j = 1; j + 1 < points_.size(); ++j) {
        const auto& p = points_[j];
        const double length = curve_length(grades_, p.radius, p.chainage - points_[j - 1].chainage,
                                           points_[j + 1].chainage - p.chainage, j);
        if (length > 0.0 && std::abs(chainage - p.chainage) <= 0.5 * length) {
            const double g1 = grades_[j - 1], g2 = grades_[j];
            const double x = chainage - (p.chainage - 0.5 * length);
            return p.height - g1 * 0.5 * length + g1 * x + (g2 - g1) * x * x / (2.0 * length);
        }
    }
    std::size_t i = 0;
    while (i + 2 < points_.size() && chainage >= points_[i + 1].chainage) ++i;
    return points_[i].height + grades_[i] * (chainage - points_[i].chainage);
}

double Profile::grade(const double chainage) const {
    if (points_.size() < 2) return 0.0;
    for (std::size_t j = 1; j + 1 < points_.size(); ++j) {
        const auto& p = points_[j];
        const double length = curve_length(grades_, p.radius, p.chainage - points_[j - 1].chainage,
                                           points_[j + 1].chainage - p.chainage, j);
        if (length > 0.0 && std::abs(chainage - p.chainage) <= 0.5 * length) {
            const double x = chainage - (p.chainage - 0.5 * length);
            return grades_[j - 1] + (grades_[j] - grades_[j - 1]) * x / length;
        }
    }
    std::size_t i = 0;
    while (i + 2 < points_.size() && chainage >= points_[i + 1].chainage) ++i;
    return grades_[i];
}

} // namespace openrts::track
