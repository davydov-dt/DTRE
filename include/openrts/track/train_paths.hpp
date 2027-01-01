// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A train's path in the track scene (docs/editor.md, "Train paths"): RTS's
// .pat as an object of the scene. Its points alone are kept: where it
// starts, where it ends, and those between them the way is held to. The way
// itself is found on the track as it is built (project/train_paths.hpp), so
// it follows the track's edits; the build writes it into the route as
// PATHS/<file>.pat. The object's name is the path's.
//
// - TrainPathPoint: a place on a track object's path, as a speed post's
//   item's (items.hpp). `place`, the route's metres it was at last, finds
//   the rails laid there again in its object's stead (a line split into
//   its tracks, a piece put in another's place).
// - TrackTrainPath: the first point is where the train's rear stands when
//   the path is taken in the game (as RTS puts it), the last where the path
//   ends.
//
// Raw .pat files of the project (Content/PATHS) are not objects of the
// scene: the build carries them over as they are.

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/network.hpp>

namespace openrts::track {

struct TrainPathPoint;
struct TrackTrainPath;
void describe(reflect::Type<TrainPathPoint>& type);
void describe(reflect::Type<TrackTrainPath>& type);

// What a point between the start and the end is for: the way runs through
// it, the train waits there, or it stops there and goes back.
enum class TrainPathPointKind : std::uint8_t { through, wait, back };

struct TrainPathPoint {
    reflect::ObjectRef track;
    std::uint32_t path = 0;
    double distance = 0.0;
    glm::dvec3 place{0.0};
    TrainPathPointKind kind = TrainPathPointKind::through;
    double wait = 0.0; // s
    bool operator==(const TrainPathPoint&) const = default;
};

// `file`: PATHS/<file>.pat, the name the activities and RTS know it by;
// `start_name`, `end_name`: its start and end in words (TrPathStart,
// TrPathEnd).
struct TrackTrainPath final : scene::ComponentOf<TrackTrainPath> {
    std::string file;
    std::string start_name;
    std::string end_name;
    std::vector<TrainPathPoint> points;
};

[[nodiscard]] bool is_train_path_object(const scene::Object& object) noexcept;

// A point at a place of the track found (nearest_track_place), its `place`
// kept to the millimetre.
[[nodiscard]] TrainPathPoint train_path_point(const TrackPlaceFound& at, TrainPathPointKind kind = TrainPathPointKind::through);

// Rails this near where a point was are its rails laid again, m in plan.
inline constexpr double rails_again_within = 0.5;
// Where a point is on the scene's track now: on its own object, else on the
// rails laid again where it was. None: no rails there.
struct TrainPathSpot {
    TrackSpot spot;
    TrackPose pose; // the heading the way the track object's path runs
};
[[nodiscard]] std::optional<TrainPathSpot> train_path_spot(const scene::Scene& scene, const TrainPathPoint& point, const PieceSource& pieces);

// After the track changed: every point's `track`, `path`, `distance` and
// `place` made those of train_path_spot (a point with no rails stays as it
// was), the object's Transform put at the start. True: something changed.
bool follow_train_path(scene::Object& object, const PieceSource& pieces);

// A file name (without .pat) no other path of the scene has, nor `taken`
// (core::fold_case: one file for Windows): `wanted`, else `wanted`_2, _3 ... `except`: this object's
// own does not count.
[[nodiscard]] std::string free_train_path_file(const scene::Scene& scene, const std::string& wanted, const std::set<std::string>& taken = {},
                                               scene::ObjectId except = 0);
// A path's name as a file's: Latin letters in lower case, digits, '_' and
// '-'; Russian and Ukrainian letters in Latin ones; "path" when none is left.
[[nodiscard]] std::string train_path_file_stem(std::string_view name);
// A name a file can have (its letters any, no '/' nor the others Windows
// does not take).
[[nodiscard]] bool valid_train_path_file(std::string_view file) noexcept;

// TrackTrainPath (register_track_components registers it too).
void register_train_path_components(scene::Registry& registry);

} // namespace openrts::track
