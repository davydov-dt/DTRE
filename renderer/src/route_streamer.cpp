#include <openrts/renderer/route_streamer.hpp>

#include <openrts/core/load_budget.hpp>
#include <openrts/core/profile.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <exception>
#include <future>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/renderer/route_space.hpp>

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
    std::vector<StreamedInstance> instances;
    std::string error;
};

} // namespace

struct RouteStreamer::Impl {
    struct TileState {
        bool desired{};
        bool loaded{};
        std::future<TileLoadResult> task;
        std::vector<StreamedInstance> instances;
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
    mutable std::vector<TileKey> visible_tiles;
    mutable bool visible_stale = true;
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
            } else if (object.kind == formats::WorldObjectKind::car_spawner) {
                // Road traffic: no shape of its own; listed (an empty path)
                // for the viewer's RoadTraffic to find it.
                source = core::VirtualPath{};
            } else if (object.shape_file.empty() && !object.lights.empty()) {
                // A lamp alone (a scene's Light): no model, its light only.
                source = core::VirtualPath{};
            } else {
                const auto resolved = resolver.resolve(assets::AssetKind::shape, object.shape_file.generic_string(), context);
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
        for (const auto& object : tile.objects)
            if (auto instance = instance_of(file, tile.tile_x, tile.tile_z, object)) result.instances.push_back(std::move(*instance));
        return result;
    }

    // Generated models of changed objects, to build again.
    std::vector<core::VirtualPath> rebuilt;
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

            const auto result = state.task.get();
            state.loaded = true;
            if (!result.error.empty()) continue;

            state.instances = result.instances;
            // The tile may have been read before an origin change.
            for (auto& instance : state.instances) relocate(instance);
            visible_stale = true;
            for (const auto& instance : state.instances) {
                request_model(instance.source_path, rank_of(instance));
                if (instance.kind == formats::WorldObjectKind::track && plain_models.erase(instance.source_path.key()) != 0) {
                    rebuilt.push_back(instance.source_path);
                }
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
        std::unordered_set<std::string> wanted;
        for (const auto& [_, state] : tiles) {
            if (!state.desired || !state.loaded) continue;
            for (const auto& instance : state.instances) {
                if (!instance.source_path.empty()) wanted.insert(instance.source_path.key());
            }
        }
        std::erase_if(pending_models, [&](const Pending& p) {
            auto key = p.path.key();
            if (wanted.contains(key)) return false;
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
    for (auto& [_, state] : impl_->tiles) {
        for (auto& instance : state.instances) impl_->relocate(instance);
    }
    impl_->visible_stale = true;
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
    const auto generated = [](const formats::WorldObjectKind kind) {
        return kind == formats::WorldObjectKind::transfer || kind == formats::WorldObjectKind::forest
               || kind == formats::WorldObjectKind::dynamic_track;
    };
    for (const auto& change : changes) {
        const TileKey key{change.tile_x, change.tile_z};
        const auto state = impl.tiles.find(key);
        // Not read yet (or being read): it reads the live content.
        if (state == impl.tiles.end() || !state->second.loaded) continue;
        auto& instances = state->second.instances;
        const auto had = std::find_if(instances.begin(), instances.end(), [&](const StreamedInstance& i) { return i.uid == change.uid; });
        const auto file = impl.world_files.find(key);
        std::optional<StreamedInstance> made;
        if (change.placement && file != impl.world_files.end()) made = impl.instance_of(file->second, key.first, key.second, *change.placement);
        if (made) impl.relocate(*made);
        if (change.placement && generated(change.placement->kind) && made) impl.rebuilt.push_back(made->source_path);
        if (had != instances.end() && made && had->source_path == made->source_path && had->kind == made->kind
            && had->static_flags == made->static_flags && had->collide_flags == made->collide_flags) {
            // Moved (or turned): where it stands, in the visible list too.
            *had = *made;
            if (!impl.visible_stale)
                for (auto& v : impl.visible)
                    if (v.uid == change.uid && v.world_tile_x == key.first && v.world_tile_z == key.second) v = *made;
            ++impl.visible_revision;
            continue;
        }
        if (had != instances.end()) instances.erase(had);
        if (made) {
            impl.request_model(made->source_path, 0); // the editor's change: shown at once
            instances.push_back(std::move(*made));
        }
        impl.visible_stale = true;
    }
}

std::vector<core::VirtualPath> RouteStreamer::take_rebuilt_models() {
    return std::exchange(impl_->rebuilt, {});
}

void RouteStreamer::poll() {
    impl_->collect_loaded_tiles();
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

std::vector<core::VirtualPath> RouteStreamer::take_released_models(const std::chrono::steady_clock::duration linger) {
    auto& impl = *impl_;
    std::vector<core::VirtualPath> released;
    if (impl.held_models.empty()) return released;
    std::unordered_set<std::string> wanted;
    for (const auto& [_, state] : impl.tiles) {
        // A tile still being read keeps nothing: its models are asked for
        // again when it is in, if they were let go meanwhile.
        if (!state.desired || !state.loaded) continue;
        for (const auto& instance : state.instances)
            if (!instance.source_path.empty()) wanted.insert(instance.source_path.key());
    }
    const auto now = std::chrono::steady_clock::now();
    for (auto it = impl.held_models.begin(); it != impl.held_models.end();) {
        if (wanted.contains(it->first)) {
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
    std::vector<TileKey> tiles;
    for (const auto& [key, state] : impl.tiles) {
        if (state.desired && state.loaded) tiles.push_back(key);
    }
    if (impl.visible_stale || tiles != impl.visible_tiles) {
        impl.visible.clear();
        for (const auto& key : tiles) {
            const auto& instances = impl.tiles.at(key).instances;
            impl.visible.insert(impl.visible.end(), instances.begin(), instances.end());
        }
        impl.visible_tiles = std::move(tiles);
        impl.visible_stale = false;
        ++impl.visible_generation;
        ++impl.visible_revision;
    }
    return impl.visible;
}

std::uint64_t RouteStreamer::visible_generation() const noexcept {
    return impl_->visible_generation;
}

std::uint64_t RouteStreamer::visible_revision() const noexcept {
    return impl_->visible_revision;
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
