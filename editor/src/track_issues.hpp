// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's "Problems" window (docs/editor.md stage 4, part 5): the
// track's checks (track/check.hpp), the build's notes (the track built as
// the project's build would, part 6: track items put again or lost,
// pieces left out) and the terrain's holes no model covers
// (assets/terrain_holes.hpp), by kind; a click on one chooses its objects
// and takes the camera there. With them what the last build says of the
// project's consists and cars (Trains/): a click opens the consist. The
// project's track limits are edited here
// (project.json5). The Track tools (track_tools.hpp) hold it.

#include <openrts/assets/terrain_holes.hpp>
#include <openrts/mcp/endpoint.hpp>
#include "track_built.hpp"

#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/track/check.hpp>
#include <openrts/track/network.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

struct TrackFrame;
struct Bridge;
struct FrameState;

// The project's limits as the checks take them.
[[nodiscard]] track::TrackLimits track_limits_of(const project::TrackLimits& limits);
// The camera taken over a place, looking at it from `distance` metres along
// its heading (north without one), 35 degrees down; false: no camera here.
bool camera_over(const TrackFrame& frame, const glm::dvec3& place, double distance = 60.0);
// The same; "" done, else why not.
[[nodiscard]] std::string camera_to(const Bridge* bridge, const FrameState* frame, const glm::dvec3& place, double distance);

class TrackIssues {
public:
    TrackIssues();
    ~TrackIssues();
    TrackIssues(const TrackIssues&) = delete;
    TrackIssues& operator=(const TrackIssues&) = delete;

    // Each frame (`frame` outlives it): the checks run again when the track
    // changed (settled for a moment) while the window shows and "after each
    // change" is on.
    void update(const TrackFrame& frame, track::PieceSource pieces);
    void draw_window();
    void open_window() { open_ = true; }
    // track_check and track_limits (docs/editor.md, "MCP").
    void add_tools(mcp::Endpoint& endpoint);

    // The track checked now (the window's button, MCP, the tests).
    const track::TrackCheck& check();
    // The holes looked for again in the background (the route's files).
    void find_holes();
    // The holes' search: none asked (or no route's files), under way, done.
    enum class HolesState : std::uint8_t { none, looking, done };
    [[nodiscard]] HolesState holes_state() const noexcept { return holes_state_; }
    // The signals' part of the last check, waited for (MCP, the tests).
    void finish_signals() { take_signals(true); }
    // What the last build says of the project's trains; `open`: one of them
    // clicked (the host opens its consist).
    void set_trains(std::vector<project::TrainProblem> problems, std::function<void(const project::TrainProblem&)> open);
    // The track's issues, the build's, the holes', then the trains'.
    [[nodiscard]] std::vector<const track::TrackIssue*> issues() const;
    // The build it shows the notes of (the Track tools').
    void set_built(TrackBuilt* built) noexcept { built_cache_ = built; }
    // The last check's build (its error, or its numbers).
    [[nodiscard]] const std::string& build_error() const noexcept { return build_error_; }
    [[nodiscard]] const track::TrackBuildStats& build_stats() const noexcept { return build_stats_; }
    // Its objects chosen and the camera over its place; false: no world.
    bool go_to(const track::TrackIssue& issue);
    // The project's limits (the defaults without one); set: project.json5
    // written and the track checked again.
    [[nodiscard]] project::TrackLimits limits() const;
    // A kind's tick: the limits' is the project's (off by default), the
    // others the window's (on).
    [[nodiscard]] bool kind_shown(track::TrackIssueKind kind) const;
    void show_kind(track::TrackIssueKind kind, bool on);
    bool set_limits(const project::TrackLimits& limits, std::string& error);

private:
    const TrackFrame* frame_ = nullptr; // the Track tools' (it lives as long)
    track::PieceSource pieces_;
    bool open_ = false;
    bool auto_check_ = true;
    bool checked_ = false;
    track::TrackCheck result_;
    std::uint64_t checked_revision_ = ~0ull;
    project::TrackLimits checked_limits_;
    std::string attached_;
    double took_ms_ = 0.0;
    std::uint64_t seen_revision_ = ~0ull;
    std::chrono::steady_clock::time_point changed_at_{};
    std::array<bool, track::track_issue_kind_count> shown_{};
    std::optional<std::size_t> chosen_;
    // The holes' search in the background.
    std::future<std::vector<assets::UncoveredHole>> holes_job_;
    std::shared_ptr<std::atomic<bool>> holes_cancel_;
    std::vector<track::TrackIssue> holes_;
    HolesState holes_state_ = HolesState::none;
    // The build's check (the Track tools' build, shared with the Track
    // map), its notes.
    TrackBuilt* built_cache_ = nullptr;
    std::vector<track::TrackIssue> built_;
    std::string build_error_;
    track::TrackBuildStats build_stats_;
    double build_ms_ = 0.0;
    bool built_once_ = false;
    void check_build();
    // The signals' names and the route points, on copies in the background
    // (seconds on a big route): asked again when a check came meanwhile.
    std::future<std::vector<track::TrackIssue>> signals_job_;
    std::atomic<bool> signals_cancel_{false};
    std::vector<track::TrackIssue> signals_;
    std::uint64_t signals_asked_ = 0, signals_begun_ = 0; // checks counted
    void check_signals();
    void take_signals(bool wait);
    // The trains' problems, and the lines they make in the list.
    std::vector<project::TrainProblem> trains_;
    std::vector<track::TrackIssue> train_lines_;
    std::function<void(const project::TrainProblem&)> open_train_;
    // The limits as typed in the window.
    project::TrackLimits editing_;
    bool editing_active_ = false;
    std::string limits_error_;

    void take_holes();
    void limits_ui();
    void track_summary();
};

} // namespace openrts::editor
