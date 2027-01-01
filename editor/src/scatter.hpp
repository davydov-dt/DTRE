// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's scatter brush on the processor (docs/editor.md, stage 8,
// "The scatter brush"; docs/vegetation.md 4): the tiles' scattered
// instances in memory (assets/scatter.hpp: lists, not scene objects), a
// stroke that plants a mix of models or takes them away, its undo, the
// instances saved into the project's Scatter/ folder. No ImGui, no GPU:
// the editor's window and its MCP tools drive it (fill_tools.cpp), the
// tests too.
//
// Where an instance goes is a matter of the place alone, not of the
// stroke: the route is cut into squares (their side by the density), each
// has one place for an instance, a model, a turn and a size, all of them
// made of the seed and the square's number. A stroke plants the squares
// within the radius of its path, each once: the same seed over the same
// ground gives the same forest however it was painted, and painting over
// it again adds nothing. Low-frequency noise (the same seed) thins it into
// thickets and clearings; the stroke's rim is thinned too.
//
// Nothing is planted on a track (within the clearance of its axis, wider
// along a platform), on ground steeper than the limit, outside the
// heights given, off the ground or over a hole in it, or closer to an
// instance already there than a share of the square.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <openrts/assets/scatter.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/unsaved.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/project/references.hpp>
#include <openrts/track/network.hpp>

namespace openrts::assets {
class RouteContent;
}

namespace openrts::editor {

// A model of the brush's mix and its share of it.
struct ScatterModel {
    std::string file; // as a scene's Model names it
    double share = 1.0;
};

struct ScatterBrush {
    std::vector<ScatterModel> models;
    double radius = 25.0; // m
    double density = 4.0; // instances on 100 square metres where it is thickest
    bool erase = false;   // takes away the instances of its models (of any model with none)
    std::uint32_t seed = 1;
    // The rest ("More").
    bool random_turn = true;
    double size_min = 0.85, size_max = 1.2;
    bool lean = false;             // leans with the slope (stones, not trees)
    double max_slope = 30.0;       // degrees: steeper ground stays bare
    bool limit_heights = false;    // only between height_min and height_max
    double height_min = 0.0, height_max = 0.0;
    double track_clearance = 6.0;  // m from a track's axis
    double clearings = 0.35;       // 0: even; 1: thickets and wide clearings
};
inline constexpr double scatter_least_radius = 1.0, scatter_most_radius = 500.0;
inline constexpr double scatter_least_density = 0.01, scatter_most_density = 400.0;
// Metres from a track's axis: every place tried looks for a track so far
// around, and at a kilometre one stroke took most of a minute.
inline constexpr double scatter_most_clearance = 50.0;
// Along a platform nothing nearer its track's axis than this.
inline constexpr double scatter_platform_clearance = 12.0;
// A stroke plants this many at most (a slip of the density or the radius
// is not a million trees).
inline constexpr std::size_t scatter_most_stroke = 100000;
// The places a stroke looks at, at most, whether it plants there or not (a
// press of the widest circle at the greatest density looks at 3.1 million);
// and a path given whole (MCP), m.
inline constexpr std::size_t scatter_most_places = 4000000;
inline constexpr double scatter_most_path = 1000000.0;

// Where the track is, for the brush: every track object's paths as short
// segments in squares, a platform's span marked.
class TrackMask {
public:
    void clear();
    // Made of the track scene (its paths sampled every 8 m).
    void build(const scene::Scene& track_scene, const track::PieceSource& pieces);
    // A segment by hand (the tests; a route's database).
    void add(const RoutePoint& a, const RoutePoint& b, bool platform = false);
    [[nodiscard]] bool empty() const noexcept { return segments_.empty(); }
    // Whether a point is within `clearance` metres of a track's axis in
    // plan (scatter_platform_clearance at least along a platform).
    [[nodiscard]] bool covers(const RoutePoint& point, double clearance) const;

private:
    struct Segment {
        float ax, az, bx, bz;
        bool platform;
    };
    std::vector<Segment> segments_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells_;
    double origin_x_ = 0.0, origin_z_ = 0.0; // the first segment's start: floats from there
    bool has_origin_ = false;
};

struct ScatterResult {
    std::size_t planted = 0;
    std::size_t removed = 0;
    std::size_t tiles = 0; // changed
    bool full = false;     // it stopped at scatter_most_stroke
    std::string error;
    [[nodiscard]] bool changed() const noexcept { return planted > 0 || removed > 0; }
};

// An instance the brush would plant (the preview under the cursor) or did.
struct ScatterSpot {
    RoutePoint at;
    double y = 0.0;
    std::size_t model = 0; // of the brush's models
};

class ScatterField {
public:
    using TileKey = std::pair<std::int32_t, std::int32_t>;
    // The ground's height at a route point (none: no ground, or a hole).
    using Ground = std::function<std::optional<double>(const RoutePoint&)>;

    ScatterField();
    ~ScatterField();

    void set_ground(Ground ground) { ground_ = std::move(ground); }
    // The world it plants into (its project's Scatter/ folder the sources,
    // its steps the undo), and the route the game shows; none: detached
    // (the game's tiles back as built).
    void attach(World* world, std::shared_ptr<assets::RouteContent> content);
    [[nodiscard]] bool attached() const noexcept { return world_ != nullptr; }
    // The track changed: the mask made again when next needed.
    void track_changed() { mask_stale_ = true; }
    [[nodiscard]] TrackMask& mask() noexcept { return mask_; }
    // The tests' track (no track scene): the mask kept as given.
    void keep_mask() { mask_kept_ = true; }

    // A stroke: everything within the radius of the path from point to
    // point. One step of the world's undo when it ends (none when nothing
    // changed).
    bool begin(const ScatterBrush& brush);
    void to(const RoutePoint& point);
    ScatterResult end(const std::string& name);
    void cancel();
    [[nodiscard]] bool stroking() const noexcept { return static_cast<bool>(stroke_); }
    [[nodiscard]] const ScatterBrush* stroke_brush() const noexcept;
    // What the stroke did so far.
    [[nodiscard]] ScatterResult progress() const;
    // A whole stroke (MCP, the tests).
    ScatterResult stroke(const ScatterBrush& brush, std::span<const RoutePoint> points, const std::string& name);
    // What is within `radius` metres of a line taken away in the world's
    // open step (a road laid through a wood); how many.
    std::size_t clear_along(std::span<const RoutePoint> line, double radius);

    // What a circle at `centre` would plant now: at most `most` of them
    // (the preview: nothing changes).
    [[nodiscard]] std::vector<ScatterSpot> preview(const ScatterBrush& brush, const RoutePoint& centre, std::size_t most = 4000);

    // The ground changed inside `area` (a terrain stroke, its undo): the
    // instances there stand on it again.
    void ground_changed(const RouteArea& area);
    // Once a frame: the tiles whose instances moved with the ground are
    // made again for the game once the ground is left alone.
    void settle();

    // The instances of a tile (read when first asked for; null: none).
    [[nodiscard]] const assets::ScatterTile* tile(std::int32_t tile_x, std::int32_t tile_z);
    // How many stand on a tile; one at least where its file did not read.
    [[nodiscard]] std::size_t standing(std::int32_t tile_x, std::int32_t tile_z);
    // How many instances there are (the tiles in memory, the other
    // sources' rows counted once).
    [[nodiscard]] std::size_t count();
    // The tiles that have any.
    [[nodiscard]] std::vector<TileKey> tiles();

    [[nodiscard]] std::size_t unsaved() const;
    [[nodiscard]] std::vector<TileKey> unsaved_tiles() const;
    // A tile in memory; null: not read yet, or its source does not read.
    [[nodiscard]] const assets::ScatterTile* loaded(const TileKey& key) const;
    // Files of the project moved (docs/editor.md, "Moving assets"): the
    // models of the tiles in memory under their new names, a tile that was
    // saved staying so (its file was rewritten the same way). `names`: the
    // new name of each of a tile's models (nullopt: it stays).
    void rename_files(const std::function<std::vector<std::optional<std::string>>(const TileKey& tile, const std::vector<project::Reference>& references)>& names);
    // The changed tiles' sources written (an emptied tile's deleted).
    bool save(std::string& error);

    // What save() would write, for the autosave ("scatter", by the tile), and
    // a tile of it as its file (editor/unsaved.hpp); a copy's tiles put back
    // as they were, not saved. Not while stroking().
    void unsaved_parts(std::vector<UnsavedPart>& out) const;
    [[nodiscard]] project::AutosaveStore::Make unsaved_files(const UnsavedPart& part, Until until);
    bool restore(const project::AutosaveCopy& copy, std::string& error);

    // A tile's placements for the game (World::set_tile_extras).
    void placements(std::int32_t tile_x, std::int32_t tile_z, std::vector<formats::WorldObjectPlacement>& out);

private:
    struct Tile;
    struct Stroke;
    struct Patch;

    Tile* find(const TileKey& key, bool make);
    void load(const TileKey& key, Tile& tile);
    void refresh_mask();
    void plant(const RoutePoint& from, const RoutePoint& to);
    void wipe(const RoutePoint& from, const RoutePoint& to);
    // An instance into a tile or out of it, the game told.
    void add(const TileKey& key, Tile& tile, const assets::ScatterInstance& instance);
    bool remove(const TileKey& key, Tile& tile, std::uint32_t id);
    void apply(const Patch& patch, bool undo);
    void send();
    // A tile the game shows as `from` made to show `to` (its scattered
    // placements: the built route's, or the tile's in memory).
    void retarget(const TileKey& key, const std::vector<formats::WorldObjectPlacement>& from,
                  const std::vector<formats::WorldObjectPlacement>& to);
    [[nodiscard]] std::optional<assets::ScatterInstance> seat(const ScatterBrush& brush, const RoutePoint& at) const;
    void list_sources();

    World* world_ = nullptr;
    std::shared_ptr<assets::RouteContent> content_;
    std::filesystem::path folder_; // the project's Scatter/
    Ground ground_;
    std::map<TileKey, std::unique_ptr<Tile>> tiles_;
    std::map<TileKey, std::size_t> sources_; // the project's sources not read yet: their rows
    bool sources_listed_ = false;
    std::unique_ptr<Stroke> stroke_;
    // The tile unsaved_files() is copying.
    std::optional<std::pair<std::uint64_t, assets::ScatterTile>> slow_copy_;
    std::uint64_t versions_ = 0;
    std::vector<PlacementChange> changes_;
    std::set<TileKey> unsettled_; // moved with the ground, not made again for the game yet
    int quiet_frames_ = 0;
    TrackMask mask_;
    bool mask_stale_ = true;
    bool mask_kept_ = false;
};

} // namespace openrts::editor
