// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/route_convert/route_convert.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include <openrts/assets/height_field.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/project/project.hpp>
#include <openrts/project/signal_units.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/track/convert.hpp>

namespace openrts::route_convert {

namespace fs = std::filesystem;

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}
fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

bool write_text(const fs::path& file, const std::string& text) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    const auto temporary = fs::path(file).concat(".tmp-convert");
    {
        std::ofstream out(temporary, std::ios::binary);
        if (!out.write(text.data(), static_cast<std::streamsize>(text.size()))) return false;
    }
    fs::rename(temporary, file, ec);
    return !ec;
}

} // namespace

Report convert_route(const Options& options) {
    Report report;
    std::error_code ec;
    const auto source = options.root / "ROUTES" / from_utf8(options.route);
    if (options.route.empty() || !fs::is_directory(source, ec)) {
        report.error = utf8(source) + ": no such route";
        return report;
    }
    const auto id = options.id.empty() ? options.route + "_openrts" : options.id;
    if (!project::valid_route_id(id)) {
        report.error = id + ": not a route id (letters, digits, '_', '-', '.')";
        return report;
    }
    if (fs::exists(options.root / "ROUTES" / from_utf8(id), ec)) {
        report.error = "ROUTES/" + id + " is an installed route: give the project another id";
        return report;
    }
    auto made = project::create_project(options.project, options.route, id, report.error);
    if (!made) return report;
    made->converted_from = "ROUTES/" + options.route;

    // The route's files: its folder's, or with the mods the route as the
    // game sees it (the VFS: its files a mod replaces or adds).
    struct File {
        fs::path from;              // on disk (without the mods)
        core::VirtualPath path;     // in the VFS (with them)
        std::string relative;
        bool tile = false;
    };
    std::vector<File> files;
    core::Vfs vfs;
    const auto mark = [](File& f) {
        const auto slash = f.relative.find('/');
        std::string folder = f.relative.substr(0, slash == std::string::npos ? 0 : slash);
        for (auto& c : folder) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        const auto name = f.relative.substr(f.relative.rfind('/') + 1);
        f.tile = folder == "WORLD" && slash != std::string::npos && f.relative.find('/', slash + 1) == std::string::npos
                 && formats::parse_world_file_name(name);
    };
    if (options.with_mods) {
        core::mount_installation(vfs, options.root, core::load_installation_config(options.root));
        const auto route = core::VirtualPath::parse("ROUTES/" + options.route);
        if (!route) {
            report.error = options.route + ": not a route name";
            return report;
        }
        const auto prefix = route->str().size() + 1;
        std::vector<core::VirtualPath> folders{*route};
        while (!folders.empty()) {
            const auto folder = folders.back();
            folders.pop_back();
            for (const auto& entry : vfs.list(folder)) {
                if (entry.directory) {
                    folders.push_back(entry.path);
                    continue;
                }
                File f{{}, entry.path, entry.path.str().substr(prefix)};
                mark(f);
                files.push_back(std::move(f));
            }
        }
    } else {
        for (auto it = fs::recursive_directory_iterator(source, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            File f{it->path(), {}, utf8(fs::relative(it->path(), source, ec))};
            mark(f);
            files.push_back(std::move(f));
        }
        if (ec) {
            report.error = utf8(source) + ": " + ec.message();
            return report;
        }
    }
    const auto read = [&](const File& f) -> std::optional<std::string> {
        if (options.with_mods) return vfs.read(f.path);
        std::ifstream in(f.from, std::ios::binary);
        if (!in) return std::nullopt;
        return std::string(std::istreambuf_iterator<char>(in), {});
    };

    // The route's .trk (at its root, the route's own name first): its Route
    // component; the build writes the .trk of it.
    {
        auto lower = [](std::string s) {
            for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        auto trk = files.end();
        for (auto it = files.begin(); it != files.end(); ++it) {
            const auto name = lower(it->relative);
            if (name.find('/') != std::string::npos || !name.ends_with(".trk")) continue;
            if (trk == files.end() || name == lower(options.route) + ".trk") trk = it;
        }
        if (trk != files.end()) {
            const std::string bytes = read(*trk).value_or(std::string{});
            const auto definition = formats::parse_route_definition(bytes);
            std::string blocks_error;
            const auto other = formats::route_file_other_blocks(bytes, &blocks_error);
            if (definition.ok() && blocks_error.empty()) {
                const auto scene = assets::route_to_scene(definition, trk->relative, other);
                if (!write_text(made->scenes() / "route.scene.json5", scene::save_scene(*scene))) {
                    report.error = utf8(made->scenes() / "route.scene.json5") + ": cannot be written";
                    return report;
                }
                if (definition.start) {
                    made->start_tile_x = definition.start->tile_x;
                    made->start_tile_z = definition.start->tile_z;
                }
                if (!definition.name.empty()) made->name = definition.name;
                report.route_made = true;
                files.erase(trk);
            }
        }
    }

    std::atomic<std::size_t> next{0}, done{0}, tiles{0}, objects{0}, copied{0};
    std::mutex mutex;
    // The TrackObj and Dyntrack placements, for the track scene.
    std::map<track::WorldKey, formats::WorldObjectPlacement> track_objects, track_signals;
    std::string first_error;
    const auto content = made->content(), scenes = made->scenes() / "tiles";
    const auto worker = [&] {
        for (;;) {
            const auto i = next.fetch_add(1);
            if (i >= files.size()) return;
            const auto& f = files[i];
            bool carried = !f.tile;
            if (f.tile) {
                const auto bytes = read(f);
                auto tile = bytes ? formats::parse_world_tile(*bytes, f.relative.substr(f.relative.rfind('/') + 1)) : formats::WorldTile{};
                if (!bytes) tile.error = "cannot be read";
                if (tile.ok()) {
                    const auto scene = assets::world_tile_to_scene(tile);
                    const auto out = scenes / assets::tile_scene_name(tile.tile_x, tile.tile_z);
                    if (!write_text(out, scene::save_scene(*scene))) {
                        const std::lock_guard lock(mutex);
                        if (first_error.empty()) first_error = utf8(out) + ": cannot be written";
                    }
                    tiles.fetch_add(1);
                    objects.fetch_add(tile.objects.size());
                    const std::lock_guard lock(mutex);
                    for (const auto& o : tile.objects) {
                        if (o.kind == formats::WorldObjectKind::track || o.kind == formats::WorldObjectKind::dynamic_track)
                            track_objects.emplace(track::WorldKey{tile.tile_x, tile.tile_z, o.uid}, o);
                        else if (o.kind == formats::WorldObjectKind::signal || o.kind == formats::WorldObjectKind::speed_post
                                 || o.kind == formats::WorldObjectKind::level_crossing)
                            track_signals.emplace(track::WorldKey{tile.tile_x, tile.tile_z, o.uid}, o);
                    }
                } else {
                    carried = true;
                    const std::lock_guard lock(mutex);
                    report.carried_tiles.push_back(f.relative + ": " + tile.error);
                }
            }
            if (carried) {
                const auto out = content / from_utf8(f.relative);
                std::error_code e;
                fs::create_directories(out.parent_path(), e);
                if (options.with_mods) {
                    const auto bytes = read(f);
                    std::ofstream file(out, std::ios::binary);
                    if (!bytes || !file.write(bytes->data(), static_cast<std::streamsize>(bytes->size())))
                        e = std::make_error_code(std::errc::io_error);
                } else {
                    fs::copy_file(f.from, out, fs::copy_options::overwrite_existing, e);
                }
                if (e) {
                    const std::lock_guard lock(mutex);
                    if (first_error.empty()) first_error = utf8(out) + ": " + e.message();
                }
                copied.fetch_add(1);
            }
            const auto count = done.fetch_add(1) + 1;
            if (options.progress) {
                const std::lock_guard lock(mutex);
                options.progress(count, files.size());
            }
        }
    };
    {
        std::vector<std::jthread> pool;
        const auto threads = (std::max)(1u, std::thread::hardware_concurrency());
        for (unsigned t = 1; t < threads; ++t) pool.emplace_back(worker);
        worker();
    }
    report.tiles = tiles;
    report.objects = objects;
    report.copied = copied;
    if (!first_error.empty()) {
        report.error = first_error;
        return report;
    }

    // The track scene: the TDB, tsection.dat (GLOBAL's, then the route's)
    // and the track objects (docs/editor.md stage 4).
    if (const auto route_path = core::VirtualPath::parse("ROUTES/" + options.route)) {
        core::Vfs own;
        const core::Vfs* track_vfs = &vfs;
        if (!options.with_mods) {
            if (const auto global = core::VirtualPath::parse("GLOBAL"))
                own.mount_directory(options.root / "GLOBAL", {.mount_point = *global});
            own.mount_directory(source, {.mount_point = *route_path});
            own.build_index();
            track_vfs = &own;
        }
        bool has_tdb = false;
        for (const auto& entry : track_vfs->list(*route_path))
            has_tdb = has_tdb || (!entry.directory && core::fold_case(entry.path.extension()) == ".tdb");
        if (has_tdb) {
            const auto tdb = formats::load_track_database(*track_vfs, *route_path);
            const auto sections = tdb.ok() ? formats::load_track_sections(*track_vfs, *route_path) : formats::TrackSectionLibrary{};
            if (!tdb.ok()) {
                report.track_error = tdb.error;
            } else if (!sections.ok()) {
                report.track_error = sections.error;
            } else {
                // What the route database says of its signals, each found as
                // the game finds it.
                std::map<std::uint32_t, track::SignalUnit> units;
                if (auto database = formats::load_route_database(*track_vfs, *route_path); !database.ok()) {
                    report.track_units_error = database.error;
                } else if (!database.signal_units.empty()) {
                    simulation::TrackNetwork network(tdb, sections);
                    const auto of_route = project::route_signal_units(network, std::move(database));
                    units = of_route.by_item();
                    report.track_units = of_route.database.signal_units.size();
                    report.track_units_matched = of_route.matched;
                    report.track_units_named = of_route.named;
                    report.track_units_named_matched = of_route.named_matched;
                }
                const auto converted = track::track_scene_from_msts(tdb, sections, track_objects, track_signals, units);
                if (!write_text(made->scenes() / "track.scene.json5", scene::save_scene(*converted.scene))) {
                    report.error = utf8(made->scenes() / "track.scene.json5") + ": cannot be written";
                    return report;
                }
                report.track_made = true;
                report.track_pieces = converted.pieces;
                report.track_alignments = converted.alignments;
                report.track_joints = converted.joints;
                report.track_free_ends = converted.free_ends;
                report.track_signals = converted.signals;
                report.track_signal_heads = converted.signal_heads;
                report.track_signal_heads_kept = converted.signal_heads_kept;
                report.track_signal_ways = converted.signal_ways;
                report.track_signal_links_not_ahead = converted.signal_links_not_ahead;
                report.track_signal_units = converted.signal_units;
                report.track_speed_posts = converted.speed_posts;
                report.track_speed_post_items = converted.speed_post_items;
                report.track_speed_post_items_kept = converted.speed_post_items_kept;
                report.track_platforms = converted.platforms;
                report.track_sidings = converted.sidings;
                report.track_spans_kept = converted.spans_kept;
                report.track_crossings = converted.crossings;
                report.track_crossing_items = converted.crossing_items;
                report.track_crossing_items_kept = converted.crossing_items_kept;
                for (const auto& issue : converted.issues) {
                    switch (issue.kind) {
                    case track::ConversionIssueKind::missing_object: ++report.track_missing_objects; break;
                    case track::ConversionIssueKind::unknown_shape: ++report.track_unknown_shapes; break;
                    case track::ConversionIssueKind::off_object: ++report.track_off_objects; break;
                    case track::ConversionIssueKind::joint_taken:
                    case track::ConversionIssueKind::joint_apart: ++report.track_links_left; break;
                    }
                }
            }
        }
    }

    // The terrain made openRTS's own: each TILES/<name>.t a tile's sources.
    if (options.native_terrain) {
        core::Vfs own_vfs;
        auto* terrain_vfs = &vfs;
        std::optional<core::VirtualPath> tiles_path;
        if (options.with_mods) {
            tiles_path = core::VirtualPath::parse("ROUTES/" + options.route + "/TILES");
        } else {
            own_vfs.mount_directory(source);
            own_vfs.build_index();
            terrain_vfs = &own_vfs;
            tiles_path = core::VirtualPath::parse("TILES");
        }
        std::vector<std::pair<std::int32_t, std::int32_t>> keys;
        for (const auto& f : files) {
            std::string lower_name = f.relative;
            for (auto& c : lower_name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (!lower_name.starts_with("tiles/") || !lower_name.ends_with(".t") || lower_name.find('/', 6) != std::string::npos) continue;
            if (const auto key = formats::terrain_tile_of_name(lower_name.substr(6))) keys.push_back(*key);
        }
        if (tiles_path) {
            const assets::HeightField field(assets::HeightField::msts_tiles(*terrain_vfs, *tiles_path));
            const auto folder = made->terrain();
            std::atomic<std::size_t> next_tile{0}, made_tiles{0};
            const auto terrain_worker = [&] {
                for (;;) {
                    const auto i = next_tile.fetch_add(1);
                    if (i >= keys.size()) return;
                    const auto [x, z] = keys[i];
                    const auto name = std::to_string(x) + "_" + std::to_string(z);
                    const auto msts = formats::load_terrain_tile(*terrain_vfs, *tiles_path, x, z);
                    std::string failed;
                    if (!msts.ok()) {
                        failed = msts.error;
                    } else {
                        auto tile = assets::terrain_tile_from_msts(field, msts);
                        tile.tile_x = x;
                        tile.tile_z = z;
                        if (tile.heights.empty()) {
                            failed = "not 256 samples and 16 x 16 patches";
                        } else {
                            const auto sources = assets::terrain_tile_sources(tile);
                            bool written = write_text(folder / from_utf8(name + ".terrain.json5"), sources.description);
                            for (const auto& [file, bytes] : sources.files) written = written && write_text(folder / from_utf8(file), bytes);
                            if (!written) failed = "cannot be written";
                        }
                    }
                    if (!failed.empty()) {
                        const std::lock_guard lock(mutex);
                        report.terrain_failed.push_back(name + ": " + failed);
                    } else {
                        made_tiles.fetch_add(1);
                    }
                }
            };
            {
                std::vector<std::jthread> pool;
                const auto threads = (std::max)(1u, std::thread::hardware_concurrency());
                for (unsigned t = 1; t < threads; ++t) pool.emplace_back(terrain_worker);
                terrain_worker();
            }
            report.terrain_tiles = made_tiles;
        }
    }
    if (!project::save_project(*made, report.error)) return report;
    return report;
}

} // namespace openrts::route_convert
