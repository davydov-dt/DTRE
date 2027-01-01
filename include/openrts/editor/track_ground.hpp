// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The ground brought to the track (docs/editor.md 3.3, "The ground to the
// track"): an embankment where the track lies over the ground, a cutting
// where it lies in it. A bed as wide as asked follows the track, its slopes
// run from its edges till they meet the ground; platforms and level
// crossings beside the track widen it and are not buried, other tracks are
// neither buried nor undercut, and where a bridge or a tunnel is wanted the
// ground is left. Only the terrain samples' new heights and the preview's
// lines are worked out here: TerrainTools::put_ground writes them.

#include <openrts/editor/terrain_edit.hpp>

#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::editor {

struct TrackGroundSettings {
    double width = 7.5;    // m: the bed across the track
    double slope = 1.5;    // m out for each metre up or down
    double below = 0.05;   // m: the bed under the track's base (the ballast lies 0.2 m over the base)
    double deepest = 12.0; // m: the ground this far under or over the track is left: a bridge's, a tunnel's
};

// A track along its base, the route's metres (x east, y up, z north).
struct TrackGroundLine {
    std::vector<glm::dvec3> points;
    bool worked = true; // false: a track beside, kept as it is
    double kept = 0.0;  // m each side of its axis kept so (0: a track's; a road's bed is wider)
};

// Something of the track's that stays as it stands (a platform, a level
// crossing): its box from above and its top.
struct TrackGroundBox {
    glm::dvec2 centre{0.0};     // x, z
    glm::dvec2 along{0.0, 1.0}; // the unit vector its length runs
    double half_length = 0.0, half_width = 0.0;
    double top = 0.0;
};
[[nodiscard]] double box_distance(const TrackGroundBox& box, const glm::dvec2& point) noexcept;

// The new ground across the track at a place, for the preview's lines: the
// bed's edge and the slope's foot each side (0 left, 1 right).
struct TrackGroundSection {
    std::uint32_t line = 0;
    glm::dvec3 axis{0.0}; // on the bed
    glm::dvec3 edge[2]{}, foot[2]{};
    double fill[2]{}; // m at the edges: the bed over the ground (less than 0: in it)
};

struct TrackGround {
    std::vector<GroundSample> samples; // whose heights change
    std::vector<TrackGroundSection> sections;
    double fill = 0.0, cut = 0.0;            // m3
    double highest = 0.0, deepest = 0.0;     // m at the track: the highest embankment, the deepest cutting
    double length = 0.0;                     // m of track the ground was brought to
    double left = 0.0;                       // m left for a bridge or a tunnel
    double no_ground = 0.0;                  // m with no ground
    [[nodiscard]] bool empty() const noexcept { return samples.empty(); }
};

// `ground`: the terrain's samples as they are.
[[nodiscard]] TrackGround ground_to_track(std::span<const TrackGroundLine> lines, std::span<const TrackGroundBox> boxes, const TrackGroundSettings& settings,
                                          const SampleReader& ground);

// The worked lines' place nearest to a point in plan: how far, and the
// track's height there (`distance` infinite past `reach`).
class TrackGroundReach {
public:
    TrackGroundReach() = default;
    TrackGroundReach(std::span<const TrackGroundLine> lines, double reach);
    struct Place {
        double distance = std::numeric_limits<double>::infinity();
        double height = 0.0;
    };
    [[nodiscard]] Place nearest(const glm::dvec2& point) const;
    struct Area {
        glm::dvec2 low{0.0}, high{0.0}; // the lines' box, `reach` round them
        bool empty = true;
    };
    [[nodiscard]] const Area& area() const noexcept { return area_; }

private:
    struct Piece {
        glm::dvec2 a{0.0}, b{0.0};
        double height_a = 0.0, height_b = 0.0;
    };
    double reach_ = 0.0;
    Area area_;
    std::vector<Piece> pieces_;
    std::vector<std::pair<std::int64_t, std::uint32_t>> cells_; // sorted: a cell of the plan, a piece near it
};

} // namespace openrts::editor
