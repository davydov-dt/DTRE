#pragma once

// The map editor's terrain tools (docs/editor.md 3.3): the Ground tool's
// window (the brushes, their settings, importing a heightmap), its strokes
// in the Edit picture, the brush's mark for the game to draw, the tiles'
// changes for the game, and the MCP tools on the ground. The edits
// themselves are terrain_edit.hpp's; their steps go on the World's undo
// with the objects' (an object kept on the ground moves in the same step).
// The host (host.cpp) runs it.

#include <openrts/editor/host.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace openrts::project {
struct Project;
}
namespace openrts::assets {
class HeightField;
}

namespace openrts::editor {

// What the host tells it each frame.
struct TerrainFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    const project::Project* project = nullptr;
    World* world = nullptr;
    Tab tab = Tab::edit;
    Tool tool = Tool::select;
};

// A stroke's or an import's end: how many objects followed the ground,
// how many were fixed (track) and stayed.
struct StrokeResult {
    bool changed = false;
    std::size_t dabs = 0;
    std::size_t tiles = 0;
    std::size_t objects_moved = 0;
    std::size_t objects_fixed = 0;
    std::size_t full_tiles = 0; // paint: tiles with 8 other layers
    std::string error;
};

class TerrainTools {
public:
    TerrainTools();
    ~TerrainTools();
    TerrainTools(const TerrainTools&) = delete;
    TerrainTools& operator=(const TerrainTools&) = delete;

    // Before the windows: the project's tiles (read again when another
    // project or route shows), a stroke ended when the tool changed.
    void update(const TerrainFrame& frame);
    // In the Edit panel after the picture: the strokes (the Ground tool).
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    // The Ground window (shown with the tool, or opened).
    void draw_window();
    // [ and ]: the radius; `picture`: the Edit picture has the keys.
    void shortcuts(bool picture);
    // Esc: a stroke dropped, a preview cancelled (true: it took the key).
    bool escape();
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    [[nodiscard]] bool stroking() const noexcept { return static_cast<bool>(edit_); }

    // The tiles' changes for the game (once a frame).
    [[nodiscard]] std::vector<TerrainUpdate> take_updates();
    // The tiles edited and not saved, in memory (the game reads the route's
    // files again after a build: these given again over them).
    [[nodiscard]] std::vector<std::shared_ptr<const assets::TerrainTile>> edited_tiles();
    // The brush's mark under the cursor (the game draws it as a decal).
    [[nodiscard]] BrushMark mark() const;
    [[nodiscard]] std::size_t unsaved() const;
    // The changed tiles' sources written into the project's Terrain folder.
    bool save(std::string& error);
    // For the status bar ("" nothing to say).
    [[nodiscard]] std::string status() const;

    // The settings kept between runs (the editor's settings file).
    [[nodiscard]] core::json5::Value settings_json() const;
    void load_settings(const core::json5::Value& value);

    // The MCP tools on the ground (docs/editor.md, "MCP").
    void add_tools(mcp::Endpoint& endpoint);

    // A held stroke as the mouse makes it (the picture, the tests): pressed
    // at `at` (false: an edit or a preview under way, or the world busy),
    // dragged frame by frame (`seconds` the frame's time: the held dabs by
    // time), released: however long, one step of the undo.
    bool press(const BrushSettings& brush, const RoutePoint& at);
    void drag(const RoutePoint& at, double seconds);
    void release();
    // A whole stroke along route points (MCP, the tests): one step of the
    // undo named `name`.
    StrokeResult stroke(const BrushSettings& brush, std::span<const RoutePoint> points, bool keep_objects, const std::string& name);
    // A heightmap: shown as it would be (preview), then applied (one step)
    // or cancelled.
    bool preview_heightmap(const HeightmapSettings& settings, bool make_tiles, std::string& error);
    StrokeResult apply_heightmap(bool keep_objects);
    void cancel_heightmap();
    [[nodiscard]] bool previewing() const noexcept { return static_cast<bool>(import_); }
    // The preview's cost: the tiles Apply makes and changes, their memory
    // (a line for the window; "" with no preview).
    [[nodiscard]] std::string import_cost() const;
    [[nodiscard]] std::optional<TerrainEdit::ImportCount> import_count() const {
        return import_ ? std::optional(import_->import_count()) : std::nullopt;
    }

    [[nodiscard]] TerrainTiles& tiles() noexcept { return tiles_; }
    [[nodiscard]] BrushSettings& brush() noexcept { return brush_; }
    bool keep_objects = true;

private:
    TerrainFrame frame_;
    TerrainTiles tiles_;
    BrushSettings brush_;
    std::string attached_;          // the project's root and the route the tiles are of
    const void* attached_route_ = nullptr;
    std::shared_ptr<const core::Vfs> msts_vfs_;
    std::unique_ptr<assets::HeightField> msts_field_;
    std::vector<TerrainUpdate> updates_;
    bool has_mouse_ = false;
    bool window_open_ = false;
    Tool last_tool_ = Tool::select;

    // The stroke under way (the mouse's), its first point's place.
    std::unique_ptr<TerrainEdit> edit_;
    std::optional<RoutePoint> stroke_start_;
    // The ground under the cursor (last frame).
    std::optional<formats::RoutePosition> cursor_;
    float cursor_height_ = 0.0f;
    // Where an MCP stroke ended: the brush shown there till the mouse comes
    // over the picture (an AI client's snapshot sees where it worked).
    std::optional<formats::RoutePosition> shown_at_;
    BrushSettings shown_brush_; // that stroke's brush
    bool cursor_shown_ = false; // the cursor this frame is shown_at_

    // The heightmap import: its settings, the image read, the preview (its
    // tiles: made, changed).
    struct ImportUi;
    std::unique_ptr<ImportUi> ui_;
    std::unique_ptr<TerrainEdit> import_;
    std::optional<HeightmapImage> image_, mask_;
    std::string import_status_;
    std::string last_result_;

    void attach();
    [[nodiscard]] std::shared_ptr<assets::TerrainTile> load_tile(std::int32_t tile_x, std::int32_t tile_z);
    void take_changes(TerrainEdit& edit);
    void push_change(const TerrainChange& change);
    // An edit's end: its step on the undo with the objects that followed the ground.
    StrokeResult finish(std::unique_ptr<TerrainEdit> edit, bool keep_objects, const std::string& name);
    void apply_patches(const std::vector<std::string>& patches);
    void end_stroke();
    void cancel_stroke();
    void brush_settings_ui();
    void import_ui();
    [[nodiscard]] std::string tile_line();
};

} // namespace openrts::editor
