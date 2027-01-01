// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A route's content as the game and the server read it (docs/editor.md,
// 2.4): its description (.trk), its world tiles (WORLD/w-*.w), its track
// database, and for a route built from an openRTS project its manifest
// (route.orc) and the build's hash. One object per route and VFS, shared
// by every reader (RouteContent::open hands out the same one while it
// lives): a world tile read once serves the streamer, the dynamic track,
// forests and transfers, signals, crossings, speed posts, cargo and road
// traffic. Thread safe.
//
// A route converted and built (2.5) has its tiles as built scenes,
// Scenes/tiles/<x>_<z>.scene.json5.orc: they are listed under their WORLD
// names and read through the bridge (world_scene.hpp), the readers do not
// see the difference. The .trk is made of the route scene.
//
// A built route with a track scene (Scenes/track.scene.json5.orc,
// docs/editor.md stage 4, part 6): its track objects are placed into every
// tile read (track/placements.hpp, the same places the editor and the
// built TDB give them), the tile's own copies of the world objects they
// stand for left out. Its TDB and tsection.dat are the build's.
//
// A built route's scattered instances (Scatter/<x>_<z>.scatter.json5.orc,
// scatter.hpp: what the editor's scatter brush planted) are added to their
// tiles' placements as static objects; a tile with nothing else is listed.

#include <openrts/core/hash.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/track_database.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <set>
#include <utility>
#include <vector>

namespace openrts::assets {

// The manifest of a route built from a project (route.orc at its root).
struct RouteManifestInfo {
    std::string id, name, version;
    std::uint32_t build = 0;
    core::Hash128 hash{};
    bool trains = false; // it carries its project's trains (mount_route_trains)
};
// Nullopt: not a built route (or a manifest of another version, `error`).
[[nodiscard]] std::optional<RouteManifestInfo> read_route_manifest(const core::Vfs& vfs, const core::VirtualPath& route,
                                                                   std::string* error = nullptr);

// The trains a built route carries: its project's consists and its cars'
// data (Trains/ of the project, ROUTES/<id>/Trains here), laid out as the
// game's TRAINS. On this route they are the game's: shown under TRAINS over
// its own files and the mods' (a path mount), so that every reader (the
// consists' lists, a car's companion) finds them; another route has the cars
// as they were. The game and the server ask for it once their route is known.
struct RouteTrains {
    std::size_t mount = 0; // the path mount's id (Vfs::unmount); 0: the route carries none
    std::size_t consists = 0;
    std::size_t cars = 0; // with data of the project's
};
RouteTrains mount_route_trains(core::Vfs& vfs, const core::VirtualPath& route);
// The consists it carries, where they lie in the route (mounted or not),
// by name: formats::load_consist takes such a path too.
[[nodiscard]] std::vector<core::VirtualPath> route_consists(const core::Vfs& vfs, const core::VirtualPath& route);

class RouteContent {
public:
    // live: a built route the editor works on (set_live).
    enum class Kind : std::uint8_t { msts, openrts, live };
    using TileKey = std::pair<std::int32_t, std::int32_t>;

    // The route's shared content: the same object while one lives for this
    // VFS and route. `vfs` must outlive it.
    [[nodiscard]] static std::shared_ptr<RouteContent> open(const core::Vfs& vfs, const core::VirtualPath& route);
    // The route a WORLD file belongs to (ROUTES/<name>/WORLD/w-...w):
    // the shared content of ROUTES/<name>.
    [[nodiscard]] static std::shared_ptr<RouteContent> for_world_file(const core::Vfs& vfs, const core::VirtualPath& file);

    ~RouteContent();
    RouteContent(const RouteContent&) = delete;
    RouteContent& operator=(const RouteContent&) = delete;

    [[nodiscard]] const core::VirtualPath& route() const noexcept;
    [[nodiscard]] Kind kind() const;
    [[nodiscard]] const std::optional<RouteManifestInfo>& manifest() const;
    // The build's hash for a built route; for an MSTS route nothing (the
    // multiplayer check compares it when both have one).
    [[nodiscard]] std::optional<core::Hash128> content_hash() const;

    [[nodiscard]] std::shared_ptr<const formats::RouteDefinition> definition() const;
    // The world tiles there are, and their files.
    [[nodiscard]] std::map<TileKey, core::VirtualPath> world_tiles() const;
    [[nodiscard]] std::optional<core::VirtualPath> world_tile_file(std::int32_t tile_x, std::int32_t tile_z) const;
    // A tile, read once and kept (the last ones used; read again when its
    // file changed). Nullptr when the route has no such tile; a tile that
    // did not parse comes back with its error.
    [[nodiscard]] std::shared_ptr<const formats::WorldTile> world_tile(std::int32_t tile_x, std::int32_t tile_z) const;
    [[nodiscard]] std::shared_ptr<const formats::WorldTile> world_tile(const core::VirtualPath& file) const;
    // A world file's tile for a worker's job (crossings, speed posts, road
    // traffic, cargo): a copy, a throw while it reads its error.
    [[nodiscard]] static formats::WorldTile world_tile_copy(const core::Vfs& vfs, const core::VirtualPath& file);
    // A tile read and not kept (a walk over the whole route: the signals,
    // the server), from its built scene on a built route.
    [[nodiscard]] formats::WorldTile read_world_tile(const core::VirtualPath& file) const;
    [[nodiscard]] formats::TrackDatabase track_database() const;
    // A built route's track objects placed in a tile (above; none on a
    // route without a track scene).
    [[nodiscard]] std::vector<formats::WorldObjectPlacement> track_placements(std::int32_t tile_x, std::int32_t tile_z) const;
    // The tiles whose blocks the build made into models (project/block_models.hpp).
    [[nodiscard]] std::set<TileKey> block_tiles() const;

    // The editor's live world (docs/editor.md, 3.1): while it works on this
    // route's project, a tile set here is what every reader gets instead of
    // its file (a tile the route did not have is listed too), till
    // clear_live(). The readers that keep tiles read one again when
    // revision() grew.
    void set_live(bool on);
    void set_live_tile(std::int32_t tile_x, std::int32_t tile_z, std::shared_ptr<const formats::WorldTile> tile);
    // The shape of an object the game was told of before its tile is set (in
    // the middle of a step of the editor's: something put, dragged), for the
    // loader; null: none. Till the tile is set.
    void set_live_structure(std::int32_t tile_x, std::int32_t tile_z, std::uint32_t uid, std::shared_ptr<const formats::StructureShape> shape);
    [[nodiscard]] std::shared_ptr<const formats::StructureShape> live_structure(const core::VirtualPath& world_file, std::uint32_t uid) const;
    void clear_live();
    [[nodiscard]] bool live() const;
    [[nodiscard]] std::uint64_t revision() const;

    // How many tiles were read and how many came from the cache.
    struct Stats {
        std::uint64_t read = 0, cached = 0;
    };
    [[nodiscard]] Stats stats() const;

    // Tiles kept (the least recently used go first).
    static constexpr std::size_t tiles_kept = 192;

private:
    RouteContent(const core::Vfs& vfs, core::VirtualPath route);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The LevelCr objects of a route's world, from the tiles its track database has crossing items on alone:
// for the dispatchers' diagrams (signalling/route_crossings.hpp) where nobody walks the whole world.
[[nodiscard]] std::vector<formats::WorldObjectPlacement> level_crossing_objects(const core::Vfs& vfs, const core::VirtualPath& route,
                                                                                const formats::TrackDatabase& tdb);
// The Signal objects of these tiles ({x, z}): for the signals a map's signalling.json5 names (signalling_file.hpp).
[[nodiscard]] std::vector<formats::WorldObjectPlacement> signal_objects(const core::Vfs& vfs, const core::VirtualPath& route,
                                                                        const std::set<std::pair<std::int32_t, std::int32_t>>& tiles);

// A world file's name, w-012345+014567.w (MSTS: x then z, signed, 6 digits).
[[nodiscard]] std::string world_file_name(std::int32_t tile_x, std::int32_t tile_z);

} // namespace openrts::assets
