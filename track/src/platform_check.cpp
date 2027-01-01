// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The platforms' part of the "Issues" list (check.hpp).

#include <openrts/track/check.hpp>

#include <openrts/scene/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/platform_body.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

constexpr double step = 2.0;        // m along a platform looked at
constexpr double let_by = 0.03;     // m nearer than the clearance that is not told
constexpr double over_least = 0.05, over_most = 5.5; // m the top is over a track it is in the way of
constexpr double least_wide = 1.5;  // m an island is to have

std::string number(const double value, const int decimals) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return buffer;
}
glm::dvec2 plan_of(const glm::dvec3& p) noexcept { return {p.x, p.z}; }

} // namespace

std::vector<TrackIssue> check_platforms(const scene::Scene& scene, const PieceSource& pieces) {
    std::vector<TrackIssue> out;
    const PlatformScene platforms(scene, pieces);
    for (const auto* object : scene.ordered()) {
        const auto* body = object->get<TrackPlatformBody>();
        if (!body || object->parent() || !object->active_in_hierarchy()) continue;
        const auto id = object->id();
        const auto add = [&](std::string message, std::vector<std::string> arguments, const glm::dvec3& at, const std::vector<scene::ObjectId>& with = {}) {
            std::vector<scene::ObjectId> objects{id};
            objects.insert(objects.end(), with.begin(), with.end());
            out.push_back({TrackIssueKind::platform, std::move(message), std::move(arguments), {}, {}, at, std::move(objects)});
        };
        const auto& here = object->transform().position;
        const PlatformLine line(*object, platforms);
        if (!line.ok()) {
            const auto* stretch = object->get<TrackPlatform>();
            if (stretch && stretch->length < 1.0) add("a platform shorter than a metre", {}, here);
            else add("the platform is on no track", {}, here);
            continue;
        }
        const double length = line.length();
        if (const double reached = line.under().empty() ? 0.0 : line.under().back().to; reached < length - 0.5)
            add("the track ends %s m before the platform does", {number(length - reached, 0)}, line.at(reached).edge);
        const double needed = platform_clearance(body->height);
        if (body->edge > 0.0 && body->edge < needed - 0.005)
            add("the platform's edge is %s m from the track's axis, %s m needed", {number(body->edge, 3), number(needed, 3)}, line.at(length * 0.5).edge);
        if (body->island && line.alone()) add("an island platform with no track beside", {}, line.at(length * 0.5).edge);
        else if (body->island && line.narrowest() < least_wide)
            add("the platform is %s m wide where it is narrowest", {number(line.narrowest(), 1)}, line.at(length * 0.5).edge);

        // The tracks there that it does not go along.
        const auto own = [&](const TrackPathIndex::Entry& e) {
            return std::any_of(line.under().begin(), line.under().end(), [&](const PlatformLine::Under& u) { return u.track == e.track && u.path == e.path; });
        };
        const auto middle = plan_of(line.at(length * 0.5).edge);
        TrackPathIndex near;
        for (const auto& entry : platforms.tracks().entries)
            if (!own(entry) && glm::length(plan_of(entry.start) - middle) < length * 0.5 + platform_width_most + 10.0 + entry.line.length) near.entries.push_back(entry);
        struct Worst {
            double distance = 0.0, needed = 0.0;
            glm::dvec3 at{0.0};
        };
        std::map<scene::ObjectId, Worst> in_the_way;
        const int parts = (std::max)(1, static_cast<int>(std::ceil(length / step)));
        for (int i = 0; i <= parts && !near.entries.empty(); ++i) {
            const auto place = line.at(length * i / parts);
            const auto centre = plan_of(place.edge) + place.back * (place.width * 0.5);
            for (const auto& found : track_places_within(near, {centre.x, place.edge.y, centre.y}, place.width * 0.5 + 4.0)) {
                const auto off = plan_of(found.pose.position) - plan_of(place.edge);
                if (std::abs(glm::dot(off, ahead(place.heading))) > 2.0) continue; // its end, not abreast
                const double over = place.edge.y - found.pose.position.y;
                if (over < over_least || over > over_most) continue;
                // A switch's other way, not apart from ours yet.
                const auto ours = line.track(length * i / parts);
                if (std::abs(glm::dot(plan_of(found.pose.position) - plan_of(ours.position), right(ours.heading))) < 0.5) continue;
                const double back = glm::dot(off, place.back);
                const double distance = back < 0.0 ? -back : back > place.width ? back - place.width : 0.0;
                const double wants = needed + platform_widening(found.pose.curvature);
                if (distance >= wants - let_by) continue;
                const auto it = in_the_way.find(found.track);
                if (it == in_the_way.end() || distance < it->second.distance) in_the_way[found.track] = {distance, wants, found.pose.position};
            }
        }
        for (const auto& [track, worst] : in_the_way) {
            if (worst.distance <= 0.0) add("the platform stands on a track", {}, worst.at, {track});
            else add("a track runs %s m from the platform, %s m needed", {number(worst.distance, 2), number(worst.needed, 2)}, worst.at, {track});
        }

        // A switch: another path begins or ends where it goes along.
        std::vector<double> told;
        for (const auto& entry : near.entries)
            for (const bool last : {false, true}) {
                const auto end = entry.line.pose(last ? entry.line.length : 0.0);
                if (glm::length(plan_of(end.position) - middle) > length * 0.5 + 5.0) continue;
                for (int i = 0; i <= parts; ++i) {
                    const double s = length * i / parts;
                    const auto pose = line.track(s);
                    const auto off = plan_of(end.position) - plan_of(pose.position);
                    const double along = glm::dot(off, ahead(pose.heading));
                    if (std::abs(along) > step * 0.5 + 0.01 || std::abs(glm::dot(off, right(pose.heading))) > 0.3) continue;
                    if (std::abs(std::sin(end.heading - pose.heading)) > 0.1 || std::abs(end.position.y - pose.position.y) > 0.5) continue;
                    const double at = s + along;
                    if (at < 0.5 || at > length - 0.5) continue;
                    if (std::any_of(told.begin(), told.end(), [&](const double t) { return std::abs(t - at) < 5.0; })) continue;
                    told.push_back(at);
                    add("the platform stands at a switch", {}, end.position, {entry.track});
                    break;
                }
            }
    }
    return out;
}

} // namespace openrts::track
