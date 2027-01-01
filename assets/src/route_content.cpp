// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/route_content.hpp>
#include <openrts/core/guarded_job.hpp>

#include <openrts/assets/container.hpp>
#include <openrts/assets/scatter.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/library.hpp>
#include <openrts/track/placements.hpp>

#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <list>
#include <mutex>
#include <set>

namespace openrts::assets {

namespace {

std::string lower(std::string s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::optional<core::Hash128> parse_hex(const std::string& text) {
    if (text.size() != 32) return std::nullopt;
    core::Hash128 h{};
    try {
        h[1] = std::stoull(text.substr(0, 16), nullptr, 16);
        h[0] = std::stoull(text.substr(16), nullptr, 16);
    } catch (...) {
        return std::nullopt;
    }
    return h;
}

// What a file was when read: the same again means the same bytes.
struct FileStamp {
    std::size_t source = 0;
    std::uint64_t size = 0;
    std::filesystem::file_time_type written{};
    bool operator==(const FileStamp&) const = default;
};

FileStamp stamp(const core::Vfs& vfs, const core::VirtualPath& file) {
    FileStamp s;
    if (const auto origin = vfs.origin(file)) {
        s.source = origin->source_id;
        s.size = origin->size;
        std::error_code ec;
        s.written = std::filesystem::last_write_time(origin->location, ec);
    }
    return s;
}

// The shared objects, by VFS and route.
std::mutex registry_mutex;
std::map<std::pair<const core::Vfs*, std::string>, std::weak_ptr<RouteContent>>& registry() {
    static std::map<std::pair<const core::Vfs*, std::string>, std::weak_ptr<RouteContent>> map;
    return map;
}

// A built tile scene as the placements the game reads.
formats::WorldTile load_tile_scene(const core::Vfs& vfs, const core::VirtualPath& file, const std::pair<std::int32_t, std::int32_t> key) {
    formats::WorldTile tile;
    tile.tile_x = key.first;
    tile.tile_z = key.second;
    std::string error;
    const auto bytes = vfs.read(file, &error);
    if (!bytes) {
        tile.error = file.str() + ": " + error;
        return tile;
    }
    const auto c = read_container(*bytes, error);
    if (!c) {
        tile.error = file.str() + ": " + error;
        return tile;
    }
    const auto* section = c->type == AssetType::scene ? c->find(fourcc("SCEN")) : nullptr;
    if (!section) {
        tile.error = file.str() + ": not a built scene";
        return tile;
    }
    const auto loaded = scene::load_built_scene(
        std::span(reinterpret_cast<const std::uint8_t*>(section->bytes.data()), section->bytes.size()), world_registry());
    if (!loaded.ok()) {
        tile.error = file.str() + ": " + loaded.error;
        return tile;
    }
    return scene_to_world_tile(*loaded.scene, key.first, key.second);
}

// A built tile's scattered instances (scatter.hpp) added to its placements;
// a file that does not read adds none.
void add_scatter(const core::Vfs& vfs, const core::VirtualPath& file, formats::WorldTile& tile) {
    const auto bytes = vfs.read(file);
    if (!bytes) return;
    const auto scatter = read_built_scatter_tile(*bytes);
    if (scatter.ok()) add_scatter_placements(scatter, tile.objects);
}

} // namespace

std::string world_file_name(const std::int32_t tile_x, const std::int32_t tile_z) {
    char name[32];
    std::snprintf(name, sizeof name, "w%+07d%+07d.w", tile_x, tile_z);
    return name;
}

std::optional<RouteManifestInfo> read_route_manifest(const core::Vfs& vfs, const core::VirtualPath& route, std::string* error) {
    const auto file = route.resolve(std::string_view("route.orc"));
    if (!file || !vfs.exists(*file)) return std::nullopt;
    std::string e;
    const auto bytes = vfs.read(*file, &e);
    const auto fail = [&](std::string why) -> std::optional<RouteManifestInfo> {
        if (error) *error = file->str() + ": " + why;
        return std::nullopt;
    };
    if (!bytes) return fail(e);
    const auto c = read_container(*bytes, e);
    if (!c) return fail(e);
    if (c->type != AssetType::route_manifest) return fail("not a route manifest");
    const auto* section = c->find(fourcc("MANF"));
    if (!section) return fail("no MANF section");
    const auto parsed = core::json5::parse(section->bytes);
    if (!parsed.ok() || !parsed.value->is_object()) return fail("its text: " + parsed.error);
    const auto& v = *parsed.value;
    const auto text = [&](const char* key) {
        const auto* x = v.find(key);
        return x && x->is_string() ? x->string : std::string{};
    };
    RouteManifestInfo m;
    m.id = text("id");
    m.name = text("name");
    m.version = text("version");
    if (const auto* b = v.find("build"); b && b->is_number()) m.build = static_cast<std::uint32_t>(b->number);
    const auto hash = parse_hex(text("hash"));
    if (!hash) return fail("no build hash");
    m.hash = *hash;
    if (const auto* t = v.find("trains")) m.trains = t->is_boolean() && t->boolean;
    return m;
}

namespace {

std::optional<core::VirtualPath> trains_folder(const core::Vfs& vfs, const core::VirtualPath& route) {
    const auto manifest = read_route_manifest(vfs, route);
    if (!manifest || !manifest->trains) return std::nullopt;
    return route.resolve(std::string_view("Trains"));
}

// The files under `folder` with one of these ends (folded).
std::vector<core::VirtualPath> files_with(const core::Vfs& vfs, const std::optional<core::VirtualPath>& folder, const std::initializer_list<std::string_view> ends) {
    std::vector<core::VirtualPath> out, left;
    if (folder) left.push_back(*folder);
    while (!left.empty()) {
        const auto here = std::move(left.back());
        left.pop_back();
        for (const auto& entry : vfs.list(here)) {
            if (entry.directory) left.push_back(entry.path);
            else if (std::any_of(ends.begin(), ends.end(), [&](const std::string_view end) { return entry.path.key().ends_with(end); })) out.push_back(entry.path);
        }
    }
    return out;
}

} // namespace

std::vector<core::VirtualPath> route_consists(const core::Vfs& vfs, const core::VirtualPath& route) {
    const auto trains = trains_folder(vfs, route);
    if (!trains) return {};
    auto out = files_with(vfs, trains->resolve(std::string_view("CONSISTS_RTS")), {".con"});
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return core::fold_case(a.filename()) < core::fold_case(b.filename()); });
    return out;
}

RouteTrains mount_route_trains(core::Vfs& vfs, const core::VirtualPath& route) {
    RouteTrains out;
    const auto trains = trains_folder(vfs, route);
    const auto game = core::VirtualPath::parse("TRAINS");
    if (!trains || !game || !vfs.is_directory(*trains)) return out;
    out.consists = route_consists(vfs, route).size();
    out.cars = files_with(vfs, trains->resolve(std::string_view("TRAINSET")), {".wag.openrts", ".eng.openrts"}).size();
    out.mount = vfs.mount_path(*trains, *game, true);
    vfs.build_index();
    return out;
}

struct RouteContent::Impl {
    const core::Vfs* vfs = nullptr;
    core::VirtualPath route;

    mutable std::mutex mutex;
    mutable std::condition_variable loaded;
    mutable bool scanned = false;
    mutable std::uint64_t scanned_generation = 0;
    mutable std::optional<RouteManifestInfo> manifest;
    mutable std::shared_ptr<const formats::RouteDefinition> definition;
    mutable FileStamp definition_stamp;
    mutable std::map<TileKey, core::VirtualPath> files;
    // A built route's tiles as built scenes (Scenes/tiles/<x>_<z>.scene.json5.orc):
    // `files` then names WORLD/w-...w for the readers, none of which is there.
    mutable std::map<TileKey, core::VirtualPath> scenes;
    // A built route's scattered instances (Scatter/<x>_<z>.scatter.json5.orc,
    // scatter.hpp): added to their tiles' placements.
    mutable std::map<TileKey, core::VirtualPath> scatter;

    struct Kept {
        std::shared_ptr<const formats::WorldTile> tile;
        FileStamp stamp;
        std::list<TileKey>::iterator use;
        FileStamp scatter; // its scatter file's
    };
    mutable std::map<TileKey, Kept> tiles;
    mutable std::list<TileKey> uses; // the latest first
    mutable std::set<TileKey> reading;
    mutable Stats stats;
    // A built route's track scene placed (refresh_track).
    struct Track {
        bool checked = false;
        FileStamp stamp;
        std::map<TileKey, std::vector<formats::WorldObjectPlacement>> tiles;
        std::set<std::tuple<std::int32_t, std::int32_t, std::uint32_t>> replaced;
    };
    mutable Track track;
    // The track scene read again when its file changed (the tiles kept
    // then made again); true when it did.
    bool refresh_track() const {
        const auto file = route.resolve(std::string_view("Scenes/track.scene.json5.orc"));
        const bool there = file && vfs->exists(*file);
        const auto now = there ? stamp(*vfs, *file) : FileStamp{};
        if (track.checked && now == track.stamp) return false;
        const bool had = !track.tiles.empty() || !track.replaced.empty();
        track = {};
        track.checked = true;
        track.stamp = now;
        if (!there) return had;
        std::string error;
        const auto bytes = vfs->read(*file, &error);
        const auto c = bytes ? read_container(*bytes, error) : std::nullopt;
        const auto* section = c && c->type == AssetType::scene ? c->find(fourcc("SCEN")) : nullptr;
        if (!section) return true;
        const auto built = scene::load_built_scene(
            std::span(reinterpret_cast<const std::uint8_t*>(section->bytes.data()), section->bytes.size()), world_registry());
        if (!built.ok()) return true;
        // The library's pieces (a line's crossovers, an own piece drawn as
        // its paths: its file in the route's folder): read when first asked.
        auto library = std::make_shared<std::optional<track::PieceSource>>();
        const auto* v = vfs;
        const auto r = route;
        const track::PieceSource pieces = [library, v, r](const track::TrackPiece& piece) -> std::shared_ptr<const track::TrackPieceDefinition> {
            if (!*library)
                *library = track::library_piece_source(
                    std::make_shared<const formats::TrackSectionLibrary>(formats::load_track_sections(*v, r)), nullptr, [v, r](const std::string& path) {
                        const auto file = r.resolve(std::string_view(path));
                        return file ? v->read(*file).value_or(std::string()) : std::string();
                    });
            return (**library)(piece);
        };
        track::TrackPlacer placer;
        auto placed = placer.place(*built.scene, pieces);
        for (auto& [tile, list] : placed.tiles)
            for (auto& p : list) track.tiles[tile].push_back(std::move(p.placement));
        track.replaced = std::move(placed.parts.replaced);
        return true;
    }
    // A tile read with the track scene's objects in it.
    void with_track(formats::WorldTile& tile) const {
        if (!track.replaced.empty())
            std::erase_if(tile.objects, [&](const formats::WorldObjectPlacement& p) {
                return (p.kind == formats::WorldObjectKind::track || p.kind == formats::WorldObjectKind::dynamic_track
                        || p.kind == formats::WorldObjectKind::signal || p.kind == formats::WorldObjectKind::speed_post
                        || p.kind == formats::WorldObjectKind::level_crossing)
                       && track.replaced.contains({tile.tile_x, tile.tile_z, p.uid});
            });
        if (const auto it = track.tiles.find({tile.tile_x, tile.tile_z}); it != track.tiles.end())
            tile.objects.insert(tile.objects.end(), it->second.begin(), it->second.end());
    }

    // The editor's live tiles (set_live).
    bool live = false;
    std::map<TileKey, std::shared_ptr<const formats::WorldTile>> live_tiles;
    std::map<TileKey, std::map<std::uint32_t, std::shared_ptr<const formats::StructureShape>>> live_structures; // by the UiD, told since the tile was set
    std::uint64_t revision = 0;

    // A live tile's WORLD name listed.
    void list_live() const {
        const auto world_name = route.resolve(std::string_view("WORLD"));
        if (!world_name) return;
        for (const auto& [key, _] : live_tiles)
            if (!files.contains(key))
                if (const auto name = world_name->resolve(world_file_name(key.first, key.second))) files.emplace(key, *name);
    }

    // The listing and the manifest, again when the VFS changed.
    void scan() const {
        const auto generation = vfs->generation();
        if (scanned && generation == scanned_generation) return;
        scanned = true;
        scanned_generation = generation;
        files.clear();
        scenes.clear();
        scatter.clear();
        const auto world = route.resolve(std::string_view("WORLD"));
        if (const auto tile_scenes = route.resolve(std::string_view("Scenes/tiles"))) {
            for (const auto& entry : vfs->list(*tile_scenes)) {
                if (entry.directory || !std::string_view(entry.path.filename()).ends_with(".orc")) continue;
                if (const auto key = parse_tile_scene_name(entry.path.filename())) scenes.emplace(*key, entry.path);
            }
        }
        if (world) {
            for (const auto& entry : vfs->list(*world)) {
                if (entry.directory) continue;
                if (const auto key = formats::parse_world_file_name(entry.path.filename())) files.emplace(*key, entry.path);
            }
        }
        // A scene's tile under its WORLD name (no such file: the readers
        // ask RouteContent, which reads the scene).
        const auto world_name = world ? world : route.resolve(std::string_view("WORLD"));
        for (const auto& [key, _] : scenes)
            if (world_name)
                if (const auto name = world_name->resolve(world_file_name(key.first, key.second))) files.insert_or_assign(key, *name);
        manifest = read_route_manifest(*vfs, route);
        // The track scene's tiles (a tile with nothing but track).
        if (refresh_track()) {
            tiles.clear();
            uses.clear();
        }
        for (const auto& [key, _] : track.tiles)
            if (!files.contains(key) && world_name)
                if (const auto name = world_name->resolve(world_file_name(key.first, key.second))) files.emplace(key, *name);
        // The scattered instances' tiles (a tile with nothing but them).
        if (const auto folder = route.resolve(std::string_view("Scatter"))) {
            for (const auto& entry : vfs->list(*folder)) {
                if (entry.directory || !std::string_view(entry.path.filename()).ends_with(".orc")) continue;
                if (const auto key = parse_scatter_tile_name(entry.path.filename())) scatter.emplace(*key, entry.path);
            }
        }
        for (const auto& [key, _] : scatter)
            if (!files.contains(key) && world_name)
                if (const auto name = world_name->resolve(world_file_name(key.first, key.second))) files.emplace(key, *name);
        list_live();
    }
    // The track scene changed: the tiles kept and the listing made again.
    void check_track() const {
        if (!refresh_track()) return;
        tiles.clear();
        uses.clear();
        scanned = false;
        scan();
    }

    void touch(const TileKey key, Kept& kept) const {
        uses.erase(kept.use);
        uses.push_front(key);
        kept.use = uses.begin();
    }
};

RouteContent::RouteContent(const core::Vfs& vfs, core::VirtualPath route) : impl_(std::make_unique<Impl>()) {
    impl_->vfs = &vfs;
    impl_->route = std::move(route);
}

RouteContent::~RouteContent() = default;

std::shared_ptr<RouteContent> RouteContent::open(const core::Vfs& vfs, const core::VirtualPath& route) {
    const std::lock_guard lock(registry_mutex);
    auto& map = registry();
    // The dead ones first.
    for (auto it = map.begin(); it != map.end();) {
        if (it->second.expired()) it = map.erase(it);
        else ++it;
    }
    const auto key = std::pair{&vfs, lower(route.key())};
    if (auto alive = map[key].lock()) return alive;
    std::shared_ptr<RouteContent> made(new RouteContent(vfs, route));
    map[key] = made;
    return made;
}

std::shared_ptr<RouteContent> RouteContent::for_world_file(const core::Vfs& vfs, const core::VirtualPath& file) {
    // ROUTES/<name>/WORLD/<file>.
    return open(vfs, file.parent().parent());
}

formats::WorldTile RouteContent::world_tile_copy(const core::Vfs& vfs, const core::VirtualPath& file) {
    return core::guarded_job([&] { return *for_world_file(vfs, file)->world_tile(file); },
                             [](const std::string& what) {
                                 formats::WorldTile failed;
                                 failed.error = "exception: " + what;
                                 return failed;
                             });
}

const core::VirtualPath& RouteContent::route() const noexcept { return impl_->route; }

RouteContent::Kind RouteContent::kind() const {
    if (live()) return Kind::live;
    return manifest() ? Kind::openrts : Kind::msts;
}

void RouteContent::set_live(const bool on) {
    const std::lock_guard lock(impl_->mutex);
    if (impl_->live == on) return;
    impl_->live = on;
    if (!on) impl_->live_tiles.clear();
    impl_->live_structures.clear();
    impl_->scanned = false;
    ++impl_->revision;
}

void RouteContent::set_live_tile(const std::int32_t tile_x, const std::int32_t tile_z, std::shared_ptr<const formats::WorldTile> tile) {
    const std::lock_guard lock(impl_->mutex);
    if (!impl_->live) return;
    impl_->scan();
    impl_->live_structures.erase({tile_x, tile_z});
    if (tile) impl_->live_tiles[{tile_x, tile_z}] = std::move(tile);
    else impl_->live_tiles.erase({tile_x, tile_z});
    impl_->list_live();
    ++impl_->revision;
}

void RouteContent::set_live_structure(const std::int32_t tile_x, const std::int32_t tile_z, const std::uint32_t uid,
                                      std::shared_ptr<const formats::StructureShape> shape) {
    const std::lock_guard lock(impl_->mutex);
    if (!impl_->live) return;
    if (shape) impl_->live_structures[{tile_x, tile_z}][uid] = std::move(shape);
    else if (const auto it = impl_->live_structures.find({tile_x, tile_z}); it != impl_->live_structures.end()) it->second.erase(uid);
}

std::shared_ptr<const formats::StructureShape> RouteContent::live_structure(const core::VirtualPath& world_file, const std::uint32_t uid) const {
    const auto key = formats::parse_world_tile_name(world_file.filename());
    if (!key) return nullptr;
    const std::lock_guard lock(impl_->mutex);
    const auto tile = impl_->live_structures.find(*key);
    if (tile == impl_->live_structures.end()) return nullptr;
    const auto it = tile->second.find(uid);
    return it == tile->second.end() ? nullptr : it->second;
}

void RouteContent::clear_live() { set_live(false); }

bool RouteContent::live() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->live;
}

std::uint64_t RouteContent::revision() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->revision;
}

const std::optional<RouteManifestInfo>& RouteContent::manifest() const {
    const std::lock_guard lock(impl_->mutex);
    impl_->scan();
    return impl_->manifest;
}

std::optional<core::Hash128> RouteContent::content_hash() const {
    const auto& m = manifest();
    if (!m) return std::nullopt;
    return m->hash;
}

std::shared_ptr<const formats::RouteDefinition> RouteContent::definition() const {
    auto& impl = *impl_;
    std::unique_lock lock(impl.mutex);
    impl.scan();
    // Its .trk: <name>.trk, else the only one (load_route_definition's rule).
    const auto trk = impl.route.resolve(std::string(impl.route.filename()) + ".trk");
    const auto now = trk ? stamp(*impl.vfs, *trk) : FileStamp{};
    if (impl.definition && now == impl.definition_stamp) return impl.definition;
    lock.unlock();
    auto read = std::make_shared<const formats::RouteDefinition>(formats::load_route_definition(*impl.vfs, impl.route));
    lock.lock();
    impl.definition = read;
    impl.definition_stamp = now;
    return read;
}

std::map<RouteContent::TileKey, core::VirtualPath> RouteContent::world_tiles() const {
    const std::lock_guard lock(impl_->mutex);
    impl_->scan();
    impl_->check_track();
    return impl_->files;
}

std::set<RouteContent::TileKey> RouteContent::block_tiles() const {
    std::set<TileKey> out;
    const auto folder = impl_->route.resolve(std::string_view("Blocks"));
    if (!folder) return out;
    for (const auto& entry : impl_->vfs->list(*folder)) {
        int x = 0, z = 0, end = 0;
        const std::string name(entry.path.filename());
        if (!entry.directory && std::sscanf(name.c_str(), "%d_%d_%*d.s.orc%n", &x, &z, &end) == 2 && end == static_cast<int>(name.size())) out.emplace(x, z);
    }
    return out;
}

std::optional<core::VirtualPath> RouteContent::world_tile_file(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const std::lock_guard lock(impl_->mutex);
    impl_->scan();
    const auto it = impl_->files.find({tile_x, tile_z});
    if (it == impl_->files.end()) return std::nullopt;
    return it->second;
}

std::shared_ptr<const formats::WorldTile> RouteContent::world_tile(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto file = world_tile_file(tile_x, tile_z);
    if (!file) return nullptr;
    return world_tile(*file);
}

std::shared_ptr<const formats::WorldTile> RouteContent::world_tile(const core::VirtualPath& file) const {
    auto& impl = *impl_;
    const auto parsed_key = formats::parse_world_tile_name(file.filename());
    if (!parsed_key) {
        // Not a tile's name: read as it is, not kept.
        return std::make_shared<const formats::WorldTile>(formats::load_world_tile(*impl.vfs, file));
    }
    const auto key = *parsed_key;
    std::unique_lock lock(impl.mutex);
    impl.scan();
    impl.check_track();
    // The editor's own.
    if (impl.live)
        if (const auto it = impl.live_tiles.find(key); it != impl.live_tiles.end()) return it->second;
    // A built route's tile: its built scene.
    std::optional<core::VirtualPath> scene_file;
    if (const auto it = impl.scenes.find(key); it != impl.scenes.end()) scene_file = it->second;
    const auto& source = scene_file ? *scene_file : file;
    std::optional<core::VirtualPath> scatter_file;
    if (const auto it = impl.scatter.find(key); it != impl.scatter.end()) scatter_file = it->second;
    for (;;) {
        // Another thread reading it: its result.
        impl.loaded.wait(lock, [&] { return !impl.reading.contains(key); });
        const auto now = stamp(*impl.vfs, source);
        const auto scatter_now = scatter_file ? stamp(*impl.vfs, *scatter_file) : FileStamp{};
        if (const auto it = impl.tiles.find(key); it != impl.tiles.end()) {
            if (it->second.stamp == now && it->second.scatter == scatter_now) {
                impl.touch(key, it->second);
                ++impl.stats.cached;
                return it->second.tile;
            }
            impl.uses.erase(it->second.use);
            impl.tiles.erase(it);
        }
        // A tile with nothing but track or scattered instances: no file.
        const bool track_only = !scene_file && (impl.track.tiles.contains(key) || scatter_file) && !impl.vfs->exists(file);
        impl.reading.insert(key);
        lock.unlock();
        std::shared_ptr<formats::WorldTile> tile;
        try {
            if (track_only) {
                tile = std::make_shared<formats::WorldTile>();
                tile->tile_x = key.first;
                tile->tile_z = key.second;
            } else {
                tile = std::make_shared<formats::WorldTile>(scene_file ? load_tile_scene(*impl.vfs, *scene_file, key)
                                                                       : formats::load_world_tile(*impl.vfs, file));
            }
            if (scatter_file) add_scatter(*impl.vfs, *scatter_file, *tile);
        } catch (...) {
            lock.lock();
            impl.reading.erase(key);
            impl.loaded.notify_all();
            throw;
        }
        lock.lock();
        impl.reading.erase(key);
        impl.with_track(*tile);
        impl.uses.push_front(key);
        impl.tiles[key] = {tile, now, impl.uses.begin(), scatter_now};
        ++impl.stats.read;
        while (impl.tiles.size() > tiles_kept) {
            impl.tiles.erase(impl.uses.back());
            impl.uses.pop_back();
        }
        impl.loaded.notify_all();
        return tile;
    }
}

formats::WorldTile RouteContent::read_world_tile(const core::VirtualPath& file) const {
    auto& impl = *impl_;
    const auto key = formats::parse_world_tile_name(file.filename());
    std::optional<core::VirtualPath> scene_file, scatter_file;
    if (key) {
        const std::lock_guard lock(impl.mutex);
        impl.scan();
        impl.check_track();
        if (impl.live)
            if (const auto it = impl.live_tiles.find(*key); it != impl.live_tiles.end()) return *it->second;
        if (const auto it = impl.scenes.find(*key); it != impl.scenes.end()) scene_file = it->second;
        if (const auto it = impl.scatter.find(*key); it != impl.scatter.end()) scatter_file = it->second;
    }
    bool track_only = false;
    if (key && !scene_file) {
        const std::lock_guard lock(impl.mutex);
        track_only = (impl.track.tiles.contains(*key) || scatter_file) && !impl.vfs->exists(file);
    }
    formats::WorldTile tile;
    if (scene_file) {
        tile = load_tile_scene(*impl.vfs, *scene_file, *key);
    } else if (track_only) {
        tile.tile_x = key->first;
        tile.tile_z = key->second;
    } else {
        tile = formats::load_world_tile(*impl.vfs, file);
    }
    if (scatter_file) add_scatter(*impl.vfs, *scatter_file, tile);
    if (key) {
        const std::lock_guard lock(impl.mutex);
        impl.with_track(tile);
    }
    return tile;
}

std::vector<formats::WorldObjectPlacement> RouteContent::track_placements(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const std::lock_guard lock(impl_->mutex);
    impl_->scan();
    impl_->check_track();
    const auto it = impl_->track.tiles.find({tile_x, tile_z});
    return it == impl_->track.tiles.end() ? std::vector<formats::WorldObjectPlacement>{} : it->second;
}

formats::TrackDatabase RouteContent::track_database() const { return formats::load_track_database(*impl_->vfs, impl_->route); }

RouteContent::Stats RouteContent::stats() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->stats;
}

namespace {

std::vector<formats::WorldObjectPlacement> objects_of(const core::Vfs& vfs, const core::VirtualPath& route, const std::set<std::pair<std::int32_t, std::int32_t>>& tiles, const formats::WorldObjectKind kind) {
    std::vector<formats::WorldObjectPlacement> out;
    if (tiles.empty()) return out;
    const auto content = RouteContent::open(vfs, route);
    for (const auto& [x, z] : tiles) {
        const auto file = content->world_tile_file(x, z);
        if (!file) continue;
        auto tile = content->read_world_tile(*file);
        for (auto& object : tile.objects)
            if (object.kind == kind) out.push_back(std::move(object));
    }
    return out;
}

} // namespace

std::vector<formats::WorldObjectPlacement> level_crossing_objects(const core::Vfs& vfs, const core::VirtualPath& route, const formats::TrackDatabase& tdb) {
    std::set<std::pair<std::int32_t, std::int32_t>> tiles;
    for (const auto& item : tdb.items)
        if (item.kind == formats::TrackItemKind::level_crossing && item.has_position) tiles.emplace(item.tile_x, item.tile_z);
    return objects_of(vfs, route, tiles, formats::WorldObjectKind::level_crossing);
}

std::vector<formats::WorldObjectPlacement> signal_objects(const core::Vfs& vfs, const core::VirtualPath& route, const std::set<std::pair<std::int32_t, std::int32_t>>& tiles) {
    return objects_of(vfs, route, tiles, formats::WorldObjectKind::signal);
}

} // namespace openrts::assets
