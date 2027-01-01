// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's overlays window and their pictures (docs/editor.md
// 3.4): the project's Overlays folder read (and written by the window and
// the MCP tool `terrain_overlay`), the tiles the Edit view shows asked of
// the tile cache, the 3 x 3 terrain tiles round the camera worked out into
// pictures on a thread of their own for the game to draw over the ground,
// and the map's attribution in the picture's corner whenever map tiles are
// shown. overlays.hpp holds what is worked out; the host (host.cpp) runs it.
// Layers of marks and lines out of .gpx and .kml files are overlays too:
// what the window and MCP do with them is overlay_marks.cpp's, their drawing
// mark_layers.hpp's. Every change of an overlay is a step of the undo.

#include "mark_layers.hpp"

#include <openrts/editor/host.hpp>
#include <openrts/editor/overlays.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <imgui.h>

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace openrts::project {
struct Project;
}

namespace openrts::editor {

struct OverlayFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    const project::Project* project = nullptr;
    bool shown = true; // the Show menu's "Map overlays"
    formats::RouteGeo geo; // where the route is on the globe
    // The changes' steps go here (nullptr: none kept).
    UndoStack* undo = nullptr;
    // Another number whenever the ground of a tile is edited.
    std::function<std::uint64_t(const TerrainKey&)> ground_version;
    // The project's tiles with ground and the one it starts at.
    std::function<std::vector<TerrainKey>()> route_tiles;
    // The project has no place on the globe yet; its start tile tied to one
    // (a step of the undo; false: why not).
    std::function<bool()> place_open;
    std::function<bool(const formats::GeoPoint&, std::string&)> tie;
};

class OverlayTools {
public:
    // `cache_folder`: where map tiles are kept (empty: the user's
    // openRTS/cache/map-tiles); `threaded` false: no threads (the tests:
    // pictures made by work_now()).
    explicit OverlayTools(std::filesystem::path cache_folder = {}, TileCache::Fetch fetch = {}, bool threaded = true);
    ~OverlayTools();
    OverlayTools(const OverlayTools&) = delete;
    OverlayTools& operator=(const OverlayTools&) = delete;

    void update(const OverlayFrame& frame);
    void draw_window();
    void open_window() noexcept { window_open_ = true; }
    // The map's attribution in the picture's lower right corner while map
    // tiles are drawn (never hidden: no setting turns it off); under it the
    // layers' marks.
    void draw_in_picture(ImVec2 pos, ImVec2 size);
    // The layers' marks and lines over the geodata window's map.
    void draw_on_map(ImDrawList* list, const MapPicture& map) const { marks_.draw_on_map(list, map); }
    // Their lines round the camera, for the game to draw (nullptr: none).
    [[nodiscard]] std::shared_ptr<const MapLines> lines() const { return marks_.lines(); }
    // The pictures of the terrain tiles round the camera (none when hidden).
    [[nodiscard]] std::vector<std::shared_ptr<const OverlayPicture>> pictures() const;
    void add_tools(mcp::Endpoint& endpoint);

    // The project's overlays (as read), the tiles' cache.
    [[nodiscard]] const std::vector<Overlay>& overlays() const noexcept { return overlays_; }
    [[nodiscard]] TileCache& cache() noexcept { return *cache_; }
    // Changes kept in the project's Overlays folder ("" done, else why not).
    [[nodiscard]] std::string put(const Overlay& overlay, bool by_tool = false);
    [[nodiscard]] std::string remove(const std::string& name, bool by_tool = false);
    // A layer of marks out of a .gpx, .kml or .kmz: the file read, copied
    // into the Overlays folder (one there already stays where it is), `layer`
    // written beside it under its name, or the file's when it has none.
    [[nodiscard]] std::string add_marks(const std::filesystem::path& file, Overlay layer = {}, bool by_tool = false, std::string* added = nullptr);
    // A new layer of marks before it has a file: over the others, the next colour.
    [[nodiscard]] Overlay next_marks() const;
    [[nodiscard]] const MarkLayers& marks() const noexcept { return marks_; }
    // The camera over a layer's mark or line (`line`), or over the whole
    // file's middle (no `index`).
    [[nodiscard]] std::string show_marks(const std::string& name, std::optional<std::size_t> index, bool line);
    // How far the whole layer lies from the route, metres (nullopt: near it,
    // or not known).
    [[nodiscard]] std::optional<double> marks_far(const std::string& name);
    // The pictures worked out now on this thread (the tests).
    void work_now();
    // The attributions of the map tiles shown now.
    [[nodiscard]] std::vector<std::string> attributions() const;
    [[nodiscard]] std::uint32_t picture_size() const noexcept { return picture_size_; }
    void set_picture_size(std::uint32_t size) noexcept { picture_size_ = size; }

private:
    struct Snapshot {
        std::vector<Overlay> overlays; // shown, by order
        std::filesystem::path root;    // the project's folder
        formats::RouteGeo geo;
        std::uint64_t version = 0;
    };
    struct Image {
        std::filesystem::file_time_type time{};
        std::shared_ptr<const TileImage> image;
        std::string error;
    };
    using Tile = std::pair<std::int32_t, std::int32_t>;

    // `pictures` false: only layers of marks changed, the pictures stay.
    void read(bool pictures = true);
    void publish();
    void work();
    bool work_one();
    [[nodiscard]] std::shared_ptr<const TileImage> image_of(const std::filesystem::path& file, std::string& error);
    [[nodiscard]] std::filesystem::path image_path(const std::string& image) const;
    void add_ui();
    [[nodiscard]] std::string status_line(const Overlay& overlay);
    [[nodiscard]] std::filesystem::path path_of(const Overlay& overlay) const { return image_path(overlay.kind == OverlayKind::marks ? overlay.file : overlay.image); }
    // The layers of marks as `overlays_` has them now.
    void tell_marks();

    // A change: an overlay before and after it (nullopt: none), a file of
    // the folder's before and after (nullptr: none).
    struct Change {
        std::string name;
        std::optional<Overlay> before, after;
    };
    struct FileChange {
        std::filesystem::path file;
        std::shared_ptr<const std::string> before, after;
    };
    struct Step {
        std::filesystem::path folder;
        std::vector<Change> overlays;
        std::vector<FileChange> files;
    };
    // The step done, and kept in the undo; "" or why not.
    [[nodiscard]] std::string commit(const std::string& name, Step step, bool by_tool = false);
    [[nodiscard]] bool apply(const Step& step, bool forward, std::string& error);
    [[nodiscard]] const Overlay* kept(const std::string& name) const; // as its file has it

    // Of a layer of marks in the window: its colour, what is in its file, the list.
    struct MarksUi;
    [[nodiscard]] MarksUi& marks_ui_of(const std::string& name);
    void add_marks_ui();
    // True: `layer` was changed (to be kept).
    [[nodiscard]] bool marks_ui(Overlay& layer);
    void marks_list_ui(const Overlay& layer, const MarkLayers::File& file, MarksUi& ui);
    [[nodiscard]] core::json5::Value marks_json(const Overlay& layer, const std::string& query, std::size_t most) const;
    [[nodiscard]] std::string marks_status(const Overlay& layer) const;

    OverlayFrame frame_;
    std::unique_ptr<TileCache> cache_;
    std::filesystem::path folder_; // the project's Overlays
    std::filesystem::path root_;
    std::vector<Overlay> overlays_; // as the window has them (a slider held)
    std::vector<Overlay> kept_;     // as their files have them
    std::vector<std::string> read_errors_;
    std::string last_error_;
    bool window_open_ = false;
    std::uint32_t picture_size_ = 1024;
    std::optional<Tile> centre_;
    formats::RouteGeo geo_; // what the pictures are worked out by
    double last_read_ = 0.0;
    double last_want_ = -1.0;

    // The pictures' thread.
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::shared_ptr<const Snapshot> snapshot_;
    std::set<Tile> wanted_; // the 3 x 3 round the camera
    std::set<Tile> dirty_;
    std::map<Tile, std::shared_ptr<const OverlayPicture>> pictures_;
    std::map<std::filesystem::path, Image> images_;
    bool stop_ = false;
    bool threaded_ = true;
    std::thread worker_;

    struct AddUi;
    std::unique_ptr<AddUi> add_;

    MarkLayers marks_;
    std::map<std::string, std::shared_ptr<MarksUi>> marks_ui_; // shared: its type is overlay_marks.cpp's
};

} // namespace openrts::editor
