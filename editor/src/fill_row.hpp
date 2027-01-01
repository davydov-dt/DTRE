// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The Fill tool's rows of objects (docs/editor.md, stage 8, "A row of
// objects"): one model repeated every `step` metres along the track (from
// a place on it to another, across the joints, through switches the
// straighter way) or along a line drawn on the ground: poles, fences,
// masts. Aside of the run by `offset` on its right, its left or both, each
// turned along the run (those on the left turned round: both sides face the
// run) or all one way. What it would place is worked out without placing
// anything (the picture's preview, MCP's); placed, the objects are plain
// objects of their tiles' scenes, all of them one step of the undo.
// No ImGui: fill_tools.cpp draws it, the tests run it.

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/track/attach.hpp>

namespace openrts::editor {

enum class RowSide : std::uint8_t { left, right, both };
enum class RowAlong : std::uint8_t { track, line };

struct RowSettings {
    std::string model; // as a scene's Model names it
    RowAlong along = RowAlong::track;
    double step = 25.0; // m between the objects
    // Metres aside: from the track's axis, from the drawn line.
    double offset_track = 3.5, offset_line = 0.0;
    RowSide side = RowSide::right; // of the way the run goes
    bool follow = true;            // turned along the run
    double turn = 0.0;             // degrees more (all of it without `follow`: 0 looks north)
    [[nodiscard]] double offset() const noexcept { return along == RowAlong::track ? offset_track : offset_line; }
};
inline constexpr double row_least_step = 0.25, row_most_step = 2000.0;
inline constexpr double row_most_offset = 200.0;
// A row has this many objects at most (a slip of the step is not a
// hundred thousand poles).
inline constexpr std::size_t row_most_objects = 5000;
// A place on the track is looked for this near a point, and the track
// followed this far each way from the row's start.
inline constexpr double row_track_reach = 30.0, row_track_run = 30000.0;

// The track from a place on it, both ways: a place every metre and at
// each path's ends, by its metres from the start (negative against the
// start's path), heading the way the metres grow.
struct TrackRun {
    struct Sample {
        glm::dvec3 position{0.0};
        double heading = 0.0;
        double s = 0.0;
        // The track's there the way the metres grow: the rise per metre,
        // the cant (mm), the curvature (1/m, to the right positive).
        double grade = 0.0, cant = 0.0, curvature = 0.0;
        // Where it is on the track; `reversed`: the metres grow against
        // its path.
        track::TrackSpot spot;
        bool reversed = false;
    };
    // A place of the run on the track.
    struct Place {
        track::TrackSpot spot;
        bool reversed = false;
    };
    std::vector<Sample> samples; // by s
    [[nodiscard]] bool empty() const noexcept { return samples.empty(); }
    [[nodiscard]] double first() const noexcept { return samples.empty() ? 0.0 : samples.front().s; }
    [[nodiscard]] double last() const noexcept { return samples.empty() ? 0.0 : samples.back().s; }
    // The place at s (between its samples; clamped to the run).
    [[nodiscard]] Sample at(double s) const;
    // Where s is on the track: on the path of the sample before it (a
    // centimetre past a path's end at a joint: its end).
    [[nodiscard]] Place place(double s) const;
    // The sample nearest a point in plan and how far it is (none: no run).
    [[nodiscard]] std::optional<std::pair<double, double>> nearest(const RoutePoint& point) const;
};
[[nodiscard]] TrackRun track_run(const scene::Scene& track_scene, const track::PieceSource& pieces, const track::TrackSpot& start,
                                 double reach = row_track_run);

// An object of a row: where it stands and the way it looks (radians: 0
// north, growing to the east, as the track's headings).
struct RowSpot {
    RoutePoint at;
    double y = 0.0;
    double yaw = 0.0;
};

struct RowPlan {
    std::vector<RowSpot> spots;
    double length = 0.0;            // of the run, m
    std::vector<glm::dvec3> line;   // the run itself, for the picture
    bool full = false;              // it stopped at row_most_objects
    std::string error;
};

// The ground's height at a route point (none: no ground).
using RowGround = std::function<std::optional<double>(const RoutePoint&)>;

// Along the track's run from `from` to `to` (its metres), each object on
// the ground under it (at the track's height where there is none).
[[nodiscard]] RowPlan row_along_track(const TrackRun& run, double from, double to, const RowSettings& settings, const RowGround& ground);
// Along a line through `points` (route metres; y: the height where there
// is no ground), its corners mitred where the row runs aside of it.
[[nodiscard]] RowPlan row_along_line(std::span<const glm::dvec3> points, const RowSettings& settings, const RowGround& ground);

// The plan's objects made (World::create_model each, a prefab's file:
// create_prefab_copy) and chosen: one step named `name`. None made: why in `error`.
std::vector<ObjectKey> place_row(World& world, const RowPlan& plan, const RowSettings& settings, const std::string& name, std::string& error);

} // namespace openrts::editor
