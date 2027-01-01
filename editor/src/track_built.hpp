// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track scene built as the project's build would build it
// (docs/editor.md stage 4, parts 6 and 7; project/build.hpp), for the
// Problems window (the build's notes), the Track map (its network) and the
// train paths (their ways on it):
// the inputs read once per project (again when the last build's numbers,
// Scenes/track_ids.json5, change), the track built again only when the
// track scene changed (World::track_revision), on the editor's thread
// (about 50 to 120 ms on Kuban's track).

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <openrts/project/build.hpp>
#include <openrts/project/signal_units.hpp>
#include <openrts/project/train_paths.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/track/build.hpp>

namespace openrts::editor {

struct TrackFrame;

class TrackBuilt {
public:
    // The track built for the track scene as it is now (built again when
    // it changed); null with error() when it cannot be.
    const track::BuiltTrack* get(const TrackFrame& frame);
    // The game's network of it (made when first asked after a build; kept
    // by whoever holds it past the next build); null without a build.
    std::shared_ptr<simulation::TrackNetwork> network(const TrackFrame& frame);
    // The train paths' ways on it (made when first asked after a build):
    // what finds one, null without a build, and the scene's, each with its
    // way or why it has none (those whose points stayed as they were).
    std::shared_ptr<const project::TrainPathFinder> path_finder(const TrackFrame& frame);
    const std::vector<project::TrainPathFound>& train_paths(const TrackFrame& frame);
    // A step that changed train paths alone took the track scene from
    // revision `from` to `to`: the track built before it stays good.
    void train_paths_changed(std::uint64_t from, std::uint64_t to);
    // What the build takes besides the scene (null without a project); what
    // the project's own .rtsdb says of its signals (null: none; read when
    // first asked, again when the file changed). Neither builds the track.
    const project::TrackInputs* inputs(const TrackFrame& frame);
    std::shared_ptr<const project::RouteSignalUnits> signal_units(const TrackFrame& frame);
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    [[nodiscard]] double took_ms() const noexcept { return took_ms_; }
    // Grows with every build (the windows' caches).
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }
    void reset();
    // The inputs read again with the next build (own pieces' files changed).
    void read_inputs_again() noexcept { inputs_.reset(); }

private:
    std::string project_;
    std::optional<project::TrackInputs> inputs_;
    std::filesystem::file_time_type ids_stamp_{}, units_stamp_{};
    std::shared_ptr<const project::RouteSignalUnits> units_;
    bool units_read_ = false;
    bool stale_ = false; // the inputs read again since the track was built
    bool read_inputs(const TrackFrame& frame);
    std::uint64_t revision_ = 0;
    std::optional<track::BuiltTrack> built_;
    std::shared_ptr<simulation::TrackNetwork> network_;
    bool network_made_ = false;
    std::shared_ptr<const project::TrainPathFinder> finder_;
    std::vector<project::TrainPathFound> paths_;
    bool paths_found_ = false;
    std::map<scene::ObjectId, std::pair<std::vector<track::TrainPathPoint>, project::TrainPathWay>> ways_; // by path, for its points
    std::string error_;
    double took_ms_ = 0.0;
    std::uint64_t generation_ = 0;
};

} // namespace openrts::editor
