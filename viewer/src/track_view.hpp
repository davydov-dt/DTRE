// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_WGPU
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <webgpu/webgpu.h>

#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/debug_lines.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>

#include "viewer_scene.hpp"

namespace openrts::viewer {

// The route's track network in the viewer: drawn as lines over the rails,
// junctions thrown by key, and switch shapes animated from their junction
// state.
class TrackView {
public:
    TrackView(std::unique_ptr<simulation::TrackNetwork> network, formats::RoutePosition origin);

    void attach(WGPUDevice device, WGPUTextureFormat target_format);
    void detach();
    void update(const SceneInput& input, float elapsed);
    // `focus`: where the selected branches of junctions are shown around.
    void draw(WGPURenderPassEncoder pass, const glm::mat4& view_projection, const glm::vec3& focus);
    // Animation frame for a world instance whose shape is a TDB junction's
    // switch: MainRoute at frame 0, the other branch at frame 1.
    [[nodiscard]] std::optional<float> switch_frame(const renderer::StreamedInstance& instance);
    [[nodiscard]] bool is_switch(const renderer::StreamedInstance& instance) const;
    void draw_overlay() const;
    void set_origin(const formats::RoutePosition& origin);
    // Labels of the junctions within `range` of `eye`: id, set branch, and
    // whether a train holds it.
    void collect_labels(std::vector<WorldLabel>& labels, const glm::vec3& eye, float range) const;
    // Platforms and sidings within `range` of `eye` (RTS F7): a thick line
    // along the track between the two ends, blue for platforms and yellow
    // for sidings, and the name on a post above its middle.
    void collect_places(std::vector<WorldLabel>& labels, std::vector<WorldLine>& lines, const glm::vec3& eye, float range) const;
    [[nodiscard]] simulation::TrackNetwork& network() noexcept { return *network_; }
    // A traveller on the track nearest to `eye` (within 5 km).
    [[nodiscard]] std::optional<simulation::TrackTraveller> nearest_track(const glm::vec3& eye);

private:
    [[nodiscard]] glm::vec3 local(const simulation::TrackPoint& point, float lift = 0.0f) const;
    void build_lines();

    std::unique_ptr<simulation::TrackNetwork> network_;
    formats::RoutePosition origin_;
    // The whole route's track every 5 m (Novokuznetsk: 437 000 vertices), made
    // when it is drawn: it was made and sent to the card at each move of the
    // scene's origin (every km), seen or not.
    std::unique_ptr<renderer::DebugLineRenderer> lines_;
    bool lines_stale_ = true;
    // The track diagram (yellow lines): off unless shown before (T, remembered).
    bool visible_ = false;
    std::string message_;
    simulation::JointStatistics joints_;
    std::map<std::uint32_t, std::pair<std::uint32_t, double>> item_places_; // TDB item -> vector node, offset
};

} // namespace openrts::viewer
#endif
