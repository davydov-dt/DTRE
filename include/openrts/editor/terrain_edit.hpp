// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's terrain tools on the processor (docs/editor.md 3.3): the
// openRTS tiles being edited, in memory (TerrainTiles); the brushes and
// one edit of the ground (TerrainEdit: a brush's stroke, or a heightmap
// imported), its changes for the game as it goes and its undo when it
// ends, each tile's rectangles before and after (zstd); importing a
// heightmap (PNG16, RAW16). No ImGui, no GPU: the editor's window and its
// MCP tools drive it (editor/src/terrain_tools.cpp), the tests too.
//
// The route's 2 m grid: sample (column, row) lies at x = 2 column, z = 2 row
// metres from tile (0, 0)'s centre, x east and z north. Tile (x, z) holds
// columns x * 1024 - 512 .. x * 1024 + 512 and rows z * 1024 - 512 ..
// z * 1024 + 512, its edge samples its neighbours' too: an edit writes such
// a sample into each tile holding it, so the edges stay equal.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/assets/terrain_tile.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/formats/route_world.hpp>

namespace openrts::editor {

using TerrainKey = std::pair<std::int32_t, std::int32_t>;

// A place on the route in metres from tile (0, 0)'s centre (x east, z north).
struct RoutePoint {
    double x = 0.0;
    double z = 0.0;
};
[[nodiscard]] RoutePoint route_point(const formats::RoutePosition& place);
[[nodiscard]] formats::RoutePosition route_position(const RoutePoint& point, double y = 0.0);

enum class BrushKind : std::uint8_t { raise, lower, smooth, flatten, set_height, noise, ramp, paint, holes };
inline constexpr std::size_t brush_kind_count = 9;
// MCP's names ("raise", "set_height" ...), and English names for tr().
[[nodiscard]] const char* brush_key(BrushKind kind) noexcept;
[[nodiscard]] const char* brush_name(BrushKind kind) noexcept;
[[nodiscard]] std::optional<BrushKind> brush_of(std::string_view key) noexcept;

// The falloff's curve from the full strength's edge (hardness x radius) to
// the radius: smooth (an S), linear, round (a dome), sharp (a cone's).
enum class BrushFalloff : std::uint8_t { smooth, linear, round, sharp };
inline constexpr std::size_t brush_falloff_count = 4;
[[nodiscard]] const char* falloff_key(BrushFalloff falloff) noexcept;
[[nodiscard]] const char* falloff_name(BrushFalloff falloff) noexcept;
[[nodiscard]] std::optional<BrushFalloff> falloff_of(std::string_view key) noexcept;

struct BrushSettings {
    BrushKind kind = BrushKind::raise;
    double radius = 20.0;   // m
    double strength = 0.5;  // 0..1
    BrushFalloff falloff = BrushFalloff::smooth;
    double hardness = 0.2;  // the share of the radius at full strength
    double spacing = 0.25;  // between dabs along the path, a share of the radius
    // Ctrl: lower for raise, raise for lower; erase a layer; fill holes.
    bool invert = false;
    double height = 0.0;    // set_height: metres
    // noise: fBm of value noise.
    std::uint32_t seed = 1;
    double noise_size = 60.0;   // m: the largest feature's size
    int octaves = 4;
    double noise_height = 2.0;  // m: up and down at most
    // ramp: from the stroke's first point to its last, the top this wide at
    // full strength, its sides falling off over the radius.
    double ramp_width = 8.0;
    // paint: the layer (its material) painted.
    assets::TerrainLayer layer;
};

// How much of the brush acts `distance` metres from its centre, 0..1.
[[nodiscard]] double brush_weight(const BrushSettings& brush, double distance) noexcept;
// What a dab of raise does at the centre at full strength: metres (it
// scales with the radius: 2.5 % of it).
[[nodiscard]] double raise_per_dab(const BrushSettings& brush) noexcept;
// A sample of the route's grid (its column east, its row north) and a height for it.
struct GroundSample {
    std::int64_t column = 0;
    std::int64_t row = 0;
    double height = 0.0;
};
// The brushes whose dabs pile up while the button is held still (the
// heights' ones), and how often: by time, not by frames (the same at 30 and
// 240 frames a second; raise at full strength: a quarter of the radius a
// second, 5 m/s at 20 m). A frame longer than held_dab_most counts as that
// long (a stall does not pile dabs up).
[[nodiscard]] bool brush_repeats(BrushKind kind) noexcept;
inline constexpr double held_dab_seconds = 0.1;
inline constexpr double held_dab_most = 0.5;
// fBm of value noise at route metres: -1..1, octaves halving the size and
// the height each.
[[nodiscard]] double fbm_noise(std::uint32_t seed, double x, double z, double size, int octaves) noexcept;
// The smoothing's reach: samples each way the mean takes.
[[nodiscard]] int smooth_reach(const BrushSettings& brush) noexcept;

// What an edit changed in a tile, for the game: cells (row0, column0) ..
// (row0 + rows, column0 + columns), their samples' heights (their far
// edges in) and/or the cells' layers and holes; or everything (`whole`:
// the floor or the layers changed, the tile made or put back); or the tile
// gone (`removed`: no ground there, a made tile undone or a tile removed).
struct TerrainChange {
    TerrainKey tile;
    bool heights = false;
    bool cells = false;
    bool whole = false;
    bool removed = false;
    std::uint32_t row0 = 0, column0 = 0, rows = 0, columns = 0;
};

// The tiles the editor has in memory: each read or made when first asked
// for (Source: the project's Terrain/ sources, else the route's MSTS
// ground made openRTS's own, else none), which changed since the last save.
class TerrainTiles {
public:
    using Source = std::function<std::shared_ptr<assets::TerrainTile>(std::int32_t tile_x, std::int32_t tile_z)>;
    explicit TerrainTiles(Source source = {});

    void set_source(Source source);
    // The tile (asked of the source the first time; none remembered too).
    [[nodiscard]] assets::TerrainTile* get(std::int32_t tile_x, std::int32_t tile_z);
    [[nodiscard]] std::shared_ptr<assets::TerrainTile> shared(std::int32_t tile_x, std::int32_t tile_z);
    // In memory already (not asking the source).
    [[nodiscard]] assets::TerrainTile* loaded(std::int32_t tile_x, std::int32_t tile_z) const;
    // A tile in, or in place of the one there (made by an edit, put back by
    // an undo). `over_removed`: the files there are still a removed tile's
    // (a tile made where one was taken away, not saved since): to the trash
    // when it is saved.
    void put(std::shared_ptr<assets::TerrainTile> tile, bool over_removed = false);
    // A tile the Remove tool took away put back (its undo): its files a
    // save moved to the trash meanwhile come back at the next save.
    void put_back(std::shared_ptr<assets::TerrainTile> tile);
    // None there any longer (an undone tile an edit made; a tile the
    // "Remove a tile" tool took away, `cleared`): at the next save its
    // sources deleted, a cleared one's files moved to the trash.
    void remove(std::int32_t tile_x, std::int32_t tile_z, bool cleared = false);
    // No ground there, the files there a removed tile's.
    [[nodiscard]] bool cleared(std::int32_t tile_x, std::int32_t tile_z) const;
    // The files there a removed tile's (to the trash at the next save),
    // ground in memory there or not.
    [[nodiscard]] bool files_removed(std::int32_t tile_x, std::int32_t tile_z) const;
    // Its files are there and were not read (held by another program,
    // broken): left as they are, never written over nor deleted, and no
    // tile made in its place, till it is forgotten.
    void keep_files(std::int32_t tile_x, std::int32_t tile_z) { kept_.insert({tile_x, tile_z}); }
    [[nodiscard]] bool files_kept(std::int32_t tile_x, std::int32_t tile_z) const { return kept_.contains({tile_x, tile_z}); }
    [[nodiscard]] std::set<TerrainKey> all_kept() const { return kept_; }
    // In memory already: whether it has ground (nullopt: not asked yet).
    [[nodiscard]] std::optional<bool> held(std::int32_t tile_x, std::int32_t tile_z) const;
    void mark_changed(std::int32_t tile_x, std::int32_t tile_z, bool changed = true);
    // What a tile holds has a number of its own: as it was read, after each
    // edit; the undo's patches carry them. Back at the number saved (or
    // read) the tile is not changed any longer.
    [[nodiscard]] std::uint64_t state(std::int32_t tile_x, std::int32_t tile_z) const;
    std::uint64_t new_state(std::int32_t tile_x, std::int32_t tile_z); // an edit's end
    void set_state(std::int32_t tile_x, std::int32_t tile_z, std::uint64_t state); // an undo, a redo
    [[nodiscard]] bool is_changed(std::int32_t tile_x, std::int32_t tile_z) const;
    // Another number whenever some tile holds something else: what was
    // worked out of the ground is worked out anew.
    [[nodiscard]] std::uint64_t edits() const noexcept { return edits_; }
    [[nodiscard]] std::vector<TerrainKey> keys() const; // the tiles in memory
    [[nodiscard]] std::vector<TerrainKey> unsaved() const;
    // Each changed tile's sources written into `folder` (<x>_<z>.terrain.json5
    // and its images, atomically). A tile the Remove tool took away (or one
    // made in its place): the files there, its sources and its MSTS files in
    // `msts_tiles` (the project's Content/TILES: <name>.t, <name>_*.raw),
    // moved into the trash of `project` (move_to_trash; no project: deleted),
    // so the route's build has no ground there and it can be put back. Such
    // a tile put back by an undo after that: its files back from the trash
    // first. An undone made tile's sources deleted.
    bool save(const std::filesystem::path& folder, std::string& error, const std::filesystem::path& msts_tiles = {},
              const std::filesystem::path& project = {});
    // The files a save takes away with a tile there is no ground of any
    // longer (a cleared one's MSTS files in `msts_tiles` too).
    [[nodiscard]] std::vector<std::filesystem::path> files_going(const TerrainKey& key, const std::filesystem::path& folder,
                                                                 const std::filesystem::path& msts_tiles) const;
    // The trash's item a save here made for the tile: forgotten (put back
    // or deleted from the Ground window); its folder; one another run of the
    // editor made.
    void forget_trashed(const TerrainKey& key) { trashed_.erase(key); }
    [[nodiscard]] std::filesystem::path trashed(const TerrainKey& key) const;
    void remember_trashed(const TerrainKey& key, std::filesystem::path folder) { trashed_[key] = std::move(folder); }
    // Waits for its files to come back from the trash (put_back()).
    [[nodiscard]] bool to_come_back(const TerrainKey& key) const;
    // Another number whenever this tile holds something else (0: not in
    // memory); names given anew in it, nothing else changed: renamed().
    [[nodiscard]] std::uint64_t version(const TerrainKey& key) const;
    void renamed(const TerrainKey& key);
    // Everything forgotten (asked again), the trash's items too; a tile not
    // changed forgotten (its files changed elsewhere).
    void clear();
    void forget(std::int32_t tile_x, std::int32_t tile_z);

    // A sample of the route's grid (the first tile holding it), nullopt
    // where no tile does.
    [[nodiscard]] std::optional<double> sample(std::int64_t column, std::int64_t row);
    // The ground at a route point on the tiles' triangles (as the game's
    // assets::HeightField has it); nullopt off them or over a hole.
    [[nodiscard]] std::optional<double> height(const RoutePoint& point);
    [[nodiscard]] bool hole(const RoutePoint& point);

private:
    struct Entry {
        std::shared_ptr<assets::TerrainTile> tile;
        bool changed = false;
        bool cleared = false;  // the files there a removed tile's
        bool put_back = false; // a removed tile put back: its files back from the trash
        std::uint64_t state = 0, saved = 0; // what it holds; what its files do
        std::uint64_t version = 0;          // version()
    };
    std::uint64_t states_ = 0, versions_ = 0;
    Entry& entry(const TerrainKey& key); // made with a number of its own
    std::map<TerrainKey, Entry> tiles_;
    std::uint64_t edits_ = 0;
    std::map<TerrainKey, std::filesystem::path> trashed_; // the trash's item a save made for each
    std::set<TerrainKey> kept_;                           // files there, not read
    Source source_;
};

// The project's trash (docs/editor.md, "The trash"): each tile the Remove
// tool took away, once saved, a folder Trash/<date> <time> <x>_<z>/ holding
// its files as they lay in the project (Terrain/..., Content/TILES/...) and
// trash.json5 listing them. Neither built nor watched; kept till deleted.
struct TrashedTile {
    std::filesystem::path folder;   // its folder
    TerrainKey tile;
    std::string removed;            // when it was saved away: "YYYY-MM-DD HH:MM:SS" (local time)
    std::vector<std::string> files; // relative to the project, '/'
};
inline constexpr const char* trash_list_name = "trash.json5";
// The project's `files` (relative to `project`, '/') moved into a new item
// of its trash; nullopt with `error` (nothing moved then).
[[nodiscard]] std::optional<TrashedTile> move_to_trash(const std::filesystem::path& project, const TerrainKey& tile,
                                                       std::span<const std::string> files, std::string& error);
// The trash's items, the latest first.
[[nodiscard]] std::vector<TrashedTile> trashed_tiles(const std::filesystem::path& project);
// An item's files moved back where they were, the item gone; refused
// (false with `error`, nothing moved) when any of them is there again.
bool restore_from_trash(const std::filesystem::path& project, const TrashedTile& item, std::string& error);
// An item deleted for good.
bool delete_from_trash(const std::filesystem::path& project, const TrashedTile& item, std::string& error);

// What a tile "Add ground" makes is covered with (docs/editor.md, "Adding
// ground"): a painted layer all over; or an MSTS terrain texture on each of
// its patches (a converted route's ground: the shader's textures, a
// patch's texture coordinates); or nothing (grey).
struct GroundCover {
    std::optional<assets::TerrainLayer> layer;
    std::optional<formats::TerrainShader> shader;
    formats::TerrainPatch patch; // with `shader`: its texture coordinates and error bias
    [[nodiscard]] bool empty() const noexcept { return !layer && !shader; }
    // The same ground, the same key (the material and its tiling, or the textures; case not counted).
    [[nodiscard]] std::string key() const;
    // For people: the material's file, or the texture's.
    [[nodiscard]] std::string name() const;
};
// An MSTS terrain texture of the route's TERRTEX as a cover: a repeat a
// patch (128 m), as MSTS's own ground has it; no microtexture given:
// microtex.ace.
[[nodiscard]] GroundCover texture_cover(const std::string& texture, const std::string& microtexture);
// The ground covering most of `tile` along its side (dx, dz) (west -1, 0;
// north 0, 1; the north-east corner 1, 1 ...): a band of 64 cells (128 m,
// a patch) along an edge, a patch's square at a corner. The painted layers
// by their weights, the MSTS patches under them by what the layers leave.
// Empty: none (grey).
[[nodiscard]] GroundCover edge_cover(const assets::TerrainTile& tile, int dx, int dz);
// `tile` covered with `cover` all over (its layers, weights and patches
// replaced; a patch's water flags not taken).
void cover_tile(assets::TerrainTile& tile, const GroundCover& cover);

// The ground at a route point by the terrain's triangles from samples
// (column, row) a reader gives (each 2 x 2 cells fanned round their middle
// sample: MSTS's checkerboard).
using SampleReader = std::function<std::optional<double>(std::int64_t column, std::int64_t row)>;
[[nodiscard]] std::optional<double> grid_height(const SampleReader& read, const RoutePoint& point);

// A heightmap to import (docs/editor.md 3.3).
enum class HeightmapFormat : std::uint8_t { png16, raw16 };
enum class HeightmapBlend : std::uint8_t { replace, add, max, min, mask };
inline constexpr std::size_t heightmap_blend_count = 5;
[[nodiscard]] const char* heightmap_blend_key(HeightmapBlend blend) noexcept;
[[nodiscard]] const char* heightmap_blend_name(HeightmapBlend blend) noexcept;
[[nodiscard]] std::optional<HeightmapBlend> heightmap_blend_of(std::string_view key) noexcept;

struct HeightmapSettings {
    std::filesystem::path file;
    HeightmapFormat format = HeightmapFormat::png16;
    // RAW16: its size and byte order (none given: a square the file's size).
    std::uint32_t width = 0, height = 0;
    bool big_endian = false;
    // Where it lies: by the route's coordinates (its north-west pixel at
    // `corner`, `spacing` metres between pixels), or (geographic) by its
    // corners' latitude and longitude (degrees; the edge pixels' centres on
    // them), on the route as it lies on the globe (`geo`).
    bool geographic = false;
    formats::RouteGeo geo;
    RoutePoint corner;
    double spacing = 2.0;
    double north = 0.0, south = 0.0, west = 0.0, east = 0.0;
    // A pixel's height: multiplier x its value + offset (m).
    double multiplier = 0.01;
    double offset = 0.0;
    HeightmapBlend blend = HeightmapBlend::replace;
    // mask: a grey PNG lying as the heightmap does, white where it is
    // taken, black where the ground stays.
    std::filesystem::path mask;
    // Metres in from its edges over which it fades in (every blend).
    double feather = 0.0;
    // Only these tiles (empty: every tile it touches): relief from geodata
    // by tiles (docs/editor.md, stage 7). The feather then fades it in from
    // the edges they share with ground left out, not from the image's.
    std::vector<TerrainKey> tiles;
    // Only inside this box of latitudes and longitudes (degrees) on ground
    // that is there, the feather from its edges; a tile it makes is filled whole.
    bool clip = false;
    double clip_north = 0.0, clip_south = 0.0, clip_west = 0.0, clip_east = 0.0;
};

// An image's values as they are (0..65535), rows top (north) to bottom.
struct HeightmapImage {
    std::uint32_t width = 0, height = 0;
    std::vector<float> values;
};
// The file read as its settings say (PNG16 or a shallower grey PNG; RAW16
// of that size and byte order).
[[nodiscard]] std::optional<HeightmapImage> read_heightmap(const HeightmapSettings& settings, std::string& error);
// A grey PNG as 0..1 (the mask).
[[nodiscard]] std::optional<HeightmapImage> read_mask(const std::filesystem::path& file, std::string& error);
// Bicubic (Catmull-Rom) between the pixels: (px, py) in pixels from the
// top-left one's centre, the edges held.
[[nodiscard]] double sample_bicubic(const HeightmapImage& image, double px, double py) noexcept;
// Where a route point falls in the image (pixels from its top-left
// pixel's centre); nullopt off the route's map.
[[nodiscard]] std::optional<std::pair<double, double>> heightmap_pixel(const HeightmapSettings& settings, const HeightmapImage& image,
                                                                      const RoutePoint& point);
// The route's rectangle it covers (metres from tile (0, 0)'s centre): west,
// south, east, north; nullopt when its corners are off the map.
struct RouteArea {
    double west = 0.0, south = 0.0, east = 0.0, north = 0.0;
};
[[nodiscard]] std::optional<RouteArea> heightmap_area(const HeightmapSettings& settings, const HeightmapImage& image);

// One undoable edit of the ground: a brush's stroke or a heightmap. The
// tiles it touches are kept as they were (the edit may be cancelled, or
// worked out again from them: a ramp's end moved, an import's settings
// changed) and become its undo when it finishes.
class TerrainEdit {
public:
    // `make` gives a tile where there is none (an import's: flat); none: skipped.
    using MakeTile = std::function<std::shared_ptr<assets::TerrainTile>(std::int32_t tile_x, std::int32_t tile_z)>;
    TerrainEdit(TerrainTiles& tiles, BrushSettings brush);
    ~TerrainEdit();
    TerrainEdit(const TerrainEdit&) = delete;
    TerrainEdit& operator=(const TerrainEdit&) = delete;

    [[nodiscard]] const BrushSettings& brush() const noexcept { return brush_; }
    // The brush's path goes on to `point`: a dab at the first point, then
    // one each spacing x radius along it (a ramp: worked out again to it).
    void to(const RoutePoint& point);
    // One more dab where the path is (the button held still).
    void dab();
    // A frame of a held stroke: the path on to `point` over `seconds`, a
    // dab each spacing along it and, for the brushes that pile up
    // (brush_repeats), one where the path is each held_dab_seconds with no
    // dab (held still, moved slowly); either dab starts both counts again.
    // What a stroke does depends on the path and the time, never on the
    // frame rate.
    void step(const RoutePoint& point, double seconds);
    // A heightmap over the tiles as they were before the edit (again with
    // other settings: the last one undone first); `make` gives the tiles in
    // its area that have no ground. False with `error` (too many tiles).
    bool heightmap(const HeightmapSettings& settings, const HeightmapImage& image, const HeightmapImage* mask, const MakeTile& make,
                   std::string& error);

    // Samples given heights of their own (the ground brought to a track,
    // track_ground.hpp); those no tile holds are left out. How many were put.
    std::size_t put_samples(std::span<const GroundSample> given);

    // "Add ground" (docs/editor.md 3.3): a tile made at each of `keys` that
    // has no ground (those with ground left as they are), stitched to the
    // ground beside it. A sample it shares with a tile that has ground
    // takes that tile's height; the samples it shares with nothing (an edge
    // with no ground across it) go to `height`, eased from a corner held by
    // ground over a quarter of the tile; the rest is the smooth surface
    // between them (Laplace's: cloth stretched between the edges), the
    // tiles made together as one (their shared edges between them too).
    // Along an edge it shares with ground it then leaves at the ground's
    // slope, bent back to that surface over 512 m (no crease: the light
    // falls the same either side). A tile with no ground beside it is flat
    // at `height`. Each tile's floor and step hold its heights (1 cm while
    // they span 655 m or less), so the edges are the neighbours' exactly.
    // Its cover: the ground most of its neighbours' shared edges have
    // (edge_cover; a corner's only with no edge shared), else its nearest
    // new neighbour's, else `fallback`. False with `error`: more than
    // most_added_tiles at once or spread too wide, none to make.
    static constexpr std::size_t most_added_tiles = 64;
    static constexpr std::int32_t widest_added = 32; // tiles a side of the box round them
    bool add_tiles(std::span<const TerrainKey> keys, double height, std::string& error, const GroundCover& fallback = {});
    // The cover each tile add_tiles made got: its name (empty: none, grey),
    // whether from the ground beside it (else the fallback).
    struct MadeCover {
        std::string name;
        bool from_beside = false;
    };
    [[nodiscard]] const std::map<TerrainKey, MadeCover>& made_covers() const noexcept { return made_covers_; }
    // "Remove a tile": the tile's ground gone (its sources and, when saved,
    // its MSTS files: TerrainTiles::remove cleared); the tiles beside it
    // keep their edges. False with `error` where there is no ground.
    // (Whether objects or track stand on it is the caller's to check.)
    bool remove_tile(std::int32_t tile_x, std::int32_t tile_z, std::string& error);
    // A tile covered with one layer all over, over what it had (its MSTS
    // patches, water and holes stay under it). False with `error` where
    // there is no ground; nothing changes where it is so covered already.
    bool fill_tile(std::int32_t tile_x, std::int32_t tile_z, const assets::TerrainLayer& layer, std::string& error);
    // The tiles add_tiles made, remove_tile removed.
    [[nodiscard]] std::size_t made_tiles() const;
    [[nodiscard]] std::size_t removed_tiles() const;

    // A heightmap's tiles: those it made (no ground there before) and the
    // ones with ground it changed.
    struct ImportCount {
        std::size_t made = 0;
        std::size_t changed = 0;
        std::size_t tile_bytes = 0;  // the tiles' data in memory (heights, the min/max tree, weights, holes)
        std::size_t work_bytes = 0;  // the edit's copies while it is shown (gone on Apply)
        std::size_t video_bytes = 0; // their heights on the graphics card (weights besides)
    };
    [[nodiscard]] ImportCount import_count() const;

    // What changed since asked last (each tile's rectangle).
    [[nodiscard]] std::vector<TerrainChange> take_changes();
    [[nodiscard]] bool changed() const noexcept;
    [[nodiscard]] std::size_t dabs() const noexcept { return dabs_; }
    // Tiles the brush could not paint: their 8 layers are others.
    [[nodiscard]] std::size_t full_tiles() const noexcept { return full_tiles_.size(); }
    // The route's rectangle where the ground changed.
    [[nodiscard]] std::optional<RouteArea> area() const;
    // The ground as it was before the edit at a route point (keeping the
    // objects on the ground).
    [[nodiscard]] std::optional<double> height_before(const RoutePoint& point);
    // ... and as it is now (holes not counted).
    [[nodiscard]] std::optional<double> ground_at(const RoutePoint& point);

    // The edit's undo: each tile touched, before and after.
    struct Step {
        std::vector<std::string> before; // a tile's patch each (a container, zstd)
        std::vector<std::string> after;
        [[nodiscard]] std::size_t bytes() const noexcept;
        [[nodiscard]] bool empty() const noexcept { return before.empty(); }
    };
    // Ends it: its step (empty when nothing changed). The changes not yet
    // taken stay to be taken, each touched tile's whole (the rays' mesh,
    // the grass, the water made again).
    [[nodiscard]] Step finish();
    // Everything back as it was; the changes to take.
    void cancel();

private:
    struct Work;
    TerrainTiles& tiles_;
    BrushSettings brush_;
    std::map<TerrainKey, std::unique_ptr<Work>> work_;
    std::optional<RoutePoint> first_, last_;
    double travelled_ = 0.0; // along the path since the last dab
    double held_ = 0.0;      // seconds held since the last dab
    std::size_t dabs_ = 0;
    std::vector<TerrainKey> full_tiles_;
    std::optional<double> target_; // flatten: the first point's height
    std::optional<double> ramp_start_, ramp_end_height_;
    std::optional<RouteArea> ramp_area_;    // the area the ramp changed last
    std::optional<RouteArea> import_area_;  // the area the heightmap changed last
    std::vector<TerrainChange> finished_;   // the changes finish() left
    std::map<TerrainKey, MadeCover> made_covers_;

    Work* work(std::int32_t tile_x, std::int32_t tile_z, bool heights, bool cells);
    void dab_at(const RoutePoint& centre);
    void heights_dab(const RoutePoint& centre);
    void smooth_dab(const RoutePoint& centre);
    void noise_dab(const RoutePoint& centre);
    void cells_dab(const RoutePoint& centre);
    void ramp_to(const RoutePoint& end);
    void restore_heights(const RouteArea& area);
    // The sample's value as the edit has it now / had it before.
    [[nodiscard]] std::optional<double> now(std::int64_t column, std::int64_t row);
    [[nodiscard]] std::optional<double> was(std::int64_t column, std::int64_t row);
    // A sample's new height into every tile holding it.
    void put(std::int64_t column, std::int64_t row, double metres);
    void quantize();
};

// Puts each patch's tile as the patch has it (an undo: the step's before;
// a redo: its after); the changes for the game.
[[nodiscard]] std::vector<TerrainChange> apply_terrain_patches(TerrainTiles& tiles, const std::vector<std::string>& patches);

} // namespace openrts::editor
