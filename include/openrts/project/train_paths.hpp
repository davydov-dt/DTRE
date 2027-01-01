// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track scene's train paths (track/train_paths.hpp) on the track as it
// is built: each point found on the track's network, the way between them
// found as the game finds it (simulation/train_route.hpp), and the .pat the
// game and RTS read. The build writes them (PATHS/<file>.pat); the map
// editor draws them and says where one breaks.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/formats/train_path.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/train_paths.hpp>

namespace openrts::project {

struct TrackInputs;

// How the .pat files are made of the scene (part of the track scene's key
// when it has paths).
inline constexpr std::uint32_t train_path_rule_version = 1;

// Why a path has no way. `message` English with "%s" for `arguments` (the
// interface translates it), of the path itself.
struct TrainPathProblem {
    enum class Kind : std::uint8_t {
        no_end,     // fewer than two points, or both in one place
        rails_gone, // no rails where a point was
        not_built,  // a point's rails are not in the built track
        gap,        // nothing joins the tracks the two points are on
        turn,       // the train has to run past a switch and come back (`turn`: just past it)
        turn_here,  // the way on from a point goes back: the train has to turn there
        no_turn,    // a point the train turns at, the way on going ahead
        turns,      // more than one turn between two points
    } kind = Kind::no_end;
    std::string message;
    std::vector<std::string> arguments;
    std::size_t point = 0;                  // the point it is about (gap, turn: the one not reached)
    glm::dvec3 position{0.0};               // where, the route's metres
    std::optional<glm::dvec3> other;        // gap: the other end
    std::optional<glm::dvec3> turn;         // turn: a place past the switch for the train to turn at
    std::vector<scene::ObjectId> objects;   // the track there
};
[[nodiscard]] std::string train_path_problem_message(const TrainPathProblem& problem);

// A switch a path runs through.
struct TrainPathSwitch {
    scene::ObjectId object = 0;
    glm::dvec3 position{0.0}; // its toe
    double distance = 0.0;    // along the way
    bool facing = true;       // the train comes to it from its toe
    bool diverging = false;   // on (or off) its other track, not the main route's
};

// A path's way on the built track.
struct TrainPathWay {
    simulation::PathPlan plan;
    simulation::TrainRoute route;
    double length = 0.0;                    // m, its runs together
    std::vector<glm::dvec3> places;         // the points' (those found), the route's metres
    std::vector<TrainPathSwitch> switches;  // in the way's order
    std::optional<TrainPathProblem> problem;
    [[nodiscard]] bool ok() const noexcept { return !problem; }
};

class TrainPathFinder {
public:
    // `built` as `network` is made of (its spans are copied: it need not stay).
    TrainPathFinder(std::shared_ptr<const simulation::TrackNetwork> network, const track::BuiltTrack& built);

    [[nodiscard]] const simulation::TrackNetwork& network() const noexcept { return *network_; }
    // A place of a track object's path on the network (`forward`: true), at
    // least 2 m from a switch's toe and a track's end (its branches' first
    // metres are one rail in a .pat's millimetres). None: not built.
    [[nodiscard]] std::optional<simulation::TrackLocation> locate(const track::TrainPathSpot& at) const;
    // The way through the points (the first the start, the last the end).
    [[nodiscard]] TrainPathWay find(const scene::Scene& scene, const track::PieceSource& pieces, std::span<const track::TrainPathPoint> points,
                                    const std::string& name = {}) const;
    // The way as lines along the rails, one a run (a turn between them),
    // a point every `step` metres, the last at the run's end.
    [[nodiscard]] std::vector<std::vector<glm::dvec3>> line(const TrainPathWay& way, double step = 5.0) const;
    // The way as RTS's path; `path.file`: its file and its TrPathName.
    [[nodiscard]] formats::TrainPath file(const TrainPathWay& way, const track::TrackTrainPath& path, const std::string& name) const;
    // The way back over the same rails: the points the other way round, a
    // point put on where the shortest way back would run on other rails.
    [[nodiscard]] std::vector<track::TrainPathPoint> back(const scene::Scene& scene, const track::PieceSource& pieces,
                                                          std::span<const track::TrainPathPoint> points) const;

private:
    std::shared_ptr<const simulation::TrackNetwork> network_;
    std::vector<track::TrackSpan> spans_; // by node, along it
    std::map<scene::ObjectId, std::vector<std::size_t>> of_object_;
    // A switch's own track: its branch's node (its first metres lie on the
    // other branch's).
    std::map<std::pair<scene::ObjectId, std::uint32_t>, std::set<std::uint32_t>> branches_;

    [[nodiscard]] std::optional<scene::ObjectId> object_at(std::uint32_t node, double offset) const;
    [[nodiscard]] TrainPathProblem why_broken(const std::vector<simulation::TrackLocation>& at, std::span<const track::TrainPathPoint> points) const;
};

// Every path of the scene with its way, in the scene's order.
struct TrainPathFound {
    scene::ObjectId object = 0;
    std::string name;
    TrainPathWay way;
};
[[nodiscard]] std::vector<TrainPathFound> find_train_paths(const TrainPathFinder& finder, const scene::Scene& scene, const track::PieceSource& pieces);
[[nodiscard]] bool has_train_paths(const scene::Scene& scene);

// The built track's network as the game makes it (the sections of
// `inputs` with the build's own over them).
[[nodiscard]] std::shared_ptr<simulation::TrackNetwork> built_track_network(const TrackInputs& inputs, const track::BuiltTrack& built);

// The scene's paths as the build writes them: a path with no way is not
// written (its problem told); `taken`: the .pat names the project's own
// files have (core::fold_case, no extension), which stay theirs.
struct TrainPathFiles {
    struct File {
        std::string name; // with .pat
        std::string bytes;
    };
    std::vector<File> files;
    std::vector<std::string> notes; // "<path's name>: <why>"
};
// Why a train path's file cannot be called that (without .pat); "": it can.
[[nodiscard]] std::string why_not_train_path_file(const std::string& file);
// A file's name made of a path's (track::train_path_file_stem), one that
// Windows does not keep for itself (Con: con_path).
[[nodiscard]] std::string train_path_file_named(std::string_view name);
[[nodiscard]] TrainPathFiles train_path_files(const scene::Scene& scene, const TrackInputs& inputs, const track::BuiltTrack& built,
                                              const std::set<std::string>& taken);

} // namespace openrts::project
