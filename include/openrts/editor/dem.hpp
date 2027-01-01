// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's geodata (docs/editor.md, stage 7): real relief for the
// ground from elevation data. Readers of our own (no GDAL, no PROJ): HGT
// (SRTM's 1201 or 3601 posts a side, big-endian int16, -32768 a void, also
// gzipped as the Terrain Tiles' "skadi" are) and GeoTIFF (int16/uint16/
// int32/float32/float64, strips or tiles, no compression, LZW or Deflate,
// the horizontal and the floating-point predictors; latitude and longitude
// (WGS 84) or UTM north or south). The sources downloaded with no key and
// no account (Terrain Tiles on AWS Open Data, Copernicus GLO-30), each one
// degree square ("cell") once into a cache in the user's folder shared by
// the projects (%LOCALAPPDATA%\openRTS\dem); or one's own files. A request
// (tiles of the route, or a box of latitudes and longitudes) becomes a
// heightmap in degrees for the heightmap import (terrain_edit.hpp): its
// voids filled, smoothed if asked, placed by its edges' latitudes and
// longitudes by the route's place on the globe (formats/route_geo.hpp: its
// own point, or MSTS's map). The work runs on a thread of its own
// (DemLoader), cancellable, the downloads with the program's User-Agent.
// No ImGui here (the tests reach all of it).

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <openrts/editor/overlays.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/platform/http.hpp>

namespace openrts::editor {

// Where a grid's posts are: latitude and longitude (WGS 84, degrees), UTM
// (metres, a zone north or south), Web Mercator (metres, EPSG:3857).
enum class DemCrs : std::uint8_t { geographic, utm, mercator };

// A grid of heights (metres, NaN where the data has none), rows from the
// north. Post (column, row) lies at x = x0 + column * dx, y = y0 - row * dy:
// longitude and latitude in degrees, or easting and northing in metres.
struct DemGrid {
    std::uint32_t width = 0, height = 0;
    std::vector<float> values;
    double x0 = 0.0, y0 = 0.0, dx = 0.0, dy = 0.0;
    DemCrs crs = DemCrs::geographic;
    int utm_zone = 0;
    bool utm_south = false;
    std::string name; // its file's, for messages

    [[nodiscard]] float at(std::uint32_t column, std::uint32_t row) const noexcept {
        return values[static_cast<std::size_t>(row) * width + column];
    }
    // The height at a latitude and longitude, bilinear between the four
    // posts round it (a void among them left out, the rest weighed); nullopt
    // outside the grid or with all four void.
    [[nodiscard]] std::optional<double> sample(double latitude, double longitude) const;
    // The box it covers on the globe, its outer posts (a UTM grid's: the box
    // round its edges).
    [[nodiscard]] GeoBox bounds() const;
    // Degrees between posts north-south and east-west (a UTM grid's at its middle).
    [[nodiscard]] std::pair<double, double> step_degrees() const;
};

// gzip's bytes unpacked (nullopt and why).
[[nodiscard]] std::optional<std::string> gunzip(std::string_view bytes, std::string& error);
[[nodiscard]] bool is_gzip(std::string_view bytes) noexcept;

// A one degree square of the globe by its south-west corner.
struct DemCell {
    int south = 0;
    int west = 0;
    auto operator<=>(const DemCell&) const = default;
};
// "N53E087", "S12W077": SRTM's name of the cell.
[[nodiscard]] std::string hgt_name(const DemCell& cell);
// The cell an HGT file's name says (its first 7 letters, any case), or nullopt.
[[nodiscard]] std::optional<DemCell> hgt_cell(std::string_view file_name);
// The cells a box touches (each degree it reaches), south to north, west to east.
[[nodiscard]] std::vector<DemCell> dem_cells(const GeoBox& box);

// Only this part wanted of a file (a box of latitudes and longitudes): the
// grid read keeps the posts round it (two more each way).
using DemWindow = std::optional<GeoBox>;
// An HGT file's bytes (unpacked) of `cell`: 1201 or 3601 posts a side.
[[nodiscard]] std::optional<DemGrid> read_hgt(std::string_view bytes, const DemCell& cell, std::string& error, const DemWindow& window = {});
// A GeoTIFF's bytes (classic or BigTIFF; its first image).
[[nodiscard]] std::optional<DemGrid> read_geotiff(std::string_view bytes, std::string& error, const DemWindow& window = {});
// A file of either kind by its name and its first bytes (.hgt, .hgt.gz,
// .tif, .tiff; an HGT's cell by its name).
[[nodiscard]] std::optional<DemGrid> read_dem_file(const std::filesystem::path& file, std::string& error, const DemWindow& window = {});
// Just where a GeoTIFF lies (its first image's box; nothing decoded); an
// HGT's box by its name.
[[nodiscard]] std::optional<GeoBox> dem_file_bounds(const std::filesystem::path& file, std::string& error);

// UTM on WGS 84 (Snyder's series: millimetres within a zone).
struct UtmPoint {
    double easting = 0.0;
    double northing = 0.0;
};
[[nodiscard]] int utm_zone_of(double longitude) noexcept;
[[nodiscard]] UtmPoint utm_from_geo(double latitude, double longitude, int zone, bool south) noexcept;
[[nodiscard]] formats::GeoPoint geo_from_utm(double easting, double northing, int zone, bool south) noexcept;

// Each void (NaN) filled from the posts round it: means of the posts with
// data over coarser and coarser grids, then back down (smooth over a large
// void, the edges' heights kept). The count filled; with no data at all
// every post is 0.
std::size_t fill_voids(std::vector<float>& values, std::uint32_t width, std::uint32_t height);
// `passes` of a 3 x 3 binomial filter (1 2 1): a post's noise smoothed, the
// relief kept. Voids stay voids.
void smooth_heights(std::vector<float>& values, std::uint32_t width, std::uint32_t height, int passes);

// A place typed or pasted from a web map: "53.76, 87.13", "53.76N 87.13E",
// "N 53.76° E 87.13°", "53°45'36\"N 87°07'48\"E", "-33.9 18.4" (latitude
// first; a letter N/S/E/W, Russian С/Ю/В/З too, may swap them). nullopt
// and why (one line) for anything else: never throws.
[[nodiscard]] std::optional<formats::GeoPoint> parse_coordinates(std::string_view text, std::string& error);

// The sources.
enum class DemSourceKind : std::uint8_t { terrain_tiles, copernicus, files };
inline constexpr std::size_t dem_source_count = 3;
struct DemSource {
    DemSourceKind kind;
    const char* key;    // "terrain_tiles", "copernicus", "files" (settings, MCP)
    const char* name;   // English, for tr()
    const char* folder; // the cache's folder for it ("" none)
    // What its terms ask to be shown with it, and written into the route
    // (the project's Content/ELEVATION_CREDITS.txt, built into the route).
    const char* credit;
    const char* terms; // where its terms are
};
[[nodiscard]] std::span<const DemSource> dem_sources() noexcept;
[[nodiscard]] const DemSource& dem_source(DemSourceKind kind) noexcept;
[[nodiscard]] std::optional<DemSourceKind> dem_source_of(std::string_view key) noexcept;
// A cell's address and its file in the cache (relative to the cache's
// folder): "terrain-tiles/N53/N53E087.hgt.gz". "" for one's own files.
[[nodiscard]] std::string dem_cell_url(DemSourceKind source, const DemCell& cell);
[[nodiscard]] std::string dem_cell_file(DemSourceKind source, const DemCell& cell);
// %LOCALAPPDATA%\openRTS\dem (else the user data folder's dem).
[[nodiscard]] std::filesystem::path default_dem_cache();
// The cache's size (bytes) and emptied (false and why).
[[nodiscard]] std::uint64_t dem_cache_bytes(const std::filesystem::path& folder);
bool clear_dem_cache(const std::filesystem::path& folder, std::string& error);

// What the area of a request is on the route (`geo`: where the route is on
// the globe): the tiles touched by a box of latitudes and longitudes
// (sampled every 128 m and along its edges), and the box round tiles (their
// edges sampled: MSTS's map turns them against north), with `margin` degrees
// round it.
[[nodiscard]] std::vector<TerrainKey> tiles_in_box(const formats::RouteGeo& geo, const GeoBox& box);
[[nodiscard]] std::optional<GeoBox> box_of_tiles(const formats::RouteGeo& geo, std::span<const TerrainKey> tiles, double margin = 0.0);
// The tile a latitude and longitude lies on (nullopt off the route's map).
[[nodiscard]] std::optional<TerrainKey> tile_at(const formats::RouteGeo& geo, double latitude, double longitude);

inline constexpr std::size_t dem_most_tiles = 64;  // at once: 64 tiles of 2 x 2 km, about 128 MB of memory
inline constexpr std::uint32_t dem_most_side = 4096; // the heightmap's pixels a side at most

struct DemRequest {
    DemSourceKind source = DemSourceKind::terrain_tiles;
    // Where the route is on the globe as it is asked for (the work runs on
    // its own thread: the project may be tied elsewhere meanwhile).
    formats::RouteGeo geo;
    // The area: whole tiles; with `box`, only inside it (tiles with no
    // ground it touches are made whole).
    std::vector<TerrainKey> tiles;
    std::optional<GeoBox> box;
    // One's own files and folders (source files): every .hgt, .hgt.gz,
    // .tif, .tiff in them.
    std::vector<std::filesystem::path> files;
    std::filesystem::path cache; // empty: default_dem_cache()
    // A height: multiplier x the data's + offset (metres).
    double offset = 0.0;
    double multiplier = 1.0;
    int smoothing = 1;      // passes
    bool fill_voids = true; // else a void is 0 m
    // Metres over which it fades in from ground it leaves as it is (the
    // area's edge beside ground kept).
    double feather = 100.0;
};

struct DemProgress {
    std::size_t cells = 0;      // files to read
    std::size_t cells_done = 0;
    std::string current;        // the file being downloaded ("N53E087.hgt.gz"), "" none
    std::uint64_t received = 0; // its bytes so far
    bool reading = false;       // the files read, the heightmap made
};

struct DemResult {
    std::string error;             // one line ("" fine)
    HeightmapImage image;          // metres
    HeightmapSettings settings;    // geographic, its edges, the area, the feather
    std::vector<std::string> credits;
    std::size_t downloaded = 0;    // files fetched now
    std::size_t cached = 0;        // files found in the cache
    std::vector<std::string> none; // cells with no data there (the sea): 0 m
    std::size_t voids = 0;         // posts with no data filled
    double lowest = 0.0, highest = 0.0;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// A GET: the request, the body's sink (false stops it).
using DemFetch = std::function<platform::HttpResponse(const platform::HttpRequest&, const std::function<bool(const char*, std::size_t)>&)>;

// The whole work on this thread: the cells missing from the cache
// downloaded (`fetch`; none given: the network), the files read, the
// heightmap made. `cancel` is looked at between pieces and while a file
// comes; `progress` told as it goes.
[[nodiscard]] DemResult load_dem(const DemRequest& request, const DemFetch& fetch, const std::atomic<bool>& cancel,
                                 const std::function<void(const DemProgress&)>& progress = {});

// The same on a thread of its own.
class DemLoader {
public:
    explicit DemLoader(DemFetch fetch = {});
    ~DemLoader();
    DemLoader(const DemLoader&) = delete;
    DemLoader& operator=(const DemLoader&) = delete;

    // Starts (a work under way cancelled first).
    void start(DemRequest request);
    void cancel();
    [[nodiscard]] bool busy() const;
    [[nodiscard]] DemProgress progress() const;
    // The result once it is done (then nothing till the next start).
    [[nodiscard]] std::optional<DemResult> take();
    // Waits till it is done (the tests).
    void wait();

private:
    void join();
    DemFetch fetch_;
    mutable std::mutex mutex_;
    DemProgress progress_;
    std::optional<DemResult> result_;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> busy_{false};
    std::thread worker_;
};

} // namespace openrts::editor
