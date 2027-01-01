// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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
#include <openrts/editor/unsaved.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>

#include "ground_covers.hpp"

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
struct Source;
}
namespace openrts::assets {
class HeightField;
}

namespace openrts::editor {

struct MapPicture;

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
    // What the Fill tool planted on a tile (it is in no scene).
    std::function<std::size_t(std::int32_t tile_x, std::int32_t tile_z)> planted;
    // The layers of marks over the geodata window's map (mark_layers.hpp).
    std::function<void(ImDrawList*, const MapPicture&)> over_map;
    // The project's files: another number when they changed; those built.
    std::uint64_t files_version = 0;
    std::function<void(std::vector<project::Source>)> build;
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
    std::size_t planted = 0; // the Fill tool's trees on it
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
    void open_window() { window_open_ = true; }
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
    // What save() would write, for the autosave ("terrain", by the tile), and
    // a tile of it as its files (editor/unsaved.hpp); a copy's tiles put back
    // as they were, not saved. Not while stroking() or previewing().
    void unsaved_parts(std::vector<UnsavedPart>& out) const;
    [[nodiscard]] project::AutosaveStore::Make unsaved_files(const UnsavedPart& part, Until until);
    bool restore(const project::AutosaveCopy& copy, std::string& error);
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
    // Dropped: the ground as it was before it.
    void cancel_stroke();
    // A whole stroke along route points (MCP, the tests): one step of the
    // undo named `name`.
    StrokeResult stroke(const BrushSettings& brush, std::span<const RoutePoint> points, bool keep_objects, const std::string& name);
    // Samples given their heights (the ground brought to a track): one step
    // named `name`. `stays`: an object that stands as it is though the
    // ground under it changes (a platform by the track).
    StrokeResult put_ground(std::span<const GroundSample> samples, bool keep_objects,
                            const std::function<bool(const ObjectKey& key, const RoutePoint& at)>& stays, const std::string& name);
    // Samples shown as a tool's unfinished work (the ground under a road
    // being drawn), instead of those shown before; then kept as a part of
    // the world's open step (which the tool ends), the objects standing on
    // it with it, or dropped.
    void try_ground(std::span<const GroundSample> samples);
    [[nodiscard]] bool trying() const noexcept { return static_cast<bool>(tried_); }
    void drop_ground();
    StrokeResult keep_ground(const std::function<bool(const ObjectKey& key, const RoutePoint& at)>& stays);
    // A heightmap: shown as it would be (preview), then applied (one step)
    // or cancelled.
    bool preview_heightmap(const HeightmapSettings& settings, bool make_tiles, std::string& error);
    // The same of an image made in memory (geodata).
    bool preview_image(const HeightmapSettings& settings, HeightmapImage image, bool make_tiles, std::string& error);
    StrokeResult apply_heightmap(bool keep_objects);
    void cancel_heightmap();

    // Where the project is on the globe (docs/editor.md, stage 7), for all
    // its geodata: what its route scene says (assets::RouteAnchor); without
    // that the place chosen on the map and not written yet; else MSTS's map.
    [[nodiscard]] formats::RouteGeo route_geo() const;
    // It has no place yet, and the first one chosen on the map is its start
    // tile's: a project made here (not of an RTS route) whose tiles all lie
    // off MSTS's map, as a new one's at 0, 0 do.
    [[nodiscard]] bool place_open();
    // Its start tile tied to that point: the project's first place.
    bool tie_start(const formats::GeoPoint& at, std::string& error);
    // The project's tiles with ground (saved or not), its start tile without any.
    [[nodiscard]] std::vector<TerrainKey> route_tiles();
    // The project tied to a point (none: MSTS's map), one step of the undo.
    // The ground already there stays on its tiles.
    bool set_anchor(const std::optional<formats::GeoAnchor>& anchor, std::string& error);
    // Its place for MCP and the editor's state: map own, msts, or none yet;
    // written: said in the route scene (MSTS's without it: by default).
    [[nodiscard]] core::json5::Value geodata_place();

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
    // Esc with the keys in the map's window: closed as by its cross.
    bool geodata_map_escape();
    // A click on the map (`add`: with Ctrl, one more tile) and a box dragged
    // over it; the tiles chosen.
    void geodata_choose(const formats::GeoPoint& at, bool add);
    void geodata_choose_box(const GeoBox& box);
    [[nodiscard]] const std::vector<TerrainKey>& geodata_chosen() const;
    // No ground in the project's own files at all (a new project).
    // (or a new project's first tile alone, untouched: relief takes its place).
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
    // The tool's line in the picture, by the mode ("": the brushes').
    [[nodiscard]] std::string tool_line() const;
    // Neither the camera's tile nor any beside it has ground.
    [[nodiscard]] bool no_ground_near();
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
    // "Fill the tile": covered all over with a layer, one step of the undo;
    // refused (error in words) with no ground there.
    StrokeResult fill_tile(std::int32_t tile_x, std::int32_t tile_z, const assets::TerrainLayer& layer);
    // The tile it fills: the one in the middle of the view, or (looking far)
    // the one the view is over; none with no ground there.
    [[nodiscard]] std::optional<TerrainKey> tile_in_view();
    // The ground's covers (ground_covers.hpp).
    [[nodiscard]] GroundCovers& covers() noexcept { return covers_; }
    // Files let go on a window: pictures on the Ground window, or on the
    // picture while the brush paints, become covers (true: taken).
    bool take_files(std::string_view window, const std::vector<std::filesystem::path>& files);
    // The metres a repeat of a cover: as set here last, as the ground has it, else 4.
    [[nodiscard]] float tiling_of(const std::string& material);
    // A tile's memory and video memory (its heights, the min/max tree), bytes.
    [[nodiscard]] static std::size_t tile_memory();

    [[nodiscard]] TerrainTiles& tiles() noexcept { return tiles_; }
    // Files of the project moved (docs/editor.md, "Moving assets"): the
    // materials and textures of the tiles in memory and of the brush under
    // their new names, a tile that was saved staying so (its file was
    // rewritten the same way). `names`: the new name of each of a tile's
    // references (nullopt: it stays); null: the brush's.
    void rename_files(const std::function<std::vector<std::optional<std::string>>(const TerrainKey* tile, const std::vector<project::Reference>& references)>& names);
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
    // The tile unsaved_files() is copying.
    struct SlowCopy {
        TerrainKey key;
        std::uint64_t version = 0;
        std::shared_ptr<assets::TerrainTile> tile;
    };
    std::optional<SlowCopy> slow_copy_;
    bool has_mouse_ = false;
    bool window_open_ = false;
    Tool last_tool_ = Tool::select;

    // The stroke under way (the mouse's), its first point's place.
    std::unique_ptr<TerrainEdit> edit_;
    std::unique_ptr<TerrainEdit> tried_; // try_ground's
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
    // The covers: the list, the materials the ground has (of which edits_),
    // each one's metres a repeat as set here, the tile "Fill the tile" shows.
    GroundCovers covers_;
    std::vector<std::string> used_covers_;
    std::uint64_t used_covers_of_ = ~std::uint64_t{0};
    std::map<std::string, float> tilings_;
    std::optional<TerrainKey> fill_shown_;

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
    void geodata_forget();
    void geodata_see_ground();
    void geodata_anchor_ui();
    void geodata_edit_anchor();
    bool geodata_tie(const formats::GeoPoint& at);
    // The place written in the route scene (nullopt: none is).
    [[nodiscard]] std::optional<formats::RouteGeo> written_geo() const;
    // What the map window goes by: that, else the click's, else MSTS's map.
    [[nodiscard]] formats::RouteGeo map_geo() const;
    // The tile the route starts on.
    [[nodiscard]] TerrainKey start_tile() const;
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
    [[nodiscard]] bool first_ground_alone() const;
    void update_covers();
    void cover_ui();
    void choose_cover(const std::string& material);
    void outline_tile(const TerrainKey& key, ImU32 colour, ImVec2 pos, ImVec2 size) const;
    // An edit's end: its step on the undo with the objects that followed the ground.
    using Stays = std::function<bool(const ObjectKey& key, const RoutePoint& at)>;
    // (`commit` false: the world's step goes on.)
    StrokeResult finish(std::unique_ptr<TerrainEdit> edit, bool keep_objects, const std::string& name, const Stays& stays = {}, bool commit = true);
    void apply_patches(const std::vector<std::string>& patches);
    void end_stroke();
    void brush_settings_ui();
    void import_ui();
    [[nodiscard]] std::string tile_line();
};

} // namespace openrts::editor
