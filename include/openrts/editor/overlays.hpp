// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's overlays (docs/editor.md 3.4): pictures laid over the
// ground in the Edit picture, the editor's only (a project's Overlays
// folder, never built into a route or a pack). One's own image tied by its
// corners' latitude and longitude or by 2-3 pins (an image pixel on a route
// place: 2 a similarity, 3 an affine map), or a source of XYZ map tiles (a
// URL template, OpenStreetMap's by default) loaded under OSM's tile usage
// policy: only the tiles the view shows, nearest first, none ahead; a cache
// keeping each tile as the server's headers say (else 7 days), asked again
// conditionally once stale; the program's own User-Agent. Each overlay has
// its opacity and order. A terrain tile's picture is worked out here pixel
// by pixel (a route point -> latitude and longitude by the route's place on
// the globe, formats/route_geo.hpp -> the image's pixel or Web Mercator's)
// for the game to draw. A third kind is a layer of marks and lines out of a
// .gpx, .kml or .kmz file, drawn as they are, not as a picture
// (map_marks.hpp).
// No ImGui and no GPU here (the tests reach all of it).

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <glm/mat4x4.hpp>

#include <openrts/editor/terrain_edit.hpp>
#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/platform/http.hpp>

namespace openrts::editor {

enum class OverlayKind : std::uint8_t { image, tiles, marks };
// How an image tied by its corners lies between them: as a web map's
// screenshot (Web Mercator: rows even in Mercator's y) or even in degrees.
enum class OverlayProjection : std::uint8_t { mercator, degrees };

// An image pixel (from its top left, x right, y down) on a route place.
struct OverlayPin {
    double u = 0.0;
    double v = 0.0;
    RoutePoint place;
};

struct GeoBox {
    double north = 0.0, south = 0.0, west = 0.0, east = 0.0; // degrees: the image's outer edges
};

inline constexpr const char* osm_tile_url = "https://tile.openstreetmap.org/{z}/{x}/{y}.png";
inline constexpr const char* osm_attribution = "\xC2\xA9 OpenStreetMap contributors";
inline constexpr const char* osm_fix_the_map = "https://www.openstreetmap.org/fixthemap";

// What the layers of marks are coloured by one after another.
inline constexpr std::uint32_t marks_colours[] = {0xF5A623, 0x35C4E8, 0xE85AA8, 0x7BD14A, 0xA98BF5, 0xF2604F};

struct Overlay {
    std::string name; // its file's: Overlays/<name>.overlay.json5
    OverlayKind kind = OverlayKind::image;
    bool shown = true;
    double opacity = 0.6;
    int order = 0; // a larger one drawn over a smaller
    // An image: its file (in the project, or a full path), tied by its
    // corners or by its pins.
    std::string image;
    std::optional<GeoBox> corners;
    OverlayProjection projection = OverlayProjection::mercator;
    std::vector<OverlayPin> pins;
    // Tiles: the URL ({z}, {x}, {y}), the largest zoom, what the map's
    // authors ask to be shown with it.
    std::string url = osm_tile_url;
    int max_zoom = 19;
    std::string attribution;
    // Marks and lines: the .gpx, .kml or .kmz (in the project, or a full
    // path); the colour (0xRRGGBB) of what has none in the file, or of all
    // of it (`own_colours` false).
    std::string file;
    std::uint32_t colour = marks_colours[0];
    bool own_colours = true;
};

// The overlay's file and back. A name is kept to letters, digits, '-', '_'
// and spaces ("" is refused).
[[nodiscard]] std::optional<Overlay> read_overlay(std::string_view text, const std::string& name, std::string& error);
[[nodiscard]] std::string write_overlay(const Overlay& overlay);
[[nodiscard]] bool overlay_name_ok(std::string_view name);
// A name made of any text ("a file.gpx"'s stem): what is not allowed a blank,
// "marks" when nothing is left.
[[nodiscard]] std::string overlay_name_of(std::string_view text);
// The project's Overlays folder: its overlays by order, then name (a file
// that cannot be read: its error in `errors`).
[[nodiscard]] std::vector<Overlay> read_overlays(const std::filesystem::path& folder, std::vector<std::string>& errors);
bool save_overlay(const std::filesystem::path& folder, const Overlay& overlay, std::string& error);
bool delete_overlay(const std::filesystem::path& folder, const std::string& name, std::string& error);
// What the view shows with it: the given text; OSM's server's tiles never
// without OSM's.
[[nodiscard]] std::string overlay_attribution(const Overlay& overlay);
[[nodiscard]] bool osm_server(std::string_view url);
// "openRTS-editor/<version> (+https://openrts.dev)": the same for every
// request and release but for the version.
[[nodiscard]] std::string overlay_user_agent();

// An image's pins as a map from a route point (metres) to its pixel: u =
// m[0] x + m[1] z + m[2], v = m[3] x + m[4] z + m[5]. Two pins: a
// similarity (no mirror: north up stays up), three: affine; nullopt (and
// why) for fewer, more, or pins on one place or one line.
[[nodiscard]] std::optional<std::array<double, 6>> pin_map(std::span<const OverlayPin> pins, std::string& error);

// Web Mercator: a latitude and longitude's pixel on the world's map at a
// zoom (256 a tile; x east, y south from the north-west corner) and back.
struct TileKey {
    int z = 0;
    int x = 0;
    int y = 0;
    auto operator<=>(const TileKey&) const = default;
};
[[nodiscard]] std::array<double, 2> mercator_pixel(double latitude, double longitude, int zoom);
[[nodiscard]] formats::GeoPoint mercator_geo(double x, double y, int zoom);
// The least zoom whose pixel is at most `metres` on the ground at that
// latitude, at most `max_zoom`.
[[nodiscard]] int zoom_for(double metres, double latitude, int max_zoom);
[[nodiscard]] std::string tile_url(std::string_view url_template, const TileKey& key);
// The tile's address checked: https://, {z}, {x} and {y} (else why not).
[[nodiscard]] bool tile_url_ok(std::string_view url_template, std::string& error);

// The cache's reading of the server's headers: until when a tile is fresh
// (Unix seconds). Cache-Control's max-age less the copy's Age, else
// Expires (against Date), else 7 days; never less than 5 minutes (no-cache,
// or a copy stale when it comes), or than its stale-while-revalidate up to
// an hour: a tile is never asked for again in a loop.
inline constexpr std::int64_t tile_default_seconds = 7 * 24 * 3600;
inline constexpr std::int64_t tile_least_seconds = 300;
inline constexpr std::int64_t tile_most_least_seconds = 3600;
[[nodiscard]] std::int64_t tile_fresh_until(const platform::HttpResponse& response, std::int64_t now);
// An HTTP date ("Sun, 06 Nov 1994 08:49:37 GMT") as Unix seconds.
[[nodiscard]] std::optional<std::int64_t> parse_http_date(std::string_view text);

// A decoded tile (RGBA8, straight alpha).
struct TileImage {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
};

// The map tiles: in memory, on disk (`folder`/<source>/<z>/<x>/<y>.png and
// its .json5: when fetched, fresh until, ETag, Last-Modified), from the
// network. `want` lists the tiles the view shows now (nearest first): a
// worker thread fetches those not fresh on disk, one at a time, the queue
// replaced by each call (nothing fetched for a view gone). A stale tile is
// shown while it is asked again with If-None-Match / If-Modified-Since.
class TileCache {
public:
    using Fetch = std::function<platform::HttpResponse(const platform::HttpRequest&)>;
    using Clock = std::function<std::int64_t()>;
    // `fetch` and `clock` default to the network and the system's clock;
    // `threaded` false: nothing fetched but by load() (the tests).
    TileCache(std::filesystem::path folder, Fetch fetch = {}, Clock clock = {}, bool threaded = true);
    ~TileCache();
    TileCache(const TileCache&) = delete;
    TileCache& operator=(const TileCache&) = delete;

    // In memory now (nullptr: not yet, or it failed).
    [[nodiscard]] std::shared_ptr<const TileImage> peek(const std::string& url_template, const TileKey& key) const;
    void want(const std::string& url_template, std::vector<TileKey> keys);
    // One tile now: from memory or disk while fresh, else fetched (a stale
    // one conditionally). False: failed (why in `error`).
    bool load(const std::string& url_template, const TileKey& key, std::string& error);

    struct Status {
        std::size_t in_memory = 0;
        std::size_t waiting = 0;
        std::size_t fetched = 0;      // this run: from the network (200)
        std::size_t revalidated = 0;  // this run: 304
        std::size_t failed = 0;
        std::string last_error;
    };
    [[nodiscard]] Status status() const;
    // Grows each time a tile comes into memory (the pictures worked out again).
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_.load(); }
    // The tiles that came into memory since the last call.
    [[nodiscard]] std::vector<std::pair<std::string, TileKey>> take_arrived();
    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return folder_; }

private:
    struct Entry {
        std::shared_ptr<const TileImage> image;
        std::int64_t fresh_until = 0;
        bool failed = false;
        std::uint64_t used = 0;
    };
    using Key = std::pair<std::string, TileKey>;
    [[nodiscard]] std::filesystem::path file_of(const std::string& url_template, const TileKey& key) const;
    void put(const Key& key, std::shared_ptr<const TileImage> image, std::int64_t fresh_until);
    void run();

    std::filesystem::path folder_;
    Fetch fetch_;
    Clock clock_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::map<Key, Entry> memory_;
    std::vector<Key> queue_;
    std::vector<Key> arrived_;
    std::map<std::string, std::int64_t> refused_until_; // a source that refused (403, 429): left alone a while
    Status counts_;
    std::uint64_t use_clock_ = 0;
    std::atomic<std::uint64_t> generation_{0};
    bool stop_ = false;
    std::thread worker_;
};

// The tiles a view shows: the ground (a plane at `ground` metres) in 64 m
// blocks over the 3 x 3 terrain tiles round the eye, those in the view
// (`view_projection` from metres relative to the eye) within `distance`,
// each at the zoom whose pixel is about its pixel on the screen (2 m at
// the finest); nearest first, at most `most`.
struct OverlayView {
    formats::RouteGeo geo; // where the route is on the globe
    RoutePoint eye;
    double eye_height = 0.0;
    double ground = 0.0;
    glm::dmat4 view_projection{1.0};
    double fov = 1.0;            // vertical, radians
    double screen_height = 720.0; // pixels
    double distance = 4000.0;
};
[[nodiscard]] std::vector<TileKey> visible_tiles(const OverlayView& view, int max_zoom, std::size_t most);

// A terrain tile's picture of the overlays (`size` x `size` texels, rows
// from the north, premultiplied RGBA8 in sRGB): each overlay over the ones
// before it by its opacity. An image: by its pins or corners; tiles: the
// finest zoom whose tiles are in memory for each 16-texel block.
struct OverlayLayer {
    double opacity = 1.0;
    // An image, by its pins (`pins`) or else its corners.
    std::shared_ptr<const TileImage> image;
    std::optional<std::array<double, 6>> pins;
    std::optional<GeoBox> corners;
    OverlayProjection projection = OverlayProjection::mercator;
    // Tiles.
    const TileCache* cache = nullptr;
    std::string url;
    int max_zoom = 19;
};
[[nodiscard]] std::vector<std::uint8_t> overlay_picture(const formats::RouteGeo& geo, std::int32_t tile_x, std::int32_t tile_z, std::uint32_t size,
                                                        std::span<const OverlayLayer> layers);
// The terrain tile's corners' latitudes and longitudes' box (nullopt off the map).
[[nodiscard]] std::optional<GeoBox> terrain_tile_box(const formats::RouteGeo& geo, std::int32_t tile_x, std::int32_t tile_z);
// A tile's box on the globe.
[[nodiscard]] GeoBox map_tile_box(const TileKey& key);
// A picture's mip levels (each half the last, down to 1 x 1; box filtered).
[[nodiscard]] std::vector<std::vector<std::uint8_t>> picture_levels(std::vector<std::uint8_t> picture, std::uint32_t size);

} // namespace openrts::editor
