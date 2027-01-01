// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// MSTS sections in the route (docs/editor.md, stage 4, "Building"): the
// straights and arcs the TDB holds, where each starts and how its height
// runs, the biarcs that fit a curve with them, the route's own section
// numbers and the place of a point in a tile. Moved here from the ZDS
// converter (tools/zds-convert), which uses them as before; the track
// scene's building (build.hpp) lays its curves with them.
//
// The plan is MSTS's (x east, z north): a heading h runs along
// (sin h, cos h) in (x, z), positive turns to the right.

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::track {

inline constexpr double msts_tile_size = 2048.0;

// One section of a fitted line, its start in the route (MSTS axes, metres
// from the origin tile's centre).
struct FittedSection {
    bool curved = false;
    double length{}; // m, in plan
    double radius{}; // m, curves
    double angle{};  // radians, + to the right (as MSTS's tsection)
    glm::dvec3 start{};
    double heading{}; // radians, forward (sin, 0, cos)
    double pitch{};   // radians, + downhill
    // The forward run of the section along its start heading (its length
    // for a straight, R sin|angle| for an arc): openRTS's and RTS's height
    // goes down by sin(pitch) times it.
    [[nodiscard]] double forward() const;
};

// A point of a section and the heading there.
struct LinePoint {
    glm::dvec3 at{};
    double heading{};
};
// The position `s` metres into a section, as openRTS's evaluate_section
// (simulation/track_geometry.cpp) and RTS take it.
[[nodiscard]] LinePoint section_point(const FittedSection& section, double s);

// The plan heading of a direction (x, z): clockwise from +z.
[[nodiscard]] double plan_heading(glm::dvec2 direction);

// An arc (or a straight) from `from` along `tangent` to `to`.
struct PlanPiece {
    bool curved = false;
    double length{}, radius{}, angle{}; // angle + to the right (MSTS)
    glm::dvec2 from{}, tangent{};
};
// The arc leaving `from` along `tangent` that reaches `to` (a straight
// when it would stand off the chord by under a millimetre).
[[nodiscard]] PlanPiece arc_to(glm::dvec2 from, glm::dvec2 tangent, glm::dvec2 to);
// The tangent at `b` of the circle through a, b, c.
[[nodiscard]] glm::dvec2 circle_tangent(glm::dvec2 a, glm::dvec2 b, glm::dvec2 c);
// The biarc from (p0, t0) to (p1, t1): one piece when one arc (or a
// straight) does it, else two meeting halfway with equal tangent lengths.
[[nodiscard]] std::vector<PlanPiece> biarc(glm::dvec2 p0, glm::dvec2 t0, glm::dvec2 p1, glm::dvec2 t1);
// How far a point is from a piece (its arc or straight, ends included).
[[nodiscard]] double piece_distance(const PlanPiece& piece, glm::dvec2 point);

// The route's own sections (its tsection.dat), one number for each
// distinct one from `next` on: straights by length (0.1 mm), arcs by
// angle (1e-9 rad) and radius (0.1 mm). `text` the TrackSection lines.
struct SectionTable {
    std::uint32_t next{};
    std::map<std::tuple<bool, std::int64_t, std::int64_t>, std::uint32_t> numbers;
    std::string text;
    std::size_t count{};

    std::uint32_t number(const FittedSection& s);
};

// A position in MSTS axes (from the origin tile's centre, `origin_x`,
// `origin_z` that tile) as a tile and the place in it.
struct TilePlace {
    std::int32_t tile_x{}, tile_z{};
    double x{}, y{}, z{};
};
[[nodiscard]] TilePlace tile_place(glm::dvec3 position, std::int32_t origin_x = 0, std::int32_t origin_z = 0);

// MSTS's QDirection of an object heading `h` and pitched down `p` (the
// conjugate openRTS applies, route_space.cpp, turns +z to
// (cos p sin h, -sin p, cos p cos h)).
[[nodiscard]] std::array<double, 4> qdirection(double h, double p);

} // namespace openrts::track
