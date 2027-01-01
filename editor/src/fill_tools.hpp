// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's Fill tool (docs/editor.md, stage 8): what makes bare
// ground with a track a place. Its window and the Edit picture's part of
// it, its MCP tools:
// - the scatter brush (scatter.hpp): a mix of models planted by strokes,
//   an eraser of the same mix, what a stroke would plant shown under the
//   cursor;
// - a row of objects along the track or a drawn line (fill_row.hpp): what
//   it would place shown in the picture till it is placed;
// - roads (road_tools.hpp);
// - platforms along the track (platform_tools.hpp);
// - fences (fence_tools.hpp).
// Each of them one step of the objects' undo.

#include <openrts/editor/host.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "fill_row.hpp"
#include "fence_tools.hpp"
#include "platform_tools.hpp"
#include "road_tools.hpp"
#include "scatter.hpp"

namespace openrts::editor {

class TerrainTools;
class TrackObjectTools;

struct FillFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    const project::Project* project = nullptr;
    World* world = nullptr;
    Tab tab = Tab::edit;
    Tool tool = Tool::select;
    // The ground as the editor has it (its tiles in memory).
    TerrainTools* terrain = nullptr;
    // A file's picture as "Assets" has it: a prefab's too (without it the bridge's).
    std::function<Thumbnail(const std::string& path)> picture;
    // A road's level crossings are its objects.
    TrackObjectTools* track_objects = nullptr;
};

enum class FillMode : std::uint8_t { brush, row, road, platform, fence };

class FillTools {
public:
    FillTools();
    ~FillTools();

    void update(const FillFrame& frame);
    // The Edit picture's part: the brush's strokes, what it would plant.
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    void draw_window();
    void open_window() { window_open_ = true; }
    // [ and ]: the brush's radius. A row: Enter places it, Backspace takes
    // its last point away.
    void shortcuts(bool picture);
    // Ctrl+Z: a row's last point taken back; `again` (Ctrl+Y): put again.
    // True: a row is begun, the key is its own.
    bool line_key(bool again);
    // Esc: a stroke under way undone, a row begun dropped. True when it took it.
    bool escape();
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    [[nodiscard]] FillMode mode() const noexcept { return mode_; }
    // The brush's circle for the game to draw on the ground.
    [[nodiscard]] BrushMark mark() const;
    [[nodiscard]] std::string status() const;
    // What the mouse does now, over the picture ("": the tool's own words).
    [[nodiscard]] std::string tool_line() const { return mode_ == FillMode::road ? roads_.status() : mode_ == FillMode::platform ? platforms_.status() : mode_ == FillMode::fence ? fences_.status() : std::string(); }
    // A road, a platform or a fence under way: Esc drops it.
    [[nodiscard]] bool drawing() const noexcept { return roads_.busy() || platforms_.busy() || fences_.busy(); }

    [[nodiscard]] mcp::json5::Value settings_json() const;
    void load_settings(const mcp::json5::Value& value);
    void add_tools(mcp::Endpoint& endpoint);

    // Saved with the scenes (Ctrl+S).
    [[nodiscard]] std::size_t unsaved() const { return field_.unsaved(); }
    bool save(std::string& error) { return field_.save(error); }
    // The ground changed (the Ground tool's strokes, their undo): what
    // stands on it follows.
    void ground_changed(std::span<const TerrainUpdate> updates);

    // Files of the project moved: the models of the tiles in memory, and of
    // the brush and the row (null: nobody's file), under their new names, as
    // TerrainTools::rename_files.
    void rename_files(const std::function<std::vector<std::optional<std::string>>(const ScatterField::TileKey* tile, const std::vector<project::Reference>& references)>& names);

    [[nodiscard]] ScatterField& field() noexcept { return field_; }
    [[nodiscard]] ScatterBrush& brush() noexcept { return brush_; }
    [[nodiscard]] RowSettings& row() noexcept { return row_; }
    [[nodiscard]] RoadTools& roads() noexcept { return roads_; }
    [[nodiscard]] PlatformTools& platforms() noexcept { return platforms_; }
    [[nodiscard]] FenceTools& fences() noexcept { return fences_; }
    void set_mode(FillMode mode);
    void set_mode(std::string_view id); // "brush", "row", "road", "platform", "fence"
    // A material dragged over a road, a platform or a fence in the picture is its
    // (before the Materials window sees it).
    bool take_material(ImVec2 pos, ImVec2 size);
    // A row along the track from the place nearest `from` to that nearest
    // `to`, or along a line through `points` (route metres): what it would
    // place (nothing changes).
    [[nodiscard]] RowPlan plan_row(const RowSettings& settings, std::span<const glm::dvec3> points);

private:
    void attach();
    void brush_ui();
    void models_ui();
    void row_ui();
    void row_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    void row_reset();
    bool row_place();
    // The row as it is fixed (with `cursor`: as it would be with a click there).
    [[nodiscard]] RowPlan row_plan(const std::optional<glm::dvec3>& cursor);
    [[nodiscard]] const track::TrackPathIndex& track_index();
    [[nodiscard]] std::optional<double> ground(const RoutePoint& point) const;
    [[nodiscard]] std::optional<double> stand(const RoutePoint& point);
    // The chosen object's model when the mix (or the row) has none of it.
    [[nodiscard]] std::optional<std::string> chosen_model() const;
    [[nodiscard]] std::optional<std::string> chosen_prefab() const; // the file of the chosen copy's
    void model_picture_at(const std::string& file, float size, ImU32 strip);
    void add_model(const std::string& file);
    [[nodiscard]] std::string model_picture(const std::string& file) const;
    [[nodiscard]] std::optional<ImVec2> on_screen(double x, double y, double z, ImVec2 pos, ImVec2 size) const;
    void end_stroke();

    FillFrame frame_;
    ScatterField field_;
    RoadTools roads_{field_};
    PlatformTools platforms_{roads_};
    FenceTools fences_{roads_};
    ScatterBrush brush_;
    FillMode mode_ = FillMode::brush;
    bool was_on_ = false; // the tool was this one the last frame
    bool window_open_ = false;
    // "More" of the brush and of the row: open as they were left.
    bool more_brush_ = false;
    bool more_row_ = false;
    Tool last_tool_ = Tool::select;
    bool has_mouse_ = false;
    bool extras_wired_ = false;
    World* wired_world_ = nullptr;
    std::uint64_t track_seen_ = 0;
    std::optional<formats::RoutePosition> cursor_;
    // What the brush would plant under the cursor, and what it was made for.
    std::vector<ScatterSpot> preview_;
    std::string preview_key_;
    std::string last_result_;
    std::size_t count_ = 0;
    int count_frame_ = -1000;
    // A scatter_preview call's place: the brush's circle and what it would
    // plant shown there for a while (a snapshot has them without a mouse).
    std::optional<formats::RoutePosition> shown_cursor_;
    int shown_until_ = -1000;
    ScatterBrush shown_brush_;
    bool pinned_ = false;
    // The models' pictures' files, found once for the route shown.
    mutable std::map<std::string, std::string> pictures_;
    mutable const void* pictures_of_ = nullptr;

    // The row being made.
    RowSettings row_;
    std::vector<glm::dvec3> row_points_;        // a line's corners (route metres)
    std::optional<track::TrackSpot> row_start_; // on the track
    TrackRun row_run_;                          // the track from its start
    std::optional<double> row_end_;             // its end, the run's metres (a click's)
    // These four as they were before each point taken back.
    std::vector<std::tuple<std::vector<glm::dvec3>, std::optional<track::TrackSpot>, TrackRun, std::optional<double>>> row_taken_;
    std::optional<track::TrackPlaceFound> row_hover_; // the track under the cursor before the start
    RowPlan row_shown_;                         // what the picture shows
    std::string row_shown_key_;
    track::TrackPathIndex track_index_;
    std::uint64_t track_index_seen_ = 0;
};

// For Endpoint::set_guard: what a tool began and did not end when it threw
// (a stroke, a preview, a step) is cancelled. What the person has begun
// before the call stays.
[[nodiscard]] std::function<void()> cancel_what_begins(World& world, TerrainTools& terrain, FillTools& fill);

} // namespace openrts::editor
