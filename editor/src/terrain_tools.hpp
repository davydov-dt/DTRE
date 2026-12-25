#pragma once

// The map editor's terrain tools (docs/editor.md 3.3): the Ground tool's
// window (the brushes, their settings, importing a heightmap), its strokes
// in the Edit picture, the brush's mark for the game to draw, the tiles'
// changes for the game, and the MCP tools on the ground. The edits
// themselves are terrain_edit.hpp's; their steps go on the World's undo
// with the objects' (an object kept on the ground moves in the same step).
// The host (host.cpp) runs it.

#include <openrts/editor/dem.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace openrts::project {
struct Project;
struct NewGround;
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
    // project.json5's new_ground set (and written); false with the error.
    std::function<bool(const project::NewGround&, std::string&)> set_new_ground;
    // project.json5's start_tile set (and written): relief from geodata in
    // a project with no ground yet (its ground goes where it was chosen).
    std::function<bool(std::int32_t tile_x, std::int32_t tile_z, std::string&)> set_start_tile;
    // The project saved, built and its route opened again (the editor
    // starts again): the first ground made too far from the view.
    std::function<bool(std::string&)> save_build_open;
};

// The Ground window's modes: the brushes; "Add ground" (tiles made where
// there is none, stitched to the ground beside them); "Remove a tile";
// "Relief from geodata" (tiles clicked or dragged over in the picture get
// the real relief from elevation data, docs/editor.md stage 7).
enum class TerrainMode : std::uint8_t { brushes, add_tiles, remove_tiles, geodata };

// What is on a tile: removing it is refused while objects or track are.
struct TileContents {
    bool ground = false;
    std::size_t objects = 0; // its scene's objects, and the track scene's others (signals, posts) standing on it
    bool track = false;      // track runs over it (the track scene's, else the built route's database)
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
    // The tiles edited and not saved, in memory, each whole (a removed
    // one's: no tile); the game reads the route's files again after a
    // build: these given again over them.
    [[nodiscard]] std::vector<TerrainUpdate> edited_updates();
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
    // The same of an image made in memory (geodata).
    bool preview_image(const HeightmapSettings& settings, HeightmapImage image, bool make_tiles, std::string& error);
    StrokeResult apply_heightmap(bool keep_objects);
    void cancel_heightmap();

    // Relief from geodata (docs/editor.md, stage 7): the elevation data of
    // the tiles (or the box) loaded on a thread of its own, shown as a
    // heightmap's preview when it comes (update()), then applied (one step
    // of the undo; a project with no ground yet starts where it was put)
    // or cancelled. The request's source and settings are the window's.
    bool geodata_load(std::vector<TerrainKey> tiles, const std::optional<GeoBox>& box, std::string& error);
    [[nodiscard]] bool geodata_busy() const;
    StrokeResult geodata_apply();
    void geodata_cancel();
    // What it is doing or did, a line ("" nothing).
    [[nodiscard]] std::string geodata_status() const;
    // The request's settings (source, files, offset...): the window's.
    [[nodiscard]] DemRequest& geodata_request();
    // The tests: the downloads through `fetch`; wait() till loaded.
    void set_geodata_fetch(DemFetch fetch);
    void geodata_wait();
    // The map window (opened by the Ground window's button).
    void draw_geodata_map();
    void open_geodata_map();
    // No ground in the project's own files at all (a new project).
    [[nodiscard]] bool project_without_ground() const;
    [[nodiscard]] bool previewing() const noexcept { return static_cast<bool>(import_); }
    // The preview's cost: the tiles Apply makes and changes, their memory
    // (a line for the window; "" with no preview).
    [[nodiscard]] std::string import_cost() const;
    [[nodiscard]] std::optional<TerrainEdit::ImportCount> import_count() const {
        return import_ ? std::optional(import_->import_count()) : std::nullopt;
    }

    // The window's mode (the brushes, adding ground, removing a tile).
    [[nodiscard]] TerrainMode mode() const noexcept { return mode_; }
    void set_mode(TerrainMode mode);
    // Whether a tile has ground: the editor's tiles as they are, else the
    // project's Terrain sources and the route's MSTS tiles.
    [[nodiscard]] bool has_ground(std::int32_t tile_x, std::int32_t tile_z);
    // "Add ground": a tile made at each of `keys` with no ground, stitched
    // to the ground beside it (TerrainEdit::add_tiles), one step of the
    // undo; `height` the edges' with no ground beside them. Covered with
    // the ground beside it, else fallback_cover(). Refused (error in words)
    // past most_added_tiles or with none to make.
    StrokeResult add_tiles(std::span<const TerrainKey> keys, double height);
    // The cover each tile the last add_tiles made got.
    [[nodiscard]] const std::map<TerrainKey, TerrainEdit::MadeCover>& last_covers() const noexcept { return last_covers_; }
    // What a new tile with no ground beside it is covered with: the
    // project's new_ground, else usual_ground().
    [[nodiscard]] GroundCover fallback_cover();
    // The ground the project's tiles have most (their Terrain sources'
    // descriptions: MSTS's patches each, else a tile's first layer); none: empty.
    [[nodiscard]] const GroundCover& usual_ground();
    // project.json5's new_ground set (and written); false with the error in `message`.
    bool set_new_ground(const project::NewGround& ground, std::string& message);
    // The project's trash (docs/editor.md, "The trash"): its items, the latest first.
    [[nodiscard]] const std::vector<TrashedTile>& trash();
    // An item of the trash (its folder's name) put back: its files where
    // they were, the tile shown again; refused (why in `message`) where
    // there is ground again or its place has changes not saved.
    bool restore_trashed(const std::string& item, std::string& message);
    // An item of the trash deleted for good.
    bool delete_trashed(const std::string& item, std::string& message);
    // What is on a tile (its scene's objects, the track).
    [[nodiscard]] TileContents tile_contents(std::int32_t tile_x, std::int32_t tile_z);
    // Why a tile may not be removed, in words ("" it may).
    [[nodiscard]] static std::string why_kept(std::int32_t tile_x, std::int32_t tile_z, const TileContents& contents);
    // "Remove a tile": its ground gone, one step of the undo (saved: its
    // files deleted from the project); refused (error in words) while
    // objects or track are on it.
    StrokeResult remove_tile(std::int32_t tile_x, std::int32_t tile_z);
    // A tile's memory and video memory (its heights, the min/max tree), bytes.
    [[nodiscard]] static std::size_t tile_memory();

    [[nodiscard]] TerrainTiles& tiles() noexcept { return tiles_; }
    [[nodiscard]] BrushSettings& brush() noexcept { return brush_; }
    bool keep_objects = true;
    // "Add ground": the new ground's height where no ground is beside it (a
    // lone tile is flat at it); the grid of empty squares is drawn at it.
    // The project's new_ground height when set (typed in the window: kept
    // there), else the view's ground when the mode is first chosen.
    double new_tile_height = 0.0;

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

    // Adding and removing tiles: the mode, the squares a drag marked, the
    // square or tile under the cursor (and what is on it, worked out again
    // when it or the world changes), whether ground is there by the files.
    TerrainMode mode_ = TerrainMode::brushes;
    std::vector<TerrainKey> marked_;
    bool marking_ = false;
    std::optional<TerrainKey> hovered_tile_;
    struct ContentsSeen {
        TerrainKey key;
        std::uint64_t revision = 0;
        TileContents contents;
    };
    std::optional<ContentsSeen> contents_seen_;
    std::map<TerrainKey, bool> files_ground_;
    // The tiles track runs over: the track scene's (made again when the
    // track changes), else the built route's database (once a route).
    std::set<TerrainKey> track_tiles_;
    std::uint64_t track_tiles_revision_ = ~std::uint64_t{0};
    bool track_tiles_of_route_ = false;
    std::string tiles_result_;
    bool height_taken_ = false; // new_tile_height taken from the view or the project for this project
    bool height_typed_ = false; // changed in the window: kept in project.json5 once no field is active
    std::map<TerrainKey, TerrainEdit::MadeCover> last_covers_;
    std::optional<GroundCover> usual_ground_;
    std::optional<std::vector<TrashedTile>> trash_;
    std::set<TerrainKey> restored_pending_; // put back, read when the route is built again (an MSTS tile alone)
    std::string trash_confirm_;             // the item "Delete for good" asks about
    std::string ground_field_;              // the new ground's field as shown
    std::string ground_field_of_;           // ... and the project's value it was taken from
    std::string micro_field_;
    float tiling_field_ = 4.0f;

    void attach();
    [[nodiscard]] std::filesystem::path msts_tiles_folder() const;
    [[nodiscard]] std::optional<ImVec2> on_screen(double x, double y, double z, ImVec2 pos, ImVec2 size) const;
    void tiles_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    void add_ui();
    void new_ground_ui();
    void remove_ui();
    void trash_ui();
    void geodata_ui();
    void geodata_actions_ui();
    void geodata_advanced_ui();
    void geodata_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    void geodata_poll();
    void geodata_choose_box(const GeoBox& box);
    void geodata_open_there();
    void geodata_show_place();
    [[nodiscard]] core::json5::Value geodata_settings() const;
    void load_geodata_settings(const core::json5::Value& value);
    void add_geodata_tool(mcp::Endpoint& endpoint);
    // Relief from geodata: its request, the loader, the map window's view.
    struct GeoState;
    std::unique_ptr<GeoState> geo_;
    // Ground in the project's own files there (its Terrain source, its MSTS tile in Content/TILES).
    [[nodiscard]] bool project_has_ground(std::int32_t tile_x, std::int32_t tile_z) const;
    [[nodiscard]] const TileContents& hovered_contents(const TerrainKey& key);
    [[nodiscard]] const std::set<TerrainKey>& track_tiles();
    bool take_view_height();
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
