// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/road.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <openrts/track/catenary.hpp>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
constexpr double degree = pi / 180.0;
constexpr double infinity = std::numeric_limits<double>::infinity();

// A corner by itself: the arc passes its point no farther than this, and is
// no gentler than this radius.
constexpr double corner_farthest = 10.0; // m
constexpr double corner_radius_most = 500.0;

double rounded(const double value, const double step) { return std::round(value / step) * step; }
glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }

// A place put from one Transform's space into another's.
struct Mover {
    glm::dmat3 turn{1.0}; // with the scales
    glm::dvec3 shift{0.0};
    Mover(const scene::Transform& from, const scene::Transform& to) {
        const auto basis = [](const scene::Transform& t) {
            auto m = glm::mat3_cast(glm::normalize(glm::dquat(t.rotation)));
            m[0] *= static_cast<double>(t.scale.x);
            m[1] *= static_cast<double>(t.scale.y);
            m[2] *= static_cast<double>(t.scale.z);
            return m;
        };
        const auto back = glm::inverse(basis(to));
        turn = back * basis(from);
        shift = back * (from.position - to.position);
    }
    [[nodiscard]] glm::dvec3 operator()(const glm::dvec3& p) const { return turn * p + shift; }
    [[nodiscard]] glm::dvec3 way(const glm::dvec3& d) const { return turn * d; }
};

} // namespace

// ---- Descriptions ----------------------------------------------------------

void describe(reflect::Type<RoadPoint>& type) {
    type.name("RoadPoint");
    type.field("place", &RoadPoint::place, {.label = "Place", .unit = "m"});
    type.field("radius", &RoadPoint::radius, {.label = "Radius (0: by itself)", .unit = "m", .min = 0.0});
}

void describe(reflect::Type<RoadCrossing>& type) {
    type.name("RoadCrossing");
    type.field("track", &RoadCrossing::track, {.label = "On the track object"});
    type.field("path", &RoadCrossing::path, {.label = "Its path (a line's track from the left)"});
    type.field("distance", &RoadCrossing::distance, {.label = "Distance along the path", .unit = "m", .min = 0.0});
    type.field("at", &RoadCrossing::at, {.label = "Along the road", .unit = "m"});
    type.field("place", &RoadCrossing::place, {.label = "The rail heads' middle", .unit = "m"});
    type.field("heading", &RoadCrossing::heading, {.label = "The track's way", .unit = "deg"});
    type.field("grade", &RoadCrossing::grade, {.label = "Its grade (rise per metre)"});
    type.field("tilt", &RoadCrossing::tilt, {.label = "Its tilt (rise per metre to the right)"});
    type.field("curvature", &RoadCrossing::curvature, {.label = "Its curvature", .unit = "1/m"});
}

void describe(reflect::Type<RoadJoin>& type) {
    type.name("RoadJoin");
    type.field("road", &RoadJoin::road, {.label = "The other road"});
    type.choice("kind", &RoadJoin::kind, {{RoadJoinKind::start, "start"}, {RoadJoinKind::end, "end"}, {RoadJoinKind::across, "across"}},
                {.label = "This road's start, its end, or across"});
    type.field("at", &RoadJoin::at, {.label = "Along this road", .unit = "m"});
    type.field("road_at", &RoadJoin::road_at, {.label = "Along the other", .unit = "m"});
}

void describe(reflect::Type<TrackRoad>& type) {
    // (Its fields are its base's.)
    const auto of = []<typename M>(M RoadFields::*field) { return static_cast<M TrackRoad::*>(field); };
    type.name("TrackRoad");
    type.choice("surface", of(&TrackRoad::surface),
                {{RoadSurface::asphalt, "asphalt"}, {RoadSurface::slabs, "slabs"}, {RoadSurface::gravel, "gravel"}, {RoadSurface::dirt, "dirt"}},
                {.label = "Surface"});
    type.field("width", of(&TrackRoad::width), {.label = "Width", .unit = "m", .min = road_width_least, .max = road_width_most});
    type.choice("marking", of(&TrackRoad::marking), {{RoadMarking::none, "none"}, {RoadMarking::centre, "centre"}, {RoadMarking::full, "full"}},
                {.label = "Marking"});
    type.field("shoulder", of(&TrackRoad::shoulder), {.label = "Shoulder", .unit = "m", .min = 0.0, .max = road_shoulder_most});
    type.field("material", of(&TrackRoad::material), {.label = "Its own material", .asset = "material"});
    type.field("material_size", of(&TrackRoad::material_size), {.label = "Its picture covers", .unit = "m", .min = 0.1, .max = 100.0});
    type.field("smooth", of(&TrackRoad::smooth), {.label = "Smooths out hills shorter than", .unit = "m", .min = 0.0, .max = 500.0});
    type.field("steepest", of(&TrackRoad::steepest), {.label = "Steepest climb", .unit = "per mille", .min = 5.0, .max = 250.0});
    type.field("join_radius", of(&TrackRoad::join_radius), {.label = "Rounding at a junction", .unit = "m", .min = 1.0, .max = 50.0});
    type.field("points", of(&TrackRoad::points), {.label = "Points"});
    type.field("levels", of(&TrackRoad::levels), {.label = "Heights along it (laid on the ground)", .unit = "m"});
    type.field("crossings", of(&TrackRoad::crossings), {.label = "Tracks it crosses"});
    type.field("joins", of(&TrackRoad::joins), {.label = "Roads it joins"});
}

bool RoadFields::operator==(const RoadFields& o) const {
    return surface == o.surface && width == o.width && marking == o.marking && shoulder == o.shoulder && material.path == o.material.path
        && material_size == o.material_size
        && smooth == o.smooth && steepest == o.steepest && join_radius == o.join_radius && points == o.points && levels == o.levels
        && crossings == o.crossings && joins == o.joins;
}

bool is_road_object(const scene::Object& object) noexcept { return object.get<TrackRoad>() != nullptr; }

// ---- The line ----------------------------------------------------------------

RoadLine::RoadLine(const RoadFields& road) {
    // The points that are places of their own.
    std::vector<glm::dvec2> p;
    std::vector<double> own, heights;
    std::vector<std::size_t> of(road.points.size(), 0);
    for (std::size_t i = 0; i < road.points.size(); ++i) {
        const auto at = plan_of(road.points[i].place);
        if (p.empty() || glm::length(at - p.back()) > 0.1) {
            p.push_back(at);
            own.push_back(road.points[i].radius);
            heights.push_back(road.points[i].place.y);
        }
        of[i] = p.size() - 1;
    }
    if (p.size() < 2) return;
    const std::size_t n = p.size();
    std::vector<double> way(n - 1), length(n - 1), turn(n, 0.0), tangent(n, 0.0);
    for (std::size_t i = 0; i + 1 < n; ++i) {
        const auto d = p[i + 1] - p[i];
        length[i] = glm::length(d);
        way[i] = std::atan2(d.x, d.y);
    }
    for (std::size_t i = 1; i + 1 < n; ++i) {
        turn[i] = wrap_angle(way[i] - way[i - 1]);
        const double half = std::abs(turn[i]) * 0.5;
        if (half < 1e-5) continue;
        const double bend = std::tan((std::min)(half, 1.4));
        if (own[i] > 0.0) tangent[i] = own[i] * bend;
        else tangent[i] = (std::min)({corner_radius_most * bend, corner_farthest / std::tan(half * 0.5), length[i - 1], length[i]});
    }
    // Two corners share the straight between them.
    for (int pass = 0; pass < 8; ++pass) {
        bool changed = false;
        for (std::size_t i = 0; i + 1 < n; ++i) {
            const double sum = tangent[i] + tangent[i + 1];
            if (sum <= length[i] * (1.0 + 1e-9)) continue;
            // One that takes less than its half keeps it.
            const double half = length[i] * 0.5;
            if (tangent[i] <= half) tangent[i + 1] = length[i] - tangent[i];
            else if (tangent[i + 1] <= half) tangent[i] = length[i] - tangent[i + 1];
            else tangent[i] = tangent[i + 1] = half;
            changed = true;
        }
        if (!changed) break;
    }
    std::vector<Corner> at(n);
    double along = 0.0;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        const double straight = length[i] - tangent[i] - tangent[i + 1];
        const auto d = ahead(way[i]);
        if (straight > 1e-6) {
            parts_.push_back({{p[i] + d * tangent[i], way[i]}, Element::straight(straight), along});
            along += straight;
        }
        if (i + 2 >= n) break;
        const double half = std::abs(turn[i + 1]) * 0.5;
        if (tangent[i + 1] > 1e-6 && half > 1e-5) {
            const double radius = tangent[i + 1] / std::tan((std::min)(half, 1.4));
            const auto arc = Element::arc(radius, turn[i + 1]);
            parts_.push_back({{p[i + 1] - d * tangent[i + 1], way[i]}, arc, along});
            at[i + 1] = {along + arc.length * 0.5, radius};
            along += arc.length;
        } else {
            at[i + 1] = {along, 0.0};
        }
    }
    at[n - 1] = {along, 0.0};
    length_ = along;
    for (const auto i : of) corners_.push_back(at[i]);
    if (road.levels.size() >= 2) {
        levels_ = road.levels;
        return;
    }
    // Not laid yet: straight between the points' own heights.
    const auto count = road_level_count(length_);
    levels_.resize(count);
    for (std::size_t k = 0; k < count; ++k) {
        const double s = length_ * static_cast<double>(k) / static_cast<double>(count - 1);
        std::size_t i = 0;
        while (i + 2 < n && at[i + 1].at < s) ++i;
        const double span = at[i + 1].at - at[i].at;
        const double t = span > 1e-9 ? std::clamp((s - at[i].at) / span, 0.0, 1.0) : 0.0;
        levels_[k] = heights[i] + (heights[i + 1] - heights[i]) * t;
    }
}

RoadLine RoadLine::moved(const scene::Transform& from, const scene::Transform& to) const {
    const Mover move(from, to);
    RoadLine out = *this;
    const double scale = glm::length(move.way({1.0, 0.0, 0.0}));
    double along = 0.0;
    for (auto& part : out.parts_) {
        const auto way = ahead(part.start.heading);
        const auto place = move({part.start.position.x, 0.0, part.start.position.y});
        const auto d = move.way({way.x, 0.0, way.y});
        part.start.position = {place.x, place.z};
        part.start.heading = std::atan2(d.x, d.z);
        part.element.length *= scale;
        part.element.curvature_start /= scale;
        part.element.curvature_end /= scale;
        part.from = along;
        along += part.element.length;
    }
    for (auto& corner : out.corners_) corner = {corner.at * scale, corner.radius * scale};
    out.length_ = along;
    // The heights by themselves: such an object is turned about the vertical.
    const double lift = move({0.0, 0.0, 0.0}).y, up = move.way({0.0, 1.0, 0.0}).y;
    for (auto& level : out.levels_) level = level * up + lift;
    return out;
}

PlanPose RoadLine::plan(const double s) const {
    if (parts_.empty()) return {};
    const auto on = [&](const double at) {
        std::size_t low = 0, high = parts_.size();
        while (high - low > 1) {
            const auto middle = (low + high) / 2;
            (parts_[middle].from <= at ? low : high) = middle;
        }
        return advance(parts_[low].start, parts_[low].element, at - parts_[low].from);
    };
    if (s < 0.0) {
        auto pose = parts_.front().start;
        pose.position += ahead(pose.heading) * s;
        return pose;
    }
    if (s > length_) {
        auto pose = on(length_);
        pose.position += ahead(pose.heading) * (s - length_);
        return pose;
    }
    return on(s);
}

double RoadLine::height(const double s) const {
    if (levels_.size() < 2 || !(length_ > 0.0)) return levels_.empty() ? 0.0 : levels_.front();
    const auto last = levels_.size() - 1;
    const double step = length_ / static_cast<double>(last);
    if (s <= 0.0) return levels_[0] + (levels_[1] - levels_[0]) / step * s;
    if (s >= length_) return levels_[last] + (levels_[last] - levels_[last - 1]) / step * (s - length_);
    const double u = s / step;
    const auto i = (std::min)(static_cast<std::size_t>(u), last - 1);
    const double t = u - static_cast<double>(i);
    const auto slope = [&](const std::size_t k) {
        if (k == 0) return levels_[1] - levels_[0];
        if (k == last) return levels_[last] - levels_[last - 1];
        return (levels_[k + 1] - levels_[k - 1]) * 0.5;
    };
    const double a = levels_[i], b = levels_[i + 1], ma = slope(i), mb = slope(i + 1);
    const double t2 = t * t, t3 = t2 * t;
    return (2.0 * t3 - 3.0 * t2 + 1.0) * a + (t3 - 2.0 * t2 + t) * ma + (-2.0 * t3 + 3.0 * t2) * b + (t3 - t2) * mb;
}

RoadPose RoadLine::at(const double s) const {
    const auto pose = plan(s);
    RoadPose out;
    out.position = {pose.position.x, height(s), pose.position.y};
    out.heading = pose.heading;
    if (s >= 0.0 && s <= length_)
        for (const auto& part : parts_)
            if (s >= part.from && s <= part.from + part.element.length) out.curvature = part.element.curvature(s - part.from);
    out.grade = (height(s + 0.25) - height(s - 0.25)) * 2.0;
    return out;
}

RoadLine::Foot RoadLine::nearest(const glm::dvec2& point) const {
    Foot best;
    const auto look = [&](const Part& part, const double s) {
        const auto pose = advance(part.start, part.element, s);
        const auto d = point - pose.position;
        const double distance = glm::length(d);
        if (distance < best.distance) best = {part.from + s, glm::dot(d, right(pose.heading)), distance};
    };
    for (const auto& part : parts_) {
        const double length = part.element.length, k = part.element.curvature_start;
        if (std::abs(k) < 1e-9) {
            look(part, std::clamp(glm::dot(point - part.start.position, ahead(part.start.heading)), 0.0, length));
            continue;
        }
        look(part, 0.0);
        look(part, length);
        const auto centre = part.start.position + right(part.start.heading) / k;
        const auto out = (centre - point) * (k > 0.0 ? 1.0 : -1.0); // to the right of the way there
        if (glm::length(out) < 1e-6) continue;
        const double heading = std::atan2(-out.y, out.x);
        double s = wrap_angle(heading - part.start.heading) / k;
        if (s < 0.0) s += 2.0 * pi / std::abs(k);
        if (s <= length) look(part, s);
    }
    return best;
}

double RoadLine::sharpest() const noexcept {
    double radius = infinity;
    for (const auto& part : parts_)
        if (std::abs(part.element.curvature_start) > 1e-9) radius = (std::min)(radius, 1.0 / std::abs(part.element.curvature_start));
    return radius;
}

// ---- Laying it on the ground --------------------------------------------------

std::size_t road_level_count(const double length) {
    return (std::max)(std::size_t{2}, static_cast<std::size_t>(std::ceil((std::max)(length, 0.0) / road_level_step - 1e-6)) + 1);
}

std::vector<double> road_levels(const double length, const std::span<const double> ground, const std::span<const RoadHold> holds, const double smooth,
                                const double steepest) {
    const auto n = ground.size();
    std::vector<double> x(ground.begin(), ground.end());
    if (n < 2 || !(length > 0.0)) return x;
    const double step = length / static_cast<double>(n - 1);
    const double asked = (std::max)(steepest, 1e-4) * step; // a step's rise
    // No steeper: the middle of the two surfaces of that grade that hold it
    // from over and from under, between those from the holds; then each
    // place as near the ground as its neighbours let it.
    const auto gentle = [&](std::vector<double>& v, const double most) {
        std::vector<double> low(v), high(v);
        for (std::size_t i = 1; i < n; ++i) {
            low[i] = (std::min)(low[i], low[i - 1] + most);
            high[i] = (std::max)(high[i], high[i - 1] - most);
        }
        for (std::size_t i = n - 1; i-- > 0;) {
            low[i] = (std::min)(low[i], low[i + 1] + most);
            high[i] = (std::max)(high[i], high[i + 1] - most);
        }
        for (std::size_t i = 0; i < n; ++i) v[i] = (low[i] + high[i]) * 0.5;
        std::vector<double> least(n, -infinity), greatest(n, infinity);
        for (std::size_t i = 0; i < n; ++i) {
            for (const auto& hold : holds) {
                const double reach = std::abs(static_cast<double>(i) * step - hold.at) / step * most;
                least[i] = (std::max)(least[i], hold.height - reach);
                greatest[i] = (std::min)(greatest[i], hold.height + reach);
            }
            if (least[i] > greatest[i]) least[i] = greatest[i] = (least[i] + greatest[i]) * 0.5; // two holds farther apart than the grade allows
            v[i] = std::clamp(v[i], least[i], greatest[i]);
        }
        for (int pass = 0; pass < 200; ++pass) {
            double moved = 0.0;
            for (std::size_t k = 0; k < n; ++k) {
                const std::size_t i = pass % 2 ? n - 1 - k : k;
                double from = least[i], to = greatest[i];
                for (const std::size_t j : {i == 0 ? i + 1 : i - 1, i + 1 == n ? i - 1 : i + 1}) {
                    from = (std::max)(from, v[j] - most);
                    to = (std::min)(to, v[j] + most);
                }
                if (from > to) continue;
                const double now = std::clamp(ground[i], from, to);
                moved = (std::max)(moved, std::abs(now - v[i]));
                v[i] = now;
            }
            if (moved < 0.002) break;
        }
    };
    // Then smooth: the least sum of the squares of what it leaves the ground
    // by and of its bends, held at the holds. A band matrix of five.
    const double bend = std::pow((std::max)(smooth, 0.0) / (2.0 * pi * step), 4.0);
    std::vector<double> d0(n, 1.0), d1(n, 0.0), d2(n, 0.0), given(n, 0.0);
    for (std::size_t i = 1; i + 1 < n; ++i) {
        d0[i - 1] += bend, d0[i] += 4.0 * bend, d0[i + 1] += bend;
        d1[i - 1] -= 2.0 * bend, d1[i] -= 2.0 * bend;
        d2[i - 1] += bend;
    }
    const auto hold_at = [&](const double weight, const std::size_t i, const double ca, const double cb, const double value) {
        d0[i] += weight * ca * ca, d0[i + 1] += weight * cb * cb, d1[i] += weight * ca * cb;
        given[i] += weight * ca * value, given[i + 1] += weight * cb * value;
    };
    for (const auto& hold : holds) {
        const double u = std::clamp(hold.at / step, 0.0, static_cast<double>(n - 1));
        const auto i = (std::min)(static_cast<std::size_t>(u), n - 2);
        const double t = u - static_cast<double>(i);
        const double weight = 1e4 * (1.0 + bend);
        hold_at(weight, i, 1.0 - t, t, hold.height);
        hold_at(weight * 0.05, i, -1.0, 1.0, hold.grade * step);
    }
    // Cholesky, L D L^T.
    std::vector<double> l1(n, 0.0), l2(n, 0.0), d(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        d[i] = d0[i] - (i >= 1 ? l1[i - 1] * l1[i - 1] * d[i - 1] : 0.0) - (i >= 2 ? l2[i - 2] * l2[i - 2] * d[i - 2] : 0.0);
        if (i + 1 < n) l1[i] = (d1[i] - (i >= 1 ? l2[i - 1] * l1[i - 1] * d[i - 1] : 0.0)) / d[i];
        if (i + 2 < n) l2[i] = d2[i] / d[i];
    }
    // Smoothed, it may be steeper by a little than what was given to it: once
    // or twice more, from a gentler one.
    std::vector<double> b;
    double most = asked;
    for (int turn = 0; turn < 3; ++turn) {
        auto v = x;
        gentle(v, most);
        b = given;
        for (std::size_t i = 0; i < n; ++i) b[i] += v[i];
        for (std::size_t i = 0; i < n; ++i) b[i] -= (i >= 1 ? l1[i - 1] * b[i - 1] : 0.0) + (i >= 2 ? l2[i - 2] * b[i - 2] : 0.0);
        for (std::size_t i = 0; i < n; ++i) b[i] /= d[i];
        for (std::size_t i = n; i-- > 0;) b[i] -= (i + 1 < n ? l1[i] * b[i + 1] : 0.0) + (i + 2 < n ? l2[i] * b[i + 2] : 0.0);
        double over = 1.0;
        for (std::size_t i = 1; i < n; ++i) // (where the holds let it be no steeper than asked)
            if (std::abs(v[i] - v[i - 1]) <= most * 1.001) over = (std::max)(over, std::abs(b[i] - b[i - 1]) / asked);
        if (over < 1.005) break;
        most /= (std::min)(over, 1.2);
    }
    return b;
}

double road_crown(const RoadSurface surface) noexcept {
    switch (surface) {
    case RoadSurface::asphalt: return 0.02;
    case RoadSurface::slabs: return 0.015;
    case RoadSurface::gravel: return 0.03;
    case RoadSurface::dirt: return 0.02;
    }
    return 0.02;
}

namespace {

constexpr double shoulder_fall = 0.04;
double lip_of(const RoadSurface surface) { return surface == RoadSurface::asphalt || surface == RoadSurface::slabs ? 0.012 : 0.0; }

// The place where a function along a line goes from less than 0 to more (or
// the other way) between two places, by halves.
template <typename F> double halve(const F& f, double a, double b) {
    const bool rising = f(b) > 0.0;
    for (int i = 0; i < 48; ++i) {
        const double m = (a + b) * 0.5;
        ((f(m) > 0.0) == rising ? b : a) = m;
    }
    return (a + b) * 0.5;
}

} // namespace

double road_bed_depth(const RoadFields& road) noexcept {
    return road_crown(road.surface) * road.width * 0.5 + lip_of(road.surface) + shoulder_fall * road.shoulder + road_bed_margin;
}

std::vector<RoadCrossing> find_road_crossings(const RoadLine& line, const TrackPathIndex& tracks, const RoadGround& ground) {
    std::vector<RoadCrossing> out;
    if (!line.ok()) return out;
    glm::dvec2 low{infinity}, high{-infinity};
    const int samples = (std::max)(2, static_cast<int>(std::ceil(line.length() / 5.0)));
    for (int i = 0; i <= samples; ++i) {
        const auto p = line.plan(line.length() * i / samples).position;
        low = glm::min(low, p - 6.0);
        high = glm::max(high, p + 6.0);
    }
    constexpr double step = 6.0;
    for (const auto& entry : tracks.entries) {
        const double length = entry.line.length;
        if (!(length > 0.0) || !entry.line.pose) continue;
        const auto start = plan_of(entry.start);
        const auto away = glm::max(glm::max(low - start, start - high), glm::dvec2{0.0});
        if (glm::length(away) > length + 1.0) continue;
        const int parts = (std::max)(1, static_cast<int>(std::ceil(length / step)));
        // The track's place from the road: aside of it, where it is beside it
        // (not past its ends).
        const auto aside_of = [&](const double s) -> std::optional<double> {
            const auto p = plan_of(entry.line.pose(s).position);
            if (p.x < low.x || p.y < low.y || p.x > high.x || p.y > high.y) return std::nullopt;
            const auto foot = line.nearest(p);
            if (foot.distance > step * 1.5 || std::abs(std::abs(foot.aside) - foot.distance) > 1e-6 * (1.0 + foot.distance)) return std::nullopt;
            return foot.aside;
        };
        std::optional<double> before = aside_of(0.0);
        for (int i = 1; i <= parts; ++i) {
            const double from = length * (i - 1) / parts, to = length * i / parts;
            const auto now = aside_of(to);
            const auto was = std::exchange(before, now);
            if (!was || !now || (*was > 0.0) == (*now > 0.0)) continue;
            const double at = halve([&](const double s) { return line.nearest(plan_of(entry.line.pose(s).position)).aside; }, from, to);
            const auto pose = entry.line.pose(at);
            const auto foot = line.nearest(plan_of(pose.position));
            if (foot.distance > 0.05) continue;
            const double tilt = pose.curvature == 0.0 ? 0.0 : (pose.curvature > 0.0 ? -1.0 : 1.0) * std::abs(pose.cant) / 1000.0 / 1.5;
            const auto heads = over_track(pose, 0.0, 0.0);
            if (ground)
                if (const auto level = ground(plan_of(heads)); level && std::abs(heads.y - *level) > road_bridge_height) continue;
            RoadCrossing c;
            c.track.id = entry.track;
            c.path = entry.path;
            c.distance = rounded(at, 0.001);
            c.at = rounded(foot.at, 0.001);
            c.place = {rounded(heads.x, 0.001), rounded(heads.y, 0.001), rounded(heads.z, 0.001)};
            c.heading = rounded(pose.heading / degree, 1e-5);
            c.grade = rounded(pose.grade, 1e-6);
            c.tilt = rounded(tilt, 1e-6);
            c.curvature = rounded(pose.curvature, 1e-8);
            out.push_back(c);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
    // The same rails met at a joint of two track objects.
    for (std::size_t i = 1; i < out.size();) {
        if (out[i].at - out[i - 1].at < 0.5 && glm::length(out[i].place - out[i - 1].place) < 0.5) out.erase(out.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    }
    return out;
}

std::vector<RoadJoin> find_road_joins(const RoadLine& line, const double width, const std::span<const OtherRoad> others) {
    std::vector<RoadJoin> out;
    if (!line.ok()) return out;
    const double least = std::sin(road_join_angle * degree);
    for (const auto& other : others) {
        if (!other.line || !other.line->ok()) continue;
        const auto& o = *other.line;
        // An end this near the other's axis is on it: short of its edge by a
        // little, or gone past it by less than a side road is worth.
        const double reach = other.width * 0.5 + 1.5, past = other.width * 0.5 + road_join_past;
        const auto angle = [&](const double at, const double other_at) {
            return std::abs(std::sin(line.plan(at).heading - o.plan(other_at).heading));
        };
        const auto at_end = [&](const RoadLine::Foot& foot) { return foot.at < 1.0 || foot.at > o.length() - 1.0; };
        bool start = false, end = false;
        // Its ends on the other road, before its axis or a little past it.
        for (const bool last : {false, true}) {
            const double s = last ? line.length() : 0.0;
            const auto foot = o.nearest(line.plan(s).position);
            if (foot.distance > past || at_end(foot)) continue;
            const double way = last ? 1.0 : -1.0;
            // Along this road's way to the other's axis.
            const auto aside = [&](const double t) {
                const auto f = o.nearest(line.plan(s + way * t).position);
                return f.aside;
            };
            const double back = (std::min)(past / least, line.length() * 0.9);
            double at = s;
            if (foot.distance <= reach && (aside(0.0) > 0.0) != (aside(reach / least) > 0.0)) at = s + way * halve(aside, 0.0, reach / least);
            else if ((aside(0.0) > 0.0) != (aside(-back) > 0.0)) at = s + way * halve(aside, -back, 0.0);
            else if (foot.distance > reach) continue;
            const auto there = o.nearest(line.plan(at).position);
            if (angle(at, there.at) < least) continue;
            (last ? end : start) = true;
            out.push_back({.road = reflect::ObjectRef{other.id},
                           .kind = last ? RoadJoinKind::end : RoadJoinKind::start,
                           .at = rounded(at, 0.001),
                           .road_at = rounded(there.at, 0.001)});
        }
        // Where it goes over it (unless the other is the one that ends here).
        if (!other.through) continue;
        const auto ends_here = [&](const double other_at) {
            for (const double e : {0.0, o.length()})
                if (std::abs(other_at - e) < (width * 0.5 + road_join_past) / least && line.nearest(o.plan(e).position).distance <= width * 0.5 + road_join_past) return true;
            return false;
        };
        const double step = 3.0;
        const int parts = (std::max)(1, static_cast<int>(std::ceil(line.length() / step)));
        const auto foot_at = [&](const double s) { return o.nearest(line.plan(s).position); };
        auto before = foot_at(0.0);
        for (int i = 1; i <= parts; ++i) {
            const double from = line.length() * (i - 1) / parts, to = line.length() * i / parts;
            const auto now = foot_at(to);
            const auto was = std::exchange(before, now);
            if (was.distance > step * 1.5 || now.distance > step * 1.5 || (was.aside > 0.0) == (now.aside > 0.0)) continue;
            const double at = halve([&](const double s) { return foot_at(s).aside; }, from, to);
            const auto there = foot_at(at);
            if (there.distance > 0.05 || at_end(there) || ends_here(there.at)) continue;
            const double sine = angle(at, there.at);
            if (sine < least) continue;
            const double over = past / sine + 0.5 * width;
            if ((start && at < over) || (end && at > line.length() - over)) continue;
            out.push_back({.road = reflect::ObjectRef{other.id}, .kind = RoadJoinKind::across, .at = rounded(at, 0.001), .road_at = rounded(there.at, 0.001)});
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
    return out;
}

std::pair<double, double> road_extent(const RoadFields& road, const double length) noexcept {
    std::pair out{0.0, length};
    for (const auto& join : road.joins) {
        if (join.kind == RoadJoinKind::start) out.first = std::clamp(join.at, 0.0, length);
        else if (join.kind == RoadJoinKind::end) out.second = std::clamp(join.at, 0.0, length);
    }
    return out.first < out.second ? out : std::pair{0.0, length};
}

void register_road_components(scene::Registry& registry) { registry.add<TrackRoad>(); }

} // namespace openrts::track
