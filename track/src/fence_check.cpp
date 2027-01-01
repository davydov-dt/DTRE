// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// "Problems" of the fences (check.hpp, fence.hpp): one in the trains' way,
// across a track or a road with no gate there, on no track.

#include <openrts/track/check.hpp>
#include <openrts/track/fence.hpp>
#include <openrts/track/platform_body.hpp>
#include <openrts/track/road.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

constexpr double tall = 1.15;       // m: higher than this it stands as a building
constexpr double tall_clear = 2.45; // m from a track's axis (GOST 9238's 2450 mm, between a station's tracks)
constexpr double let_by = 0.05;
constexpr double over_most = 5.0;   // m between the ground there and a track that passes over or under it

std::string number(const double value, const int decimals) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return buffer;
}
glm::dvec2 plan_of(const glm::dvec3& p) noexcept { return {p.x, p.z}; }

struct Leg {
    glm::dvec2 a{0.0}, b{0.0};
    double ground = 0.0, along = 0.0;
};
[[nodiscard]] double distance_to(const Leg& leg, const glm::dvec2& p) {
    const auto d = leg.b - leg.a;
    const double t = std::clamp(glm::dot(p - leg.a, d) / glm::dot(d, d), 0.0, 1.0);
    return glm::length(p - (leg.a + d * t));
}
// (A place of the way on the very line, or a post on the very axis, is across too.)
[[nodiscard]] bool across(const Leg& leg, const glm::dvec2& p, const glm::dvec2& q) {
    const auto side = [](const glm::dvec2& a, const glm::dvec2& b, const glm::dvec2& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); };
    const double from = side(leg.a, leg.b, p), to = side(leg.a, leg.b, q);
    return from != to && from * to <= 0.0 && side(p, q, leg.a) * side(p, q, leg.b) <= 0.0;
}

} // namespace

std::vector<TrackIssue> check_fences(const scene::Scene& scene, const PieceSource& pieces) {
    std::vector<TrackIssue> out;
    std::optional<TrackPathIndex> tracks;
    std::vector<std::pair<scene::ObjectId, RoadLine>> roads;
    bool roads_made = false;
    for (const auto* object : scene.ordered()) {
        const auto* fence = object->get<TrackFence>();
        if (!fence || object->parent() || !object->active_in_hierarchy()) continue;
        const auto id = object->id();
        const auto add = [&](std::string message, std::vector<std::string> arguments, const glm::dvec3& at, const std::vector<scene::ObjectId>& with = {}) {
            std::vector<scene::ObjectId> objects{id};
            objects.insert(objects.end(), with.begin(), with.end());
            out.push_back({TrackIssueKind::fence, std::move(message), std::move(arguments), {}, {}, at, std::move(objects)});
        };
        const FenceLine line(*object, scene, pieces);
        if (!line.ok()) {
            if (fence->points.empty() && object->get<TrackAttachment>()) add("the fence is on no track", {}, object->transform().position);
            else add("a fence shorter than half a metre", {}, object->transform().position);
            continue;
        }
        if (!tracks) tracks = index_track_paths(scene, pieces);
        if (!roads_made) {
            roads_made = true;
            const scene::Transform route;
            for (const auto* other : scene.ordered())
                if (const auto* road = other->get<TrackRoad>(); road && !other->parent() && other->active_in_hierarchy())
                    if (auto moved = RoadLine(*road).moved(other->transform(), route); moved.ok()) roads.emplace_back(other->id(), std::move(moved));
        }
        // Its panels in short legs, the gates left out.
        std::vector<Leg> legs;
        glm::dvec2 low{1e18}, high{-1e18};
        for (const auto& span : fence_spans(*fence, line)) {
            if (span.gate) continue;
            const auto a = line.at(span.from), b = line.at(span.to);
            if (glm::length(b.plan - a.plan) < 1e-6) continue;
            legs.push_back({a.plan, b.plan, (a.ground + b.ground) * 0.5, span.from});
            low = glm::min(low, glm::min(a.plan, b.plan)), high = glm::max(high, glm::max(a.plan, b.plan));
        }
        const auto near = [&](const glm::dvec2& p, const double by) { return p.x > low.x - by && p.x < high.x + by && p.y > low.y - by && p.y < high.y + by; };
        const double needed = fence->height > tall ? tall_clear : platform_clearance(fence->height);

        struct Worst {
            double distance = 1e9, needed = 0.0;
            bool across = false;
            glm::dvec3 at{0.0};
        };
        std::map<scene::ObjectId, Worst> in_the_way;
        for (const auto& entry : tracks->entries) {
            if (!entry.line.pose || !near(plan_of(entry.start), entry.line.length + 10.0)) continue;
            std::optional<TrackPose> before;
            const int parts = (std::max)(1, static_cast<int>(std::ceil(entry.line.length / 2.0)));
            for (int i = 0; i <= parts; ++i) {
                const auto pose = entry.line.pose(entry.line.length * i / parts);
                const auto p = plan_of(pose.position);
                if (near(p, 6.0))
                    for (const auto& leg : legs) {
                        if (std::abs(leg.ground - pose.position.y) > over_most) continue;
                        const double wants = needed + platform_widening(pose.curvature), distance = distance_to(leg, p);
                        const bool over = before && across(leg, plan_of(before->position), p);
                        if (!over && distance >= wants - let_by) continue;
                        auto& worst = in_the_way[entry.track];
                        if (over && !worst.across) worst = {0.0, wants, true, pose.position};
                        else if (!worst.across && distance < worst.distance) worst = {distance, wants, false, pose.position};
                    }
                before = pose;
            }
        }
        for (const auto& [track, worst] : in_the_way) {
            if (worst.across) add("the fence goes across a track", {}, worst.at, {track});
            else add("the fence stands %s m from a track's axis, %s m needed", {number(worst.distance, 2), number(worst.needed, 2)}, worst.at, {track});
        }
        for (const auto& [road, way] : roads) {
            const int parts = (std::max)(1, static_cast<int>(std::ceil(way.length() / 4.0)));
            std::optional<glm::dvec3> before;
            for (int i = 0; i <= parts; ++i) {
                const auto at = way.at(way.length() * i / parts).position;
                const bool blocked = before && (near(plan_of(at), 5.0) || near(plan_of(*before), 5.0)) && std::any_of(legs.begin(), legs.end(), [&](const Leg& leg) {
                    return std::abs(leg.ground - at.y) < over_most && across(leg, plan_of(*before), plan_of(at));
                });
                if (blocked) {
                    add("the fence goes across a road: a gate is needed there", {}, at, {road});
                    break;
                }
                before = at;
            }
        }
    }
    return out;
}

} // namespace openrts::track
