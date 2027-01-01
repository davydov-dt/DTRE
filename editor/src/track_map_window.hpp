// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's "Track map" window (docs/editor.md stage 4, part 7):
// the track scene's network from above as the build makes it
// (track_built.hpp), drawn by the Track control's map (trackmap): its
// track, junctions, platforms, sidings and stations; over it the Edit
// camera, the chosen track objects and the problems the Problems window
// shows (marks). The wheel zooms, a right drag pans; a click chooses the
// track object there and takes the camera to it. It is made again when the
// track settles after a change, while it is open. The Track tools hold it.

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/mcp/endpoint.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/track/build.hpp>
#include <openrts/trackmap/track_map.hpp>

namespace openrts::editor {

struct TrackFrame;
class TrackBuilt;
class TrackIssues;

class TrackMapWindow {
public:
    TrackMapWindow();
    ~TrackMapWindow();
    TrackMapWindow(const TrackMapWindow&) = delete;
    TrackMapWindow& operator=(const TrackMapWindow&) = delete;

    // Each frame (all three outlive it).
    void update(const TrackFrame& frame, TrackBuilt& built, TrackIssues& issues);
    void draw_window();
    void open_window() { open_ = true; }
    [[nodiscard]] bool is_open() const noexcept { return open_; }
    // track_map (docs/editor.md, "MCP").
    void add_tools(mcp::Endpoint& endpoint);

    // The track object nearest a route place (x, z) within `reach` metres:
    // its id, the node and the distance along it; none without a build.
    struct Found {
        scene::ObjectId object = 0;
        std::uint32_t node = 0;
        double offset = 0.0;
        double distance = 0.0;
        glm::dvec3 at{0.0};
    };
    [[nodiscard]] std::optional<Found> object_at(double x, double z, double reach);

private:
    const TrackFrame* frame_ = nullptr;
    TrackBuilt* built_ = nullptr;
    TrackIssues* issues_ = nullptr;
    bool open_ = false;
    std::shared_ptr<simulation::TrackNetwork> network_; // the map's (kept while it shows it)
    std::vector<track::TrackSpan> spans_;               // its build's
    track::TrackBuildStats stats_;                      // its build's
    double took_ms_ = 0.0;
    std::unique_ptr<trackmap::TrackMap> map_;
    std::uint64_t seen_revision_ = ~0ull;
    std::chrono::steady_clock::time_point changed_at_{};
    std::uint64_t generation_ = ~0ull;
    bool placed_ = false; // the view put on the camera once
    // Where the view goes once the map is made (an MCP choice before it).
    std::optional<std::pair<double, double>> pending_centre_;
    std::string attached_;
    std::string note_;
    // The signals' letters where they stand (the scene's, with its build).
    struct Letter {
        double x = 0.0, z = 0.0;
        std::string text;
    };
    std::vector<Letter> letters_;
    void draw_letters(ImDrawList* draw) const;

    void refresh();
    void choose(scene::ObjectId object, const glm::dvec3& at);
    [[nodiscard]] std::optional<glm::dvec3> camera_eye() const;
};

} // namespace openrts::editor
