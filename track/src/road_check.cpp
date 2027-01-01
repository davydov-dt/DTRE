// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The roads' part of the "Issues" list (check.hpp).

#include <openrts/track/check.hpp>

#include <openrts/scene/components.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/road.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

constexpr double degree = std::numbers::pi / 180.0;
constexpr double step = 4.0;           // m along a road looked at
constexpr double beside = 2.45;        // m from a track's axis no road lies nearer: the structure clearance's half width
constexpr double told_along = 12.0;    // m of a road on a track before it is told
constexpr double one_crossing = 12.0;  // m along the road: tracks this near are one level crossing

std::string number(const double value, const int decimals) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return buffer;
}

glm::dvec2 plan_of(const glm::dvec3& p) noexcept { return {p.x, p.z}; }

// How near a line's way is to a track's: 0 along it, 90 across, degrees.
double angle_between(const double a, const double b) {
    return std::asin((std::min)(1.0, std::abs(std::sin(a - b)))) / degree;
}

} // namespace

std::vector<TrackIssue> check_roads(const scene::Scene& scene, const PieceSource& pieces) {
    std::vector<TrackIssue> out;
    std::vector<const scene::Object*> roads, level_crossings;
    for (const auto* object : scene.ordered()) {
        if (!object->active_in_hierarchy()) continue;
        if (object->get<TrackRoad>()) roads.push_back(object);
        if (object->get<TrackLevelCrossing>()) level_crossings.push_back(object);
    }
    if (roads.empty()) return out;
    const auto tracks = index_track_paths(scene, pieces);
    const auto add = [&](std::string message, std::vector<std::string> arguments, const glm::dvec3& at, const scene::ObjectId road) {
        out.push_back({TrackIssueKind::road, std::move(message), std::move(arguments), {}, {}, at, {road}});
    };
    for (const auto* object : roads) {
        const auto& road = *object->get<TrackRoad>();
        const auto id = object->id();
        const auto& origin = object->transform().position;
        const auto line = RoadLine(road).moved(object->transform(), scene::Transform{});
        if (!line.ok()) {
            add("a road of fewer than two points", {}, origin, id);
            continue;
        }
        // Its crossings: the angle, the level crossing's object (one for
        // tracks side by side).
        double told_to = -1e9;
        for (const auto& c : road.crossings) {
            const auto place = line.at(c.at).position;
            if (!scene.find(c.track.id)) {
                add("the track the road crossed is gone: lay the road again", {}, place, id);
                continue;
            }
            const double angle = angle_between(line.plan(c.at).heading, c.heading * degree);
            if (angle < road_crossing_angle)
                add("the road crosses the track at %s degrees: no deck under %s", {number(angle, 0), number(road_crossing_angle, 0)}, place, id);
            const double reach = (std::max)(road.width, 10.0);
            const bool has = std::any_of(level_crossings.begin(), level_crossings.end(), [&](const scene::Object* one) {
                if (glm::length(plan_of(one->transform().position) - plan_of(place)) < reach) return true;
                const auto& items = one->get<TrackLevelCrossing>()->items;
                return std::any_of(items.begin(), items.end(), [&](const LevelCrossingItem& item) {
                    return item.track.id == c.track.id && item.path == c.path && std::abs(item.distance - c.distance) < reach;
                });
            });
            if (!has && c.at - told_to > one_crossing) {
                add("the road crosses the track with no level crossing's object", {}, place, id);
                told_to = c.at;
            }
        }
        // Along a track, where its cars go.
        double along = 0.0, begun = 0.0;
        const int parts = (std::max)(1, static_cast<int>(std::ceil(line.length() / step)));
        for (int i = 0; i <= parts; ++i) {
            const double s = line.length() * i / parts;
            const auto pose = line.at(s);
            const auto near = track_places_within(tracks, pose.position, road.width * 0.5 + beside);
            const bool on = std::any_of(near.begin(), near.end(), [&](const TrackPlaceFound& t) {
                const double over = pose.position.y - t.pose.position.y;
                return over > -1.5 && over < 5.5 && angle_between(pose.heading, t.pose.heading) < road_crossing_angle;
            });
            if (on) {
                if (along == 0.0) begun = s;
                along += line.length() / parts;
            }
            if ((!on || i == parts) && along > 0.0) {
                if (along >= told_along) add("the road is in the way of the trains for %s m", {number(along, 0)}, line.at(begun + along * 0.5).position, id);
                along = 0.0;
            }
        }
        // Steeper than asked: held by its crossings and its ends.
        if (road.levels.size() > 1) {
            const double between = line.length() / static_cast<double>(road.levels.size() - 1);
            double steepest = 0.0;
            std::size_t at = 0;
            for (std::size_t i = 1; i < road.levels.size(); ++i)
                if (const double rise = std::abs(road.levels[i] - road.levels[i - 1]) / between * 1000.0; rise > steepest) steepest = rise, at = i;
            if (steepest > road.steepest + 1.0)
                add("the road climbs at %s per mille, over %s", {number(steepest, 0), number(road.steepest, 0)}, line.at((static_cast<double>(at) - 0.5) * between).position, id);
        }
    }
    return out;
}

} // namespace openrts::track
