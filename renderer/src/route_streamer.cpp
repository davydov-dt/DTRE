// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/route_streamer.hpp>

#include <openrts/core/load_budget.hpp>
#include <openrts/core/profile.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <exception>
#include <future>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/renderer/route_space.hpp>

#include "catenary_shape.hpp"
#include "structure_shape.hpp"
#include "dynamic_track_shape.hpp"
#include "forest_shape.hpp"
#include "transfer_shape.hpp"

namespace openrts::renderer {
namespace {

using TileKey = std::pair<std::int32_t, std::int32_t>;

constexpr std::size_t max_concurrent_model_tasks = 4;

template <typename T>
[[nodiscard]] bool is_ready(const std::future<T>& task) {
    using namespace std::chrono_literals;
    return task.valid() && task.wait_for(0ms) == std::future_status::ready;
}

struct TileLoadResult {
    std::vector<StreamedInstance> instances; // `shape`: 1 + its place in `shapes`
    std::vector<core::VirtualPath> shapes;   // each once, as they come
    std::string error;
};

} // namespace

struct RouteStreamer::Impl {
    struct TileState {
        bool desired{};
        bool loaded{};
        std::future<TileLoadResult> task;
        // Placed for the origin where they are listed (visible_instances()).
        std::vector<StreamedInstance> instances;
        std::vector<std::uint32_t> shapes; // the numbers of its instances' shapes, each once
        std::uint64_t revision{};          // another one each time its instances change
        // The editor's changes that came while the tile was being read
        // (apply): put on top of what was read when it is in.
        std::vector<StreamedChange> late;
    };

    std::shared_ptr<const core::Vfs> vfs;
    assets::ContentResolver resolver;
    core::VirtualPath route;
    std::string route_name;
    std::vector<core::VirtualPath> texture_directories;
    TextureVariant variant;
    formats::RoutePosition origin;
    int radius{};
    std::map<TileKey, core::VirtualPath> world_files;
    // The route's shared tiles (docs/editor.md, 2.4).
    std::shared_ptr<assets::RouteContent> content;
    std::map<TileKey, TileState> tiles;
    std::map<std::string, std::future<StreamedModelAsset>> model_tasks;
    std::set<std::string> requested_models;
    // StreamedInstance::shape by the path's key.
    std::unordered_map<std::string, std::uint32_t> shape_numbers;
    std::uint64_t tile_revisions = 0; // TileState::revision's last
    // The models handed out (take_ready_models) and, for those no loaded tile
    // around the camera places any more, since when (take_released_models).
    std::unordered_map<std::string, core::VirtualPath> held_models;
    // Models handed out as a Static's look: a TrackObj placing one later
    // has it loaded again with its track look (mark_track_shape).
    std::unordered_set<std::string> plain_models;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> unwanted_since;
    // Not started yet, kept in rank order (StreamedModelAsset::load_rank): on a
    // weak CPU each model waits for its textures' compression, one at a time,
    // and a single queue in the tiles' order left the rails and signal masts
    // around the camera behind the trees, cars and houses of the whole radius
    // (testers' FX held to two cores, 2026-12-15).
    struct Pending {
        core::VirtualPath path;
        int rank = 0;
    };
    std::deque<Pending> pending_models;
    std::unordered_map<std::string, int> pending_rank; // by key, of those in pending_models
    std::unordered_map<std::string, int> task_rank;    // by key, of those in model_tasks
    formats::RoutePosition camera{};                   // at the last update
    std::vector<StreamedModelAsset> ready_models;
    std::size_t task_limit = max_concurrent_model_tasks;
    // The tiles around the camera at the last update; changed: the models
    // queued for tiles left behind are dropped at the next poll.
    std::vector<TileKey> desired_tiles;
    bool prune_models = false;
    // visible_instances() cache and the tiles it was built from.
    mutable std::vector<StreamedInstance> visible;
    mutable std::vector<VisibleTile> visible_tiles;
    mutable bool visible_stale = true; // the tiles around the camera or their instances may be others than its
    mutable std::uint64_t visible_generation = 0;
    mutable std::uint64_t visible_revision = 0; // the generation's and the in-place changes' (visible_revision())

    explicit Impl(std::shared_ptr<const core::Vfs> shared) : vfs(shared), resolver(std::move(shared)) {}

    // The route's tiles (a built route's are scenes: their WORLD names).
    void index_world_files() {
        if (content) {
            world_files = content->world_tiles();
            return;
        }
        const auto world = route.resolve(std::string_view("WORLD"));
        if (!world) return;
        for (const auto& entry : vfs->list(*world)) {
            if (entry.directory) continue;
            if (const auto coordinate = formats::parse_world_file_name(entry.path.filename())) {
                world_files.emplace(*coordinate, entry.path);
            }
        }
    }

    // An object's instance (none: nothing drawn of it).
    [[nodiscard]] std::optional<StreamedInstance> instance_of(const core::VirtualPath& file, const std::int32_t tile_x, const std::int32_t tile_z,
                                                              const formats::WorldObjectPlacement& object) const {
        const assets::AssetContext context{.route_name = route_name};
        {
            std::optional<core::VirtualPath> source;
            if (object.kind == formats::WorldObjectKind::transfer) {
                // A ground texture: its own shape, built from the world file
                // and the terrain (transfer_shape.hpp).
                source = transfer_shape_path(file, object.uid);
            } else if (object.kind == formats::WorldObjectKind::forest) {
                // Trees RTS builds itself (forest_shape.hpp); an incomplete
                // forest is not drawn, as in RTS.
                if (object.forest_complete) source = forest_shape_path(file, object.uid);
            } else if (object.kind == formats::WorldObjectKind::dynamic_track) {
                // Track laid by its sections: RTS's piece of track bent along
                // them (dynamic_track_shape.hpp).
                source = dynamic_track_shape_path(file, object.uid);
            } else if (object.catenary) {
                // openRTS's own contact line: a model made of it
                // (catenary_shape.hpp).
                source = catenary_shape_path(file, object.uid);
            } else if (object.structure) {
                // openRTS's own road, platform or fence (structure_shape.hpp).
                source = structure_shape_path(file, object.uid);
            } else if (object.kind == formats::WorldObjectKind::car_spawner) {
                // Road traffic: no shape of its own; listed (an empty path)
                // for the viewer's RoadTraffic to find it.
                source = core::VirtualPath{};
            } else if (object.shape_file.empty() && !object.lights.empty()) {
                // A lamp alone (a scene's Light): no model, its light only.
                source = core::VirtualPath{};
            } else {
                const auto resolved = resolver.resolve_shape(object.shape_file, context);
                if (resolved.found()) source = *resolved.resolved_path;
                // A track or road section: RTS's track look (SNOW in winter).
                if (source && object.kind == formats::WorldObjectKind::track) mark_track_shape(*source);
            }
            if (!source) return std::nullopt;
            return StreamedInstance{
                .source_path = *source,
                .position = object.position,
                .transform = placement_transform(object, origin),
                .kind = object.kind,
                .world_tile_x = tile_x,
                .world_tile_z = tile_z,
                .uid = object.uid,
                .collide_flags = object.collide_flags,
                .static_flags = object.static_flags,
                .lights = object.lights.empty() ? nullptr : std::make_shared<const std::vector<formats::ShapeLight>>(object.lights),
                .structure = object.structure,
            };
        }
    }

    // Worker-thread job: read a world file and resolve the shapes it places.
    [[nodiscard]] TileLoadResult load_tile(const core::VirtualPath& file) const {
        TileLoadResult result;
        const auto shared_tile = content ? content->world_tile(file)
                                         : std::make_shared<const formats::WorldTile>(formats::load_world_tile(*vfs, file));
        const auto& tile = *shared_tile;
        if (!tile.ok()) {
            result.error = tile.error;
            return result;
        }
        std::unordered_map<std::string, std::uint32_t> numbers;
        for (const auto& object : tile.objects) {
            auto instance = instance_of(file, tile.tile_x, tile.tile_z, object);
            if (!instance) continue;
            if (!instance->source_path.empty()) {
                const auto [it, added] = numbers.try_emplace(instance->source_path.key(), static_cast<std::uint32_t>(result.shapes.size() + 1));
                if (added) result.shapes.push_back(instance->source_path);
                instance->shape = it->second;
            }
            result.instances.push_back(std::move(*instance));
        }
        return result;
    }

    [[nodiscard]] std::uint32_t shape_number(const core::VirtualPath& path) {
        if (path.empty()) return 0;
        return shape_numbers.try_emplace(path.key(), static_cast<std::uint32_t>(shape_numbers.size() + 1)).first->second;
    }

    // The shapes the loaded tiles around the camera place, by their numbers.
    // A tile still being read is not counted: its models are asked for (again)
    // when it is in.
    [[nodiscard]] std::vector<char> wanted_shapes() const {
        std::vector<char> wanted(shape_numbers.size() + 1, 0);
        for (const auto& [_, state] : tiles) {
            if (!state.desired || !state.loaded) continue;
            for (const auto shape : state.shapes) wanted[shape] = 1;
        }
        return wanted;
    }
    [[nodiscard]] bool wants(const std::vector<char>& wanted, const std::string& key) const {
        const auto it = shape_numbers.find(key);
        return it != shape_numbers.end() && wanted[it->second] != 0;
    }

    // Generated models of changed objects, to build again.
    std::vector<core::VirtualPath> rebuilt;
    std::vector<formats::RoutePosition> changed_structures;
    // The changes of tiles just read that came while they were being read (poll).
    std::vector<StreamedChange> late;
    std::uint64_t indexed_revision = 0;

    // The instance's translation relative to the current origin.
    void relocate(StreamedInstance& instance) const {
        constexpr double tile_size = formats::route_tile_size;
        const auto& p = instance.position;
        instance.transform[3] = glm::vec4{
            static_cast<float>((p.tile_x - origin.tile_x) * tile_size + p.x - origin.x),
            static_cast<float>(p.y - origin.y),
            static_cast<float>((p.tile_z - origin.tile_z) * tile_size + p.z - origin.z),
            1.0f,
        };
    }

    static constexpr int far_rank = 127;

    // The object's rank: what the driver needs first (the track, the signals'
    // masts, speed posts, crossings), then the rest; the nearer first.
    [[nodiscard]] int rank_of(const StreamedInstance& instance) const {
        constexpr double tile_size = formats::route_tile_size;
        const auto& p = instance.position;
        const double dx = (p.tile_x - camera.tile_x) * tile_size + p.x - camera.x;
        const double dz = (p.tile_z - camera.tile_z) * tile_size + p.z - camera.z;
        const int band = static_cast<int>((std::min)(std::sqrt(dx * dx + dz * dz) / 256.0, 63.0));
        using Kind = formats::WorldObjectKind;
        const bool needed = instance.kind == Kind::track || instance.kind == Kind::dynamic_track || instance.kind == Kind::signal
                            || instance.kind == Kind::speed_post || instance.kind == Kind::level_crossing;
        return (needed ? 0 : 64) + band;
    }

    void queue_model(const core::VirtualPath& shape, const int rank) {
        pending_rank[shape.key()] = rank;
        const auto at = std::find_if(pending_models.begin(), pending_models.end(), [&](const Pending& p) { return p.rank > rank; });
        pending_models.insert(at, Pending{.path = shape, .rank = rank});
    }

    void request_model(const core::VirtualPath& shape, const int rank = far_rank) {
        if (shape.empty()) return; // a car spawner
        auto key = shape.key();
        if (requested_models.insert(key).second) {
            queue_model(shape, rank);
            return;
        }
        // Asked again by a nearer or more needed object while it waits: up.
        if (const auto it = pending_rank.find(key); it != pending_rank.end() && rank < it->second) {
            std::erase_if(pending_models, [&](const Pending& p) { return p.rank == it->second && p.path.key() == key; });
            queue_model(shape, rank);
        }
    }

    void collect_loaded_tiles() {
        for (auto& [_, state] : tiles) {
            if (!is_ready(state.task)) continue;

            auto result = state.task.get();
            state.loaded = true;
            visible_stale = true;
            if (!state.late.empty()) {
                late.insert(late.end(), std::make_move_iterator(state.late.begin()), std::make_move_iterator(state.late.end()));
                state.late.clear();
            }
            if (!result.error.empty()) continue;

            state.instances = std::move(result.instances);
            state.revision = ++tile_revisions;
            // Each shape asked for once, by the instance that needs it first
            // (thousands of instances share some hundreds of shapes).
            state.shapes.clear();
            for (const auto& shape : result.shapes) state.shapes.push_back(shape_number(shape));
            struct Asked {
                std::size_t shape{};
                std::size_t by{};
                int rank = (std::numeric_limits<int>::max)();
                bool track = false;
            };
            std::vector<Asked> asked(result.shapes.size());
            for (std::size_t s = 0; s < asked.size(); ++s) asked[s].shape = s;
            for (std::size_t k = 0; k < state.instances.size(); ++k) {
                auto& instance = state.instances[k];
                if (instance.shape == 0) continue; // a car spawner, a lamp alone
                auto& ask = asked[instance.shape - 1];
                if (const int rank = rank_of(instance); rank < ask.rank) {
                    ask.rank = rank;
                    ask.by = k;
                }
                ask.track = ask.track || instance.kind == formats::WorldObjectKind::track;
                instance.shape = state.shapes[instance.shape - 1];
            }
            // In the instances' order: of those of one rank, the first placed first.
            std::sort(asked.begin(), asked.end(), [](const Asked& a, const Asked& b) { return a.by < b.by; });
            for (const auto& ask : asked) {
                const auto& shape = result.shapes[ask.shape];
                request_model(shape, ask.rank);
                if (ask.track && plain_models.erase(shape.key()) != 0) rebuilt.push_back(shape);
            }
        }
    }

    void collect_loaded_models() {
        for (auto it = model_tasks.begin(); it != model_tasks.end();) {
            if (!is_ready(it->second)) {
                ++it;
                continue;
            }

            auto asset = it->second.get();
            if (asset.ok() && is_track_shape(asset.source_path) && asset.model.description.alternative_texture != 1) {
                // Loaded as a Static's while a TrackObj placed it: again.
                queue_model(asset.source_path, asset.load_rank);
                task_rank.erase(it->first);
                it = model_tasks.erase(it);
                continue;
            }
            if (asset.ok()) {
                if (!is_track_shape(asset.source_path)) plain_models.insert(asset.source_path.key());
                held_models.emplace(asset.source_path.key(), asset.source_path);
                ready_models.push_back(std::move(asset));
            }
            task_rank.erase(it->first);
            it = model_tasks.erase(it);
        }
    }

    // Queued models (not started) that no tile around the camera places. A
    // tile still being read asks for its models when it is in.
    void drop_unwanted_models() {
        if (pending_models.empty()) return;
        const auto wanted = wanted_shapes();
        std::erase_if(pending_models, [&](const Pending& p) {
            auto key = p.path.key();
            if (wants(wanted, key)) return false;
            requested_models.erase(key);
            pending_rank.erase(key);
            return true;
        });
    }

    void start_model_tasks() {
        while (model_tasks.size() < task_limit && !pending_models.empty()) {
            auto [path, rank] = std::move(pending_models.front());
            pending_models.pop_front();
            auto key = path.key();
            pending_rank.erase(key);
            task_rank[key] = rank;
            auto task = std::async(std::launch::async, [vfs = vfs, path, rank, directories = texture_directories, variant = variant] {
                const core::LoadSlot load_slot; // the loading threads' budget
                auto asset = load_model_asset(*vfs, path, directories, nullptr, variant);
                asset.load_rank = rank;
                return asset;
            });
            model_tasks.emplace(std::move(key), std::move(task));
        }
    }

    void evict_unwanted_tiles() {
        std::erase_if(tiles, [](const auto& entry) {
            const auto& state = entry.second;
            return !state.desired && state.loaded && !state.task.valid();
        });
    }
};

void RouteStreamer::set_texture_variant(const TextureVariant& variant) { impl_->variant = variant; }

RouteStreamer::RouteStreamer(std::shared_ptr<const core::Vfs> vfs,
                             core::VirtualPath route,
                             const formats::RoutePosition origin,
                             const int radius)
    : impl_(std::make_unique<Impl>(std::move(vfs))) {
    impl_->route = std::move(route);
    impl_->route_name = std::string(impl_->route.filename());
    // Objects placed in a route take textures from the route first, including
    // global track shapes.
    if (auto textures = impl_->route.resolve(std::string_view("TEXTURES"))) {
        impl_->texture_directories.push_back(std::move(*textures));
    }
    impl_->origin = origin;
    impl_->radius = (std::max)(radius, 0);
    impl_->content = assets::RouteContent::open(*impl_->vfs, impl_->route);
    impl_->index_world_files();
}

RouteStreamer::~RouteStreamer() = default;
RouteStreamer::RouteStreamer(RouteStreamer&&) noexcept = default;
RouteStreamer& RouteStreamer::operator=(RouteStreamer&&) noexcept = default;

void RouteStreamer::set_origin(const formats::RoutePosition& origin) {
    impl_->origin = origin;
    for (auto& instance : impl_->visible) impl_->relocate(instance);
}

void RouteStreamer::set_task_limit(const std::size_t tasks) noexcept {
    impl_->task_limit = tasks;
}

void RouteStreamer::update(const formats::RoutePosition& camera) {
    OPENRTS_ZONE("route streaming");
    for (auto& [_, state] : impl_->tiles) state.desired = false;
    impl_->camera = camera;
    std::vector<TileKey> desired;

    for (int z = -impl_->radius; z <= impl_->radius; ++z) {
        for (int x = -impl_->radius; x <= impl_->radius; ++x) {
            const TileKey key{camera.tile_x + x, camera.tile_z + z};
            const auto file = impl_->world_files.find(key);
            if (file == impl_->world_files.end()) continue;

            auto [tile, inserted] = impl_->tiles.try_emplace(key);
            tile->second.desired = true;
            desired.push_back(key);
            if (inserted) {
                // A throw on the worker is the tile's error (its future's
                // get() would rethrow it on the main thread).
                tile->second.task = std::async(std::launch::async, [impl = impl_.get(), path = file->second] {
                    const core::LoadSlot load_slot; // the loading threads' budget
                    try {
                        return impl->load_tile(path);
                    } catch (const std::exception& e) {
                        TileLoadResult failed;
                        failed.error = std::string("exception: ") + e.what();
                        return failed;
                    } catch (...) {
                        TileLoadResult failed;
                        failed.error = "exception";
                        return failed;
                    }
                });
            }
        }
    }
    if (desired != impl_->desired_tiles) {
        impl_->desired_tiles = std::move(desired);
        impl_->prune_models = true;
        impl_->visible_stale = true;
    }
}

void RouteStreamer::apply(const std::span<const StreamedChange> changes) {
    auto& impl = *impl_;
    // Tiles the editor added: listed (read when around the camera).
    if (impl.content && impl.content->revision() != impl.indexed_revision) {
        impl.indexed_revision = impl.content->revision();
        impl.world_files.clear();
        impl.index_world_files();
    }
    const auto generated = [](const formats::WorldObjectPlacement& p) {
        return p.kind == formats::WorldObjectKind::transfer || p.kind == formats::WorldObjectKind::forest
               || p.kind == formats::WorldObjectKind::dynamic_track || p.catenary || p.structure;
    };
    // Many changes at once (the editor's scatter brush: a stroke undone is
    // thousands of a tile's instances): each tile's instances found by their
    // UiDs, those gone taken out together at the end, the visible list made
    // again. A few changes: as they come.
    struct Batch {
        std::vector<StreamedInstance>* instances = nullptr;
        std::unordered_map<std::uint32_t, std::size_t> at;
        std::vector<char> gone;
        bool any_gone = false;
    };
    std::map<TileKey, Batch> batches;
    std::set<Impl::TileState*> others; // the tiles whose instances came or went
    const bool many = changes.size() >= 64;
    for (const auto& change : changes) {
        const TileKey key{change.tile_x, change.tile_z};
        const auto state = impl.tiles.find(key);
        // Not read yet: it reads the live content.
        if (state == impl.tiles.end()) continue;
        // Being read: what it reads may be older than this change.
        if (!state->second.loaded) {
            state->second.late.push_back(change);
            continue;
        }
        auto& instances = state->second.instances;
        Batch* batch = nullptr;
        if (many) {
            batch = &batches[key];
            if (!batch->instances) {
                batch->instances = &instances;
                batch->at.reserve(instances.size());
                for (std::size_t i = 0; i < instances.size(); ++i) batch->at.emplace(instances[i].uid, i);
                batch->gone.assign(instances.size(), 0);
            }
        }
        auto had = instances.end();
        if (batch) {
            if (const auto found = batch->at.find(change.uid); found != batch->at.end()) had = instances.begin() + static_cast<std::ptrdiff_t>(found->second);
        } else {
            had = std::find_if(instances.begin(), instances.end(), [&](const StreamedInstance& i) { return i.uid == change.uid; });
        }
        const auto file = impl.world_files.find(key);
        std::optional<StreamedInstance> made;
        if (change.placement && file != impl.world_files.end()) made = impl.instance_of(file->second, key.first, key.second, *change.placement);
        if (made) {
            impl.relocate(*made);
            made->shape = impl.shape_number(made->source_path);
        }
        // (A road, a platform, a fence or a block only moved: its model stays.)
        const bool same_structure = made && made->structure && had != instances.end() && had->structure && had->source_path == made->source_path
                                    && (had->structure == made->structure || (had->structure->hash != 0 && had->structure->hash == made->structure->hash));
        if (change.placement && generated(*change.placement) && made && !same_structure) impl.rebuilt.push_back(made->source_path);
        if (had != instances.end() && had->structure) impl.changed_structures.push_back(had->position);
        if (made && made->structure) impl.changed_structures.push_back(made->position);
        if (had != instances.end() && made && had->source_path == made->source_path && had->kind == made->kind
            && had->static_flags == made->static_flags && had->collide_flags == made->collide_flags) {
            // Moved (or turned): where it stands, in the visible list too.
            *had = *made;
            if (batch) impl.visible_stale = true;
            state->second.revision = ++impl.tile_revisions; // listed anew, not taken from the last list
            if (!impl.visible_stale) {
                for (auto& v : impl.visible)
                    if (v.uid == change.uid && v.world_tile_x == key.first && v.world_tile_z == key.second) v = *made;
                for (auto& tile : impl.visible_tiles)
                    if (tile.tile_x == key.first && tile.tile_z == key.second) tile.revision = state->second.revision;
            }
            ++impl.visible_revision;
            continue;
        }
        if (had != instances.end()) {
            if (batch) {
                batch->gone[static_cast<std::size_t>(had - instances.begin())] = 1;
                batch->any_gone = true;
                batch->at.erase(change.uid);
            } else {
                instances.erase(had);
            }
        }
        if (made) {
            impl.request_model(made->source_path, 0); // the editor's change: shown at once
            if (batch) {
                batch->at[change.uid] = instances.size();
                batch->gone.push_back(0);
            }
            instances.push_back(std::move(*made));
        }
        others.insert(&state->second);
        impl.visible_stale = true;
    }
    for (auto& [_, batch] : batches) {
        if (!batch.any_gone) continue;
        auto& instances = *batch.instances;
        std::size_t kept = 0;
        for (std::size_t i = 0; i < instances.size(); ++i) {
            if (batch.gone[i]) continue;
            if (kept != i) instances[kept] = std::move(instances[i]);
            ++kept;
        }
        instances.erase(instances.begin() + static_cast<std::ptrdiff_t>(kept), instances.end());
    }
    // Once a tile, however many of its instances came and went.
    for (auto* state : others) {
        auto& shapes = state->shapes;
        shapes.clear();
        for (const auto& instance : state->instances)
            if (instance.shape != 0) shapes.push_back(instance.shape);
        std::sort(shapes.begin(), shapes.end());
        shapes.erase(std::unique(shapes.begin(), shapes.end()), shapes.end());
        state->revision = ++impl.tile_revisions;
    }
}

std::vector<core::VirtualPath> RouteStreamer::take_rebuilt_models() {
    return std::exchange(impl_->rebuilt, {});
}

std::vector<formats::RoutePosition> RouteStreamer::take_changed_structures() {
    return std::exchange(impl_->changed_structures, {});
}

void RouteStreamer::poll() {
    impl_->collect_loaded_tiles();
    if (!impl_->late.empty()) {
        const auto late = std::exchange(impl_->late, {});
        apply(late);
    }
    impl_->collect_loaded_models();
    if (impl_->prune_models) {
        impl_->drop_unwanted_models();
        impl_->prune_models = false;
    }
    impl_->start_model_tasks();
    impl_->evict_unwanted_tiles();
}

std::vector<StreamedModelAsset> RouteStreamer::take_ready_models() {
    return std::exchange(impl_->ready_models, {});
}

std::vector<core::VirtualPath> RouteStreamer::take_released_models(const std::chrono::steady_clock::duration linger, const std::size_t at_most) {
    auto& impl = *impl_;
    std::vector<core::VirtualPath> released;
    if (impl.held_models.empty()) return released;
    const auto wanted = impl.wanted_shapes();
    const auto now = std::chrono::steady_clock::now();
    for (auto it = impl.held_models.begin(); it != impl.held_models.end() && released.size() < at_most;) {
        if (impl.wants(wanted, it->first)) {
            impl.unwanted_since.erase(it->first);
            ++it;
            continue;
        }
        const auto [since, first] = impl.unwanted_since.try_emplace(it->first, now);
        if (first || now - since->second < linger) {
            ++it;
            continue;
        }
        impl.unwanted_since.erase(since);
        impl.requested_models.erase(it->first);
        released.push_back(std::move(it->second));
        it = impl.held_models.erase(it);
    }
    return released;
}

bool RouteStreamer::holds_model(const std::string& key) const {
    return impl_->held_models.contains(key) || impl_->requested_models.contains(key);
}

std::size_t RouteStreamer::held_models() const noexcept {
    return impl_->held_models.size();
}

const std::vector<StreamedInstance>& RouteStreamer::visible_instances() const {
    auto& impl = *impl_;
    if (!impl.visible_stale) return impl.visible;
    impl.visible_stale = false;
    std::vector<VisibleTile> tiles;
    std::size_t count = 0;
    for (const auto& [key, state] : impl.tiles) {
        if (!state.desired || !state.loaded) continue;
        tiles.push_back({.tile_x = key.first, .tile_z = key.second, .revision = state.revision, .first = count, .count = state.instances.size()});
        count += state.instances.size();
    }
    const auto same = [](const VisibleTile& a, const VisibleTile& b) { return a.same(b); };
    const bool first_list = impl.visible_generation == 0;
    if (!first_list && std::equal(tiles.begin(), tiles.end(), impl.visible_tiles.begin(), impl.visible_tiles.end(), same)) return impl.visible;
    // A tile listed before and not changed since goes over as it is; each
    // instance copied is some allocations (its path's texts).
    std::vector<StreamedInstance> visible;
    visible.reserve(count);
    for (const auto& tile : tiles) {
        const auto had = std::find_if(impl.visible_tiles.begin(), impl.visible_tiles.end(), [&](const auto& each) { return each.same(tile); });
        if (had != impl.visible_tiles.end()) {
            const auto from = impl.visible.begin() + static_cast<std::ptrdiff_t>(had->first);
            visible.insert(visible.end(), std::make_move_iterator(from), std::make_move_iterator(from + static_cast<std::ptrdiff_t>(had->count)));
            continue;
        }
        for (const auto& instance : impl.tiles.at({tile.tile_x, tile.tile_z}).instances) {
            visible.push_back(instance);
            impl.relocate(visible.back());
        }
    }
    impl.visible = std::move(visible);
    impl.visible_tiles = std::move(tiles);
    ++impl.visible_generation;
    ++impl.visible_revision;
    return impl.visible;
}

std::span<const VisibleTile> RouteStreamer::visible_tiles() const noexcept {
    return impl_->visible_tiles;
}

std::uint64_t RouteStreamer::visible_generation() const noexcept {
    return impl_->visible_generation;
}

std::uint64_t RouteStreamer::visible_revision() const noexcept {
    return impl_->visible_revision;
}

std::uint32_t RouteStreamer::shape_count() const noexcept {
    return static_cast<std::uint32_t>(impl_->shape_numbers.size());
}

RouteStreamerStats RouteStreamer::stats() const {
    RouteStreamerStats result;
    result.pending_model_assets = impl_->model_tasks.size() + impl_->pending_models.size();
    result.ready_model_assets = impl_->ready_models.size();
    for (const auto& each : impl_->pending_models) {
        if (each.rank >= first_scenery_rank) break; // in rank order
        ++result.needed_model_assets;
    }
    for (const auto& [_, rank] : impl_->task_rank) result.needed_model_assets += rank < first_scenery_rank ? 1 : 0;
    for (const auto& asset : impl_->ready_models) result.needed_model_assets += asset.load_rank < first_scenery_rank ? 1 : 0;
    for (const auto& [_, state] : impl_->tiles) {
        if (state.desired) ++result.requested_tiles;
        if (state.loaded) ++result.loaded_tiles;
        if (state.desired && !state.loaded) ++result.waiting_tiles;
        if (state.desired && state.loaded) result.visible_instances += state.instances.size();
    }
    return result;
}

const std::vector<core::VirtualPath>& RouteStreamer::texture_directories() const noexcept {
    return impl_->texture_directories;
}

} // namespace openrts::renderer
