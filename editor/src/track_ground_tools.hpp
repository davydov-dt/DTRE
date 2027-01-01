// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The ground brought to the track (docs/editor.md 3.3, "The ground to the
// track"): the Track window's part, the preview's lines in the Edit
// picture and the MCP tool. It works on the chosen track (or a chosen train
// path's way, or a stretch of one); what the ground becomes is
// track_ground.hpp's, the heights are written by the terrain tools as one
// step of the undo. The host (host.cpp) runs it.

#include <openrts/core/json5.hpp>
#include <openrts/editor/track_ground.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/attach.hpp>

#include "terrain_tools.hpp"
#include "track_tools.hpp"

#include <imgui.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::editor {

class TrackObjectTools;

class TrackGroundTools {
public:
    TrackGroundTools(TrackTools& track, TrackObjectTools& objects, TerrainTools& terrain) : track_(track), objects_(objects), terrain_(terrain) {}
    TrackGroundTools(const TrackGroundTools&) = delete;
    TrackGroundTools& operator=(const TrackGroundTools&) = delete;

    void update(const TrackFrame& frame);
    void draw_ui(); // the part of the Track window
    void draw_in_picture(ImVec2 pos, ImVec2 size);
    void add_tools(mcp::Endpoint& endpoint);
    [[nodiscard]] core::json5::Value settings_json() const;
    void load_settings(const core::json5::Value& value);

    // The work itself (the window, MCP, the tests).
    // What it works on: track objects and train paths; of one alone the
    // stretch `from`..`to` metres along it (`to` 0: its end).
    struct Asked {
        std::vector<ObjectKey> objects;
        double from = 0.0, to = 0.0;
        bool operator==(const Asked&) const = default;
    };
    // The ground as it would be, with the lines and the objects standing by the track.
    struct Found {
        std::vector<TrackGroundLine> lines;
        std::vector<TrackGroundBox> boxes;
        std::set<ObjectKey> kept; // objects by the track: they stay as they stand
        TrackGround ground;
        std::size_t pieces = 0; // the track objects and paths it works on
        double length = 0.0;    // m of track asked for
        std::string error;      // translated
    };
    [[nodiscard]] Found find(const Asked& asked, const TrackGroundSettings& settings);
    // Written: one step of the undo named `step`.
    StrokeResult apply(const Found& found, bool keep_objects, const std::string& step);
    [[nodiscard]] Asked chosen() const;

    TrackGroundSettings settings;

private:
    TrackTools& track_;
    TrackObjectTools& objects_;
    TerrainTools& terrain_;
    TrackFrame frame_;
    bool open_ = false;                      // its header, kept in the editor's settings
    bool shown_ = false, was_shown_ = false; // the window's part open this frame, the last
    double from_ = 0.0, to_ = 0.0;
    std::string result_;
    // The preview: made again when what it is of changes.
    std::optional<Found> preview_;
    std::array<std::uint64_t, 3> preview_revision_{~0ull, 0, 0}; // the scenes', the track's, the ground's
    Asked preview_asked_;
    TrackGroundSettings preview_settings_;
    // The boxes of models, by file (lower case).
    std::map<std::string, std::optional<std::pair<glm::vec3, glm::vec3>>> boxes_;
    const void* boxes_route_ = nullptr;

    const Found& preview();
    std::optional<std::pair<glm::vec3, glm::vec3>> model_box(const scene::Object& object, const std::string& file);
    void objects_by_track(Found& found, const TrackGroundReach& near);
};

} // namespace openrts::editor
