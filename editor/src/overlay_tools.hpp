#pragma once

// The map editor's overlays window and their pictures (docs/editor.md
// 3.4): the project's Overlays folder read (and written by the window and
// the MCP tool `terrain_overlay`), the tiles the Edit view shows asked of
// the tile cache, the 3 x 3 terrain tiles round the camera worked out into
// pictures on a thread of their own for the game to draw over the ground,
// and the map's attribution in the picture's corner whenever map tiles are
// shown. overlays.hpp holds what is worked out; the host (host.cpp) runs it.

#include <openrts/editor/host.hpp>
#include <openrts/editor/overlays.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <imgui.h>

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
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
    // tiles are drawn (never hidden: no setting turns it off).
    void draw_in_picture(ImVec2 pos, ImVec2 size) const;
    // The pictures of the terrain tiles round the camera (none when hidden).
    [[nodiscard]] std::vector<std::shared_ptr<const OverlayPicture>> pictures() const;
    void add_tools(mcp::Endpoint& endpoint);

    // The project's overlays (as read), the tiles' cache.
    [[nodiscard]] const std::vector<Overlay>& overlays() const noexcept { return overlays_; }
    [[nodiscard]] TileCache& cache() noexcept { return *cache_; }
    // Changes kept in the project's Overlays folder ("" done, else why not).
    [[nodiscard]] std::string put(const Overlay& overlay);
    [[nodiscard]] std::string remove(const std::string& name);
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

    void read();
    void publish();
    void work();
    bool work_one();
    [[nodiscard]] std::shared_ptr<const TileImage> image_of(const std::filesystem::path& file, std::string& error);
    [[nodiscard]] std::filesystem::path image_path(const std::string& image) const;
    void add_ui();
    [[nodiscard]] std::string status_line(const Overlay& overlay);

    OverlayFrame frame_;
    std::unique_ptr<TileCache> cache_;
    std::filesystem::path folder_; // the project's Overlays
    std::filesystem::path root_;
    std::vector<Overlay> overlays_;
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
};

} // namespace openrts::editor
