// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track both ways from a place of it, for what the mouse places along
// it (a platform, a fence beside it): where the mouse is along it and how
// far to its side. Internal to openrts_editor.

#include <openrts/track/attach.hpp>
#include <openrts/track/geometry.hpp>
#include <openrts/track/platform_body.hpp>

#include <cmath>
#include <limits>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::editor {

struct TrackWay {
    static constexpr double step = 2.0;        // m
    static constexpr double farthest = 2000.0; // m each way from where it begins

    track::TrackSpot spot;
    bool reversed = false;
    bool back = true; // it may go the other way too
    std::vector<glm::dvec3> onward, behind;
    std::vector<double> headings_onward, headings_behind;

    TrackWay() = default;
    TrackWay(const scene::Scene& scene, const track::PieceSource& pieces, const track::TrackSpot& from, const bool against, const bool both)
        : spot(from), reversed(against), back(both) {
        const auto put = [&](const bool other, std::vector<glm::dvec3>& points, std::vector<double>& headings) {
            for (const auto& pose : track::track_poses(scene, pieces, from, other, static_cast<std::size_t>(farthest / step), step)) {
                points.push_back(pose.position);
                headings.push_back(pose.heading);
            }
        };
        put(against, onward, headings_onward);
        if (both) put(!against, behind, headings_behind);
    }

    struct Place {
        double along = 0.0; // m from its place, less than 0 behind it
        double aside = 0.0; // m to the right of the way onward
    };
    [[nodiscard]] Place nearest(const glm::dvec2& place) const {
        Place out;
        double best = std::numeric_limits<double>::infinity();
        const auto look = [&](const std::vector<glm::dvec3>& points, const std::vector<double>& headings, const double sign) {
            for (std::size_t i = 0; i + 1 < points.size(); ++i) {
                const glm::dvec2 a{points[i].x, points[i].z}, d = glm::dvec2{points[i + 1].x, points[i + 1].z} - a;
                const double long_ = glm::dot(d, d);
                const double t = long_ > 0.0 ? glm::clamp(glm::dot(place - a, d) / long_, 0.0, 1.0) : 0.0;
                const double away = glm::length(place - (a + d * t));
                if (away >= best) continue;
                best = away;
                out.along = sign * (static_cast<double>(i) + t) * step;
                out.aside = glm::dot(place - (a + d * t), track::right(headings[i])) * sign;
            }
        };
        look(onward, headings_onward, 1.0);
        if (back) look(behind, headings_behind, -1.0);
        return out;
    }
};

} // namespace openrts::editor
