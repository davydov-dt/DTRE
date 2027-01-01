// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_renderer.hpp>

namespace openrts::renderer {

struct StreamedInstance {
    core::VirtualPath source_path;
    formats::RoutePosition position;
    ModelTransform transform{1.0f};
    // World object identity (world file tile + UiD), e.g. to find the TDB
    // junction a switch shape belongs to.
    formats::WorldObjectKind kind = formats::WorldObjectKind::static_object;
    std::int32_t world_tile_x{};
    std::int32_t world_tile_z{};
    std::uint32_t uid{};
    std::uint32_t collide_flags{}; // WorldObjectPlacement::collide_flags
    std::uint32_t static_flags{};  // WorldObjectPlacement::static_flags (its RTS draw pass)
    // The object's own lamps (WorldObjectPlacement::lights: a scene's Light
    // components), in its space; none for most. A lamp alone has no model
    // (an empty source_path).
    std::shared_ptr<const std::vector<formats::ShapeLight>> lights;
    // openRTS's own road, platform or fence (WorldObjectPlacement::structure):
    // the ground it covers is wanted too. None for most.
    std::shared_ptr<const formats::StructureShape> structure;
    // Its source_path's number among the streamer's (1 .. shape_count(); 0:
    // an empty path). The instances of a shape share it: what is found by
    // the path is found once a shape, not once an instance.
    std::uint32_t shape{};
};

// A world object the editor changed (docs/editor.md, 3.1), by the tile of
// its world file and its UiD: added or changed (`placement`), or removed
// (none).
struct StreamedChange {
    std::int32_t tile_x{};
    std::int32_t tile_z{};
    std::uint32_t uid{};
    std::optional<formats::WorldObjectPlacement> placement;
};

// A tile's instances in RouteStreamer::visible_instances().
struct VisibleTile {
    std::int32_t tile_x{};
    std::int32_t tile_z{};
    // Another one with every change of them (the tile read, an editor's
    // change), never one there was before.
    std::uint64_t revision{};
    std::size_t first{}; // where they begin in the list
    std::size_t count{};
    // The same instances, though maybe elsewhere in the list.
    [[nodiscard]] bool same(const VisibleTile& other) const noexcept {
        return tile_x == other.tile_x && tile_z == other.tile_z && revision == other.revision;
    }
};

struct RouteStreamerStats {
    std::size_t requested_tiles{};
    std::size_t loaded_tiles{};
    std::size_t waiting_tiles{}; // wanted around the camera, not read yet
    std::size_t pending_model_assets{};
    std::size_t ready_model_assets{};
    // Of those (pending and ready) the ones needed to drive (load_rank below
    // first_scenery_rank): the loaders take the loading's slots only for them.
    std::size_t needed_model_assets{};
    std::size_t visible_instances{};
};

// Streams the world tiles of a route (`ROUTES/<name>` in the content VFS)
// around the camera and loads the models they place on worker threads.
class RouteStreamer {
public:
    RouteStreamer(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, formats::RoutePosition origin,
                  int radius = 1);
    ~RouteStreamer();
    RouteStreamer(const RouteStreamer&) = delete;
    RouteStreamer& operator=(const RouteStreamer&) = delete;
    RouteStreamer(RouteStreamer&&) noexcept;
    RouteStreamer& operator=(RouteStreamer&&) noexcept;

    // Schedules missing tiles in a square around camera. This call is cheap and
    // never waits for file parsing or ACE decoding.
    void update(const formats::RoutePosition& camera);
    // Moves the scene origin: every instance's translation is computed again
    // from its route position (double precision), so float positions stay
    // precise near the camera on long routes. The instances stay where they
    // are in visible_instances(): visible_generation() stays too.
    void set_origin(const formats::RoutePosition& origin);
    // Collects completed worker jobs and schedules model/texture jobs. Models
    // asked for by tiles no longer around the camera and not started yet are
    // dropped (asked for again if such a tile comes back).
    void poll();
    // Model jobs at once (4 by default: the frame stays smooth while a tile
    // fills in; more behind a loading screen; 0: none started, those running
    // finish).
    void set_task_limit(std::size_t tasks) noexcept;
    [[nodiscard]] std::vector<StreamedModelAsset> take_ready_models();
    // The models handed out by take_ready_models() that no loaded tile around
    // the camera has placed for `linger` (the camera going back and forth
    // over a tile's edge does not load them again and again): forgotten here,
    // asked for again if a tile that places them comes back. The caller lets
    // them go (ModelLibrary::remove) unless something else uses them.
    // `at_most` a call, the rest with the next ones.
    [[nodiscard]] std::vector<core::VirtualPath> take_released_models(std::chrono::steady_clock::duration linger, std::size_t at_most = SIZE_MAX);
    // Whether the route keeps the model `key` (core::VirtualPath::key()):
    // handed out or on its way, and not let go.
    [[nodiscard]] bool holds_model(const std::string& key) const;
    // The models handed out and not let go.
    [[nodiscard]] std::size_t held_models() const noexcept;
    // Instances of the loaded tiles around the camera. The list is rebuilt
    // only when that set of tiles changes; the reference stays valid until
    // the next update() or poll().
    [[nodiscard]] const std::vector<StreamedInstance>& visible_instances() const;
    // The tiles that list was built of, one after another.
    [[nodiscard]] std::span<const VisibleTile> visible_tiles() const noexcept;
    // Grows each time visible_instances() is built again (another set of tiles).
    [[nodiscard]] std::uint64_t visible_generation() const noexcept;
    // Grows with the generation and with each editor's change made in place
    // (a move: the instance replaced where it stands, its own lights too):
    // lists of the visible instances by what they hold are built again.
    [[nodiscard]] std::uint64_t visible_revision() const noexcept;
    // The shapes placed by the tiles read so far (StreamedInstance::shape).
    [[nodiscard]] std::uint32_t shape_count() const noexcept;
    [[nodiscard]] RouteStreamerStats stats() const;
    // The editor's changes to the loaded tiles (a tile read later reads the
    // route's live content, RouteContent::set_live_tile). A move alone moves
    // the instance where it stands: visible_generation() stays.
    void apply(std::span<const StreamedChange> changes);
    // The models built of a changed object (a forest, a transfer, a
    // dynamic track): the caller builds them again (ModelLibrary).
    [[nodiscard]] std::vector<core::VirtualPath> take_rebuilt_models();
    // Where the changes put or took away a piece of a road, a platform or a
    // fence (StreamedInstance::structure): the forests there keep off it.
    [[nodiscard]] std::vector<formats::RoutePosition> take_changed_structures();
    // Night, season and weather for the models it loads from now on
    // (ESD_Alternative_Texture; ModelLibrary::set_texture_variant reloads the rest).
    void set_texture_variant(const TextureVariant& variant);
    // Folders searched first for model textures (the route's TEXTURES).
    [[nodiscard]] const std::vector<core::VirtualPath>& texture_directories() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
