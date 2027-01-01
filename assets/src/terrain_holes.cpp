// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/terrain_holes.hpp>

#include <openrts/assets/container.hpp>
#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <map>
#include <set>

namespace openrts::assets {

namespace {

// The cells `hidden` says are in holes (8-connected): n x n of `size` m,
// rows north to south.
template <typename Hidden>
std::vector<TerrainHole> holes_of(const std::uint32_t n, const double size, const std::int32_t tile_x, const std::int32_t tile_z, const Hidden& hidden) {
    std::vector<TerrainHole> holes;
    const double half = n * size * 0.5;
    std::vector<std::uint8_t> seen(static_cast<std::size_t>(n) * n, 0);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> stack;
    for (std::uint32_t r0 = 0; r0 < n; ++r0) {
        for (std::uint32_t c0 = 0; c0 < n; ++c0) {
            if (!hidden(r0, c0) || seen[static_cast<std::size_t>(r0) * n + c0]) continue;
            TerrainHole hole{tile_x, tile_z, 0, 1e30, -1e30, 1e30, -1e30, size};
            stack.push_back({r0, c0});
            seen[static_cast<std::size_t>(r0) * n + c0] = 1;
            while (!stack.empty()) {
                const auto [r, c] = stack.back();
                stack.pop_back();
                ++hole.quads;
                const double west = c * size - half, north = half - r * size;
                hole.west = (std::min)(hole.west, west);
                hole.east = (std::max)(hole.east, west + size);
                hole.north = (std::max)(hole.north, north);
                hole.south = (std::min)(hole.south, north - size);
                for (int dr = -1; dr <= 1; ++dr) {
                    for (int dc = -1; dc <= 1; ++dc) {
                        const auto rr = static_cast<std::int64_t>(r) + dr, cc = static_cast<std::int64_t>(c) + dc;
                        if (rr < 0 || cc < 0 || rr >= n || cc >= n) continue;
                        const auto at = static_cast<std::size_t>(rr) * n + static_cast<std::size_t>(cc);
                        if (seen[at] || !hidden(static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc))) continue;
                        seen[at] = 1;
                        stack.push_back({static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc)});
                    }
                }
            }
            holes.push_back(hole);
        }
    }
    return holes;
}

} // namespace

std::vector<TerrainHole> terrain_holes(const formats::TerrainTile& tile, const std::int32_t tile_x, const std::int32_t tile_z) {
    const std::uint32_t n = tile.sample_count;
    if (tile.flags.size() < static_cast<std::size_t>(n) * n) return {};
    return holes_of(n, tile.sample_size, tile_x, tile_z, [&](const std::uint32_t r, const std::uint32_t c) { return tile.hidden(r, c); });
}

std::vector<TerrainHole> terrain_holes(const TerrainTile& tile) {
    if (tile.holes.empty()) return {};
    return holes_of(terrain_cells, terrain_spacing, tile.tile_x, tile.tile_z,
                    [&](const std::uint32_t r, const std::uint32_t c) { return tile.hole(r, c); });
}

HoleCover hole_cover(const TerrainHole& hole, const std::span<const formats::WorldTile* const> tiles,
                     const std::function<bool(const formats::WorldObjectPlacement&)>& found, const double reach) {
    HoleCover cover;
    std::set<std::string> present, missing;
    constexpr double tile_size = formats::route_tile_size;
    for (const auto* tile : tiles) {
        if (!tile) continue;
        for (const auto& o : tile->objects) {
            using Kind = formats::WorldObjectKind;
            if (o.shape_file.empty()) continue;
            // What may cover ground: a portal, a building; the track (a
            // tunnel's tube is track) named when it is missing, not taken
            // for a cover when it is there (the track runs into a hole).
            const bool cover_kind = o.kind == Kind::static_object || o.kind == Kind::collide_object;
            if (!cover_kind && o.kind != Kind::track) continue;
            const double x = (o.position.tile_x - hole.tile_x) * tile_size + o.position.x;
            const double z = (o.position.tile_z - hole.tile_z) * tile_size + o.position.z;
            const double dx = (std::max)({hole.west - x, 0.0, x - hole.east});
            const double dz = (std::max)({hole.south - z, 0.0, z - hole.north});
            if (std::sqrt(dx * dx + dz * dz) > reach) continue;
            const auto name = core::path_text(o.shape_file.filename());
            if (found && found(o)) {
                if (cover_kind) present.insert(name);
            } else {
                missing.insert(name);
            }
        }
    }
    cover.present.assign(present.begin(), present.end());
    cover.missing.assign(missing.begin(), missing.end());
    return cover;
}

std::vector<UncoveredHole> uncovered_holes(const std::shared_ptr<const core::Vfs>& vfs, const core::VirtualPath& route,
                                           const std::atomic<bool>* cancel) {
    std::vector<UncoveredHole> out;
    if (!vfs) return out;
    const auto lower = [](std::string text) {
        for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    };
    // The tiles: own ones first, MSTS's with flags where there is none.
    std::map<std::pair<std::int32_t, std::int32_t>, core::VirtualPath> own;
    std::set<std::pair<std::int32_t, std::int32_t>> msts;
    if (const auto terrain = route.resolve(std::string_view("Terrain")))
        for (const auto& entry : vfs->list(*terrain)) {
            const auto name = lower(std::string(entry.path.filename()));
            if (entry.directory || !name.ends_with(".terrain.json5.orc")) continue;
            std::int32_t x = 0, z = 0;
            const char* end = name.data() + name.size();
            const auto first = std::from_chars(name.data(), end, x);
            if (first.ec != std::errc() || first.ptr == end || *first.ptr != '_') continue;
            if (std::from_chars(first.ptr + 1, end, z).ec != std::errc()) continue;
            own.emplace(std::make_pair(x, z), entry.path);
        }
    const auto tiles = route.resolve(std::string_view("TILES"));
    if (tiles)
        for (const auto& entry : vfs->list(*tiles)) {
            const auto name = lower(std::string(entry.path.filename()));
            if (entry.directory || !name.ends_with("_f.raw")) continue;
            if (const auto key = formats::terrain_tile_of_name(name.substr(0, name.size() - 6) + ".t"); key && !own.contains(*key)) msts.insert(*key);
        }
    if (own.empty() && msts.empty()) return out;
    const auto content = RouteContent::open(*vfs, route);
    const ContentResolver resolver(vfs);
    const AssetContext context{.route_name = std::string(route.filename())};
    const auto found = [&](const formats::WorldObjectPlacement& o) {
        return resolver.resolve_shape(o.shape_file, context).found();
    };
    const HeightField field(HeightField::route_tiles(*vfs, route));
    const auto tell = [&](const std::vector<TerrainHole>& holes, const std::int32_t tile_x, const std::int32_t tile_z) {
        if (holes.empty()) return;
        std::vector<std::shared_ptr<const formats::WorldTile>> kept;
        std::vector<const formats::WorldTile*> around;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx)
                if (auto world = content->world_tile(tile_x + dx, tile_z + dz); world && world->ok()) {
                    around.push_back(world.get());
                    kept.push_back(std::move(world));
                }
        for (const auto& hole : holes) {
            auto cover = hole_cover(hole, around, found);
            if (cover.covered()) continue;
            // The ground round it (a hole's own has none).
            const auto height = field.surface(tile_x, tile_z, hole.centre_x(), hole.centre_z());
            out.push_back({hole, std::move(cover), height ? static_cast<double>(*height) : 0.0});
        }
    };
    for (const auto& [key, path] : own) {
        if (cancel && cancel->load()) return out;
        const auto bytes = vfs->read(path);
        if (!bytes) continue;
        std::string error;
        const auto container = read_container(*bytes, error);
        if (!container) continue;
        auto tile = terrain_tile_from_container(*container, error);
        if (!tile) continue;
        tile->tile_x = key.first;
        tile->tile_z = key.second;
        tell(terrain_holes(*tile), key.first, key.second);
    }
    for (const auto& key : msts) {
        if (cancel && cancel->load()) return out;
        const auto tile = formats::load_terrain_tile(*vfs, *tiles, key.first, key.second);
        if (!tile.ok()) continue;
        tell(terrain_holes(tile, key.first, key.second), key.first, key.second);
    }
    return out;
}

} // namespace openrts::assets
