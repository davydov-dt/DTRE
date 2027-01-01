// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/load_budget.hpp>
#include <openrts/core/guarded_job.hpp>
#include <openrts/assets/container.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_holes.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/renderer/benchmark_overrides.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/sphere_cull.hpp>
#include <openrts/renderer/terrain_renderer.hpp>

#include <openrts/core/profile.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/terrain.hpp>

namespace openrts::renderer {
namespace {

// Height lookup across a tile and its east, south and south-east neighbours;
// samples outside every loaded tile clamp to the nearest own sample.
class HeightField {
public:
    HeightField(const formats::TerrainTile& tile,
                const formats::TerrainTile* east,
                const formats::TerrainTile* south,
                const formats::TerrainTile* south_east)
        : tile_(tile), east_(east), south_(south), south_east_(south_east), last_(tile.sample_count - 1) {}

    [[nodiscard]] float at(std::int64_t row, std::int64_t column) const {
        const auto n = static_cast<std::int64_t>(tile_.sample_count);
        row = (std::max)(row, std::int64_t{0});
        column = (std::max)(column, std::int64_t{0});
        const bool beyond_south = row >= n;
        const bool beyond_east = column >= n;
        if (beyond_south && beyond_east && south_east_) return south_east_->height(0, 0);
        if (beyond_south && !beyond_east && south_) return south_->height(0, static_cast<std::uint32_t>(column));
        if (beyond_east && !beyond_south && east_) return east_->height(static_cast<std::uint32_t>(row), 0);
        return tile_.height(static_cast<std::uint32_t>((std::min)(row, n - 1)),
                            static_cast<std::uint32_t>((std::min)(column, n - 1)));
    }

private:
    const formats::TerrainTile& tile_;
    const formats::TerrainTile* east_;
    const formats::TerrainTile* south_;
    const formats::TerrainTile* south_east_;
    std::uint32_t last_;
};

[[nodiscard]] const formats::TerrainTile* if_ok(const formats::TerrainTile& tile) {
    return tile.ok() && tile.sample_count > 0 ? &tile : nullptr;
}

} // namespace

TerrainTileMesh build_terrain_tile_mesh(const core::Vfs& vfs,
                                        const core::VirtualPath& tiles,
                                        const std::int32_t tile_x,
                                        const std::int32_t tile_z) {
    const auto tile = formats::load_terrain_tile(vfs, tiles, tile_x, tile_z);
    if (!tile.ok()) {
        TerrainTileMesh mesh{.tile_x = tile_x, .tile_z = tile_z};
        mesh.error = tile.error;
        return mesh;
    }
    // Tile Z grows northwards, rows southwards: south is z - 1.
    const auto east = formats::load_terrain_tile(vfs, tiles, tile_x + 1, tile_z);
    const auto south = formats::load_terrain_tile(vfs, tiles, tile_x, tile_z - 1);
    const auto south_east = formats::load_terrain_tile(vfs, tiles, tile_x + 1, tile_z - 1);
    return build_terrain_tile_mesh(tile, if_ok(east), if_ok(south), if_ok(south_east), tile_x, tile_z);
}

TerrainTileMesh build_terrain_tile_mesh(const formats::TerrainTile& tile,
                                        const formats::TerrainTile* east,
                                        const formats::TerrainTile* south,
                                        const formats::TerrainTile* south_east,
                                        const std::int32_t tile_x,
                                        const std::int32_t tile_z) {
    TerrainTileMesh mesh{.tile_x = tile_x, .tile_z = tile_z};
    if (tile.patches_per_side == 0 || tile.sample_count % tile.patches_per_side != 0) {
        mesh.error = "Terrain patch grid does not divide the sample grid.";
        return mesh;
    }
    const HeightField heights(tile, east, south, south_east);

    const auto size = tile.sample_size;
    const auto half_extent = static_cast<float>(tile.sample_count) * size * 0.5f;
    const auto samples_per_patch = tile.sample_count / tile.patches_per_side;

    const auto normal_at = [&](const std::int64_t row, const std::int64_t column) {
        // Columns grow east (+x), rows grow south (-z).
        const auto dh_dx = (heights.at(row, column + 1) - heights.at(row, column - 1)) / (2.0f * size);
        const auto dh_dz = (heights.at(row - 1, column) - heights.at(row + 1, column)) / (2.0f * size);
        return glm::normalize(glm::vec3{-dh_dx, 1.0f, -dh_dz});
    };

    for (std::uint32_t patch_row = 0; patch_row < tile.patches_per_side; ++patch_row) {
        for (std::uint32_t patch_column = 0; patch_column < tile.patches_per_side; ++patch_column) {
            const auto& patch = tile.patches[static_cast<std::size_t>(patch_row) * tile.patches_per_side + patch_column];
            const auto base = static_cast<std::uint32_t>(mesh.vertices.size());

            for (std::uint32_t i = 0; i <= samples_per_patch; ++i) {
                for (std::uint32_t j = 0; j <= samples_per_patch; ++j) {
                    const auto row = static_cast<std::int64_t>(patch_row * samples_per_patch + i);
                    const auto column = static_cast<std::int64_t>(patch_column * samples_per_patch + j);
                    const auto normal = normal_at(row, column);
                    mesh.vertices.push_back({
                        .position = {static_cast<float>(column) * size - half_extent, heights.at(row, column),
                                     half_extent - static_cast<float>(row) * size},
                        .normal = {normal.x, normal.y, normal.z},
                        // Patch-local sample coordinates (0..samples_per_patch).
                        .uv = {patch.u0 + patch.du_dx * static_cast<float>(j) + patch.du_dz * static_cast<float>(i),
                               patch.v0 + patch.dv_dx * static_cast<float>(j) + patch.dv_dz * static_cast<float>(i)},
                    });
                }
            }

            TerrainPatchMesh patch_mesh{.first_index = static_cast<std::uint32_t>(mesh.indices.size())};
            {
                glm::vec3 lo{mesh.vertices[base].position[0], mesh.vertices[base].position[1], mesh.vertices[base].position[2]};
                glm::vec3 hi = lo;
                for (auto v = base; v < mesh.vertices.size(); ++v) {
                    const glm::vec3 p{mesh.vertices[v].position[0], mesh.vertices[v].position[1], mesh.vertices[v].position[2]};
                    lo = glm::min(lo, p);
                    hi = glm::max(hi, p);
                }
                const auto centre = (lo + hi) * 0.5f;
                patch_mesh.center[0] = centre.x;
                patch_mesh.center[1] = centre.y;
                patch_mesh.center[2] = centre.z;
                patch_mesh.radius = glm::length(hi - centre);
            }
            const auto stride = samples_per_patch + 1;
            for (std::uint32_t i = 0; i < samples_per_patch; ++i) {
                for (std::uint32_t j = 0; j < samples_per_patch; ++j) {
                    const auto a = base + i * stride + j;
                    const auto b = a + 1;
                    const auto c = a + stride;
                    const auto d = c + 1;
                    // RTS (0x49D228) fans each 2x2 sample block around its
                    // odd-odd centre sample, so diagonals alternate in a
                    // checkerboard and always pass through that sample.
                    const auto row = patch_row * samples_per_patch + i;
                    const auto column = patch_column * samples_per_patch + j;
                    if (tile.hidden(row, column)) {
                        // A hidden quad (_f.raw's bit 0x04, a tunnel's
                        // mouth): its triangles left empty, so the patches'
                        // and the rays' triangle counts stay as they are.
                        mesh.indices.insert(mesh.indices.end(), {a, a, a, a, a, a});
                    } else if (row % 2 == column % 2) {
                        mesh.indices.insert(mesh.indices.end(), {a, c, d, a, d, b});
                    } else {
                        mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
                    }
                }
            }
            patch_mesh.index_count = static_cast<std::uint32_t>(mesh.indices.size()) - patch_mesh.first_index;
            if (patch.shader_index < tile.shaders.size()) {
                const auto& textures = tile.shaders[patch.shader_index].textures;
                if (!textures.empty()) patch_mesh.texture = textures[0];
                if (textures.size() > 1) patch_mesh.microtexture = textures[1];
            }
            mesh.patches.push_back(std::move(patch_mesh));
        }
    }

    // Water (rts1.exe 0x49B088): a quad over each patch flagged 0xC0, its
    // corners at the tile's water height there, the four corners' heights
    // spread from corner to corner (TerrainTile::water_height, as Open Rails;
    // RTS's 0x4A2A5C spread them the wrong way: sloped water came out wrong).
    const auto patches = static_cast<float>(tile.patches_per_side);
    const auto water_height = [&](const float column, const float row) { return tile.water_height(column / patches, row / patches); };
    const float patch_size = half_extent * 2.0f / static_cast<float>(tile.patches_per_side);
    for (std::uint32_t patch_row = 0; patch_row < tile.patches_per_side; ++patch_row) {
        for (std::uint32_t patch_column = 0; patch_column < tile.patches_per_side; ++patch_column) {
            const auto& patch = tile.patches[static_cast<std::size_t>(patch_row) * tile.patches_per_side + patch_column];
            if ((patch.flags & 0xC0u) == 0) continue;
            const float west = static_cast<float>(patch_column) * patch_size - half_extent;
            const float north = half_extent - static_cast<float>(patch_row) * patch_size;
            const auto c = static_cast<float>(patch_column);
            const auto r = static_cast<float>(patch_row);
            const TerrainWaterVertex corners[4] = {
                {{west, water_height(c, r), north}, {west, north}, {0.0f, 0.0f}},
                {{west + patch_size, water_height(c + 1.0f, r), north}, {west, north}, {1.0f, 0.0f}},
                {{west + patch_size, water_height(c + 1.0f, r + 1.0f), north - patch_size}, {west, north}, {1.0f, 1.0f}},
                {{west, water_height(c, r + 1.0f), north - patch_size}, {west, north}, {0.0f, 1.0f}},
            };
            for (const int k : {0, 1, 2, 0, 2, 3}) mesh.water.push_back(corners[k]);
        }
    }

    // openRTS water: the same patches with a corner at each terrain sample,
    // its depth the water's height above the ground there; the triangles
    // follow the terrain's, so the shore (depth 0) lies where the ground
    // meets the water. Patches whose ground stands above the water all over
    // are left out.
    const auto spp = static_cast<float>(samples_per_patch);
    for (std::uint32_t patch_row = 0; patch_row < tile.patches_per_side; ++patch_row) {
        for (std::uint32_t patch_column = 0; patch_column < tile.patches_per_side; ++patch_column) {
            const auto& patch = tile.patches[static_cast<std::size_t>(patch_row) * tile.patches_per_side + patch_column];
            if ((patch.flags & 0xC0u) == 0) continue;
            const auto base = static_cast<std::uint32_t>(mesh.water_surface.size());
            float deepest = -1e30f;
            for (std::uint32_t i = 0; i <= samples_per_patch; ++i) {
                for (std::uint32_t j = 0; j <= samples_per_patch; ++j) {
                    const auto row = static_cast<std::int64_t>(patch_row * samples_per_patch + i);
                    const auto column = static_cast<std::int64_t>(patch_column * samples_per_patch + j);
                    const float height = water_height(static_cast<float>(patch_column) + static_cast<float>(j) / spp,
                                                      static_cast<float>(patch_row) + static_cast<float>(i) / spp);
                    const float depth = height - heights.at(row, column);
                    deepest = (std::max)(deepest, depth);
                    mesh.water_surface.push_back({
                        .position = {static_cast<float>(column) * size - half_extent, height, half_extent - static_cast<float>(row) * size},
                        .depth = depth,
                    });
                }
            }
            if (deepest <= 0.0f) {
                mesh.water_surface.resize(base);
                continue;
            }
            const auto stride = samples_per_patch + 1;
            for (std::uint32_t i = 0; i < samples_per_patch; ++i) {
                for (std::uint32_t j = 0; j < samples_per_patch; ++j) {
                    const auto a = base + i * stride + j;
                    const auto b = a + 1;
                    const auto c = a + stride;
                    const auto d = c + 1;
                    const auto row = patch_row * samples_per_patch + i;
                    const auto column = patch_column * samples_per_patch + j;
                    if (row % 2 == column % 2) {
                        mesh.water_surface_indices.insert(mesh.water_surface_indices.end(), {a, c, d, a, d, b});
                    } else {
                        mesh.water_surface_indices.insert(mesh.water_surface_indices.end(), {a, c, b, b, c, d});
                    }
                }
            }
        }
    }
    return mesh;
}

TerrainTileMesh build_own_tile_mesh(const assets::TerrainTile& tile) {
    TerrainTileMesh mesh{.tile_x = tile.tile_x, .tile_z = tile.tile_z};
    if (tile.heights.size() != static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples) {
        mesh.error = "Terrain tile without its heights.";
        return mesh;
    }
    constexpr std::uint32_t patches = 16;
    constexpr std::uint32_t patch_cells = assets::terrain_cells / patches; // 64
    constexpr std::uint32_t every = 4;                                     // the rays' mesh: a sample in 4 (8 m)
    constexpr std::uint32_t per_patch = patch_cells / every;               // 16
    constexpr float half = static_cast<float>(assets::terrain_tile_size * 0.5);
    constexpr auto spacing = static_cast<float>(assets::terrain_spacing);
    const auto at = [&](const std::int64_t row, const std::int64_t column) {
        const auto last = static_cast<std::int64_t>(assets::terrain_cells);
        return tile.height(static_cast<std::uint32_t>(std::clamp(row, std::int64_t{0}, last)),
                           static_cast<std::uint32_t>(std::clamp(column, std::int64_t{0}, last)));
    };
    const bool msts_patches = tile.patches_per_side == patches && tile.patches.size() == patches * patches;
    for (std::uint32_t patch_row = 0; patch_row < patches; ++patch_row) {
        for (std::uint32_t patch_column = 0; patch_column < patches; ++patch_column) {
            const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
            // MSTS's patch's texture coordinates (16 units to its side) for
            // the grass's colour test.
            const formats::TerrainPatch* msts = msts_patches ? &tile.patches[static_cast<std::size_t>(patch_row) * patches + patch_column] : nullptr;
            for (std::uint32_t i = 0; i <= per_patch; ++i) {
                for (std::uint32_t j = 0; j <= per_patch; ++j) {
                    const auto row = static_cast<std::int64_t>(patch_row * patch_cells + i * every);
                    const auto column = static_cast<std::int64_t>(patch_column * patch_cells + j * every);
                    const float dh_dx = (at(row, column + every) - at(row, column - every)) / (2.0f * every * spacing);
                    const float dh_dz = (at(row - every, column) - at(row + every, column)) / (2.0f * every * spacing);
                    const auto normal = glm::normalize(glm::vec3{-dh_dx, 1.0f, -dh_dz});
                    mesh.vertices.push_back({
                        .position = {static_cast<float>(column) * spacing - half, at(row, column), half - static_cast<float>(row) * spacing},
                        .normal = {normal.x, normal.y, normal.z},
                        .uv = {msts ? msts->u0 + msts->du_dx * static_cast<float>(j) + msts->du_dz * static_cast<float>(i) : 0.0f,
                               msts ? msts->v0 + msts->dv_dx * static_cast<float>(j) + msts->dv_dz * static_cast<float>(i) : 0.0f},
                    });
                }
            }
            TerrainPatchMesh patch_mesh{.first_index = static_cast<std::uint32_t>(mesh.indices.size())};
            glm::vec3 lo{mesh.vertices[base].position[0], mesh.vertices[base].position[1], mesh.vertices[base].position[2]};
            glm::vec3 hi = lo;
            for (auto v = base; v < mesh.vertices.size(); ++v) {
                const glm::vec3 p{mesh.vertices[v].position[0], mesh.vertices[v].position[1], mesh.vertices[v].position[2]};
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
            const auto centre = (lo + hi) * 0.5f;
            patch_mesh.center[0] = centre.x;
            patch_mesh.center[1] = centre.y;
            patch_mesh.center[2] = centre.z;
            patch_mesh.radius = glm::length(hi - centre);
            const auto stride = per_patch + 1;
            for (std::uint32_t i = 0; i < per_patch; ++i) {
                for (std::uint32_t j = 0; j < per_patch; ++j) {
                    const auto a = base + i * stride + j, b = a + 1, c = a + stride, d = c + 1;
                    if ((patch_row * per_patch + i) % 2 == (patch_column * per_patch + j) % 2) {
                        mesh.indices.insert(mesh.indices.end(), {a, c, d, a, d, b});
                    } else {
                        mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
                    }
                }
            }
            patch_mesh.index_count = static_cast<std::uint32_t>(mesh.indices.size()) - patch_mesh.first_index;
            if (msts_patches) {
                const auto& patch = tile.patches[static_cast<std::size_t>(patch_row) * patches + patch_column];
                if (patch.shader_index < tile.patch_shaders.size()) {
                    const auto& textures = tile.patch_shaders[patch.shader_index].textures;
                    if (!textures.empty()) patch_mesh.texture = textures[0];
                    if (textures.size() > 1) patch_mesh.microtexture = textures[1];
                }
            }
            mesh.patches.push_back(std::move(patch_mesh));
        }
    }

    // The water: each patch's area with a water cell, its corners at the
    // water's heights (the layers'), and the openRTS water's surface with a
    // corner every 4 m, its depth the water above the ground there.
    if (!tile.water) return mesh;
    const auto patch_size = static_cast<float>(patch_cells) * spacing;
    for (std::uint32_t patch_row = 0; patch_row < patches; ++patch_row) {
        for (std::uint32_t patch_column = 0; patch_column < patches; ++patch_column) {
            bool wet = false;
            for (std::uint32_t r = patch_row * patch_cells; r < (patch_row + 1) * patch_cells && !wet; ++r) {
                for (std::uint32_t c = patch_column * patch_cells; c < (patch_column + 1) * patch_cells && !wet; ++c) wet = tile.water_at(r, c);
            }
            if (!wet) continue;
            const float west = static_cast<float>(patch_column) * patch_size - half;
            const float north = half - static_cast<float>(patch_row) * patch_size;
            const auto water_at = [&](const float column, const float row) {
                return tile.water_height(column / static_cast<float>(patches), row / static_cast<float>(patches));
            };
            const auto c = static_cast<float>(patch_column);
            const auto r = static_cast<float>(patch_row);
            const TerrainWaterVertex corners[4] = {
                {{west, water_at(c, r), north}, {west, north}, {0.0f, 0.0f}},
                {{west + patch_size, water_at(c + 1.0f, r), north}, {west, north}, {1.0f, 0.0f}},
                {{west + patch_size, water_at(c + 1.0f, r + 1.0f), north - patch_size}, {west, north}, {1.0f, 1.0f}},
                {{west, water_at(c, r + 1.0f), north - patch_size}, {west, north}, {0.0f, 1.0f}},
            };
            for (const int k : {0, 1, 2, 0, 2, 3}) mesh.water.push_back(corners[k]);

            constexpr std::uint32_t surface_every = 2; // 4 m
            constexpr std::uint32_t surface_cells = patch_cells / surface_every;
            const auto base = static_cast<std::uint32_t>(mesh.water_surface.size());
            float deepest = -1e30f;
            for (std::uint32_t i = 0; i <= surface_cells; ++i) {
                for (std::uint32_t j = 0; j <= surface_cells; ++j) {
                    const auto row = patch_row * patch_cells + i * surface_every;
                    const auto column = patch_column * patch_cells + j * surface_every;
                    const float height = tile.water_height(static_cast<float>(column) / static_cast<float>(assets::terrain_cells),
                                                           static_cast<float>(row) / static_cast<float>(assets::terrain_cells));
                    const float depth = height - tile.height(row, column);
                    deepest = (std::max)(deepest, depth);
                    mesh.water_surface.push_back({
                        .position = {static_cast<float>(column) * spacing - half, height, half - static_cast<float>(row) * spacing},
                        .depth = depth,
                    });
                }
            }
            if (deepest <= 0.0f) {
                mesh.water_surface.resize(base);
                continue;
            }
            const auto stride = surface_cells + 1;
            for (std::uint32_t i = 0; i < surface_cells; ++i) {
                for (std::uint32_t j = 0; j < surface_cells; ++j) {
                    const auto a = base + i * stride + j, b = a + 1, cc = a + stride, d = cc + 1;
                    if (i % 2 == j % 2) {
                        mesh.water_surface_indices.insert(mesh.water_surface_indices.end(), {a, cc, d, a, d, b});
                    } else {
                        mesh.water_surface_indices.insert(mesh.water_surface_indices.end(), {a, cc, b, b, cc, d});
                    }
                }
            }
        }
    }
    return mesh;
}

std::shared_ptr<const assets::TerrainTile> load_own_terrain_tile(const core::Vfs& vfs, const core::VirtualPath& route, const std::int32_t tile_x,
                                                                 const std::int32_t tile_z) {
    const auto path = route.resolve("Terrain/" + std::to_string(tile_x) + "_" + std::to_string(tile_z) + ".terrain.json5.orc");
    if (!path || !assets::exists(vfs, *path)) return nullptr;
    const auto bytes = vfs.read(*path);
    if (!bytes) return nullptr;
    std::string error;
    const auto container = assets::read_container(*bytes, error);
    if (!container) {
        std::cout << ui::trf("terrain tile '%s': %s", path->str().c_str(), error.c_str()) << '\n';
        return nullptr;
    }
    auto tile = assets::terrain_tile_from_container(*container, error);
    if (!tile) {
        std::cout << ui::trf("terrain tile '%s': %s", path->str().c_str(), error.c_str()) << '\n';
        return nullptr;
    }
    tile->tile_x = tile_x;
    tile->tile_z = tile_z;
    if (tile->min_max.levels.size() != 5) assets::update_terrain_min_max(*tile);
    return std::make_shared<const assets::TerrainTile>(std::move(*tile));
}

std::optional<core::VirtualPath> resolve_terrain_texture(const core::Vfs& vfs,
                                                        const core::VirtualPath& route,
                                                        const std::string& texture,
                                                        const rts::Season season,
                                                        const rts::Weather weather) {
    const auto terrtex = route.resolve(std::string_view("TERRTEX"));
    if (!terrtex) return std::nullopt;
    const bool snow = weather == rts::Weather::snow;

    std::vector<const char*> folders;
    switch (season) {
    case rts::Season::spring:
        if (snow) folders = {"SPRINGSNOW", "SNOW"};
        folders.push_back("SPRING");
        break;
    case rts::Season::autumn:
        if (snow) folders = {"AUTUMNSNOW", "SNOW"};
        folders.push_back("AUTUMN");
        break;
    case rts::Season::winter:
        if (snow) folders = {"WINTERSNOW"};
        folders.push_back("SNOW");
        break;
    case rts::Season::summer:
        break;
    }
    for (const auto* folder : folders) {
        const auto candidate = terrtex->resolve(std::string(folder) + "/" + texture);
        if (candidate && assets::exists(vfs, *candidate)) return candidate;
    }
    return terrtex->resolve(std::string_view(texture));
}

} // namespace openrts::renderer

#ifdef OPENRTS_HAS_WGPU
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/pbr.hpp>
#include <array>
#include <chrono>
#include <cstring>
#include <future>
#include <iostream>
#include <map>
#include <numbers>
#include <random>
#include <set>
#include <string>
#include <utility>

#include <openrts/formats/ace_file.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/webgpu_texture.hpp>

#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include <openrts/renderer/ray_scene.hpp>

#include "rts_light_shapes.hpp"
#include "shader_code.hpp"
#include "shader_loops.hpp"
#include "terrain_cdlod.hpp"
#include "terrain_grass.hpp"

namespace openrts::renderer {
namespace {

// The terrain tiles' vertex and index buffers alive.
std::atomic<std::uint64_t> terrain_tile_bytes{0};

using TileKey = std::pair<std::int32_t, std::int32_t>;

constexpr std::size_t max_concurrent_tile_jobs = 2;
constexpr std::uint64_t draw_uniform_stride = 256;

struct DrawUniform {
    glm::mat4 mvp;
    float offset[4]; // the tile's place relative to the route origin
    // Texture coordinates: uv = uv_rect.xy + uv * uv_rect.zw (terrain: 0 0 1 1);
    // water: uv_mode x 1 follows the camera (y, z: the eye; w: patch size).
    float uv_rect[4]{0.0f, 0.0f, 1.0f, 1.0f};
    float uv_mode[4]{};
};

// Headlights and searchlights on the ground: the model renderer's further
// lights in their rings (LightRings; RTS Shader.NumLights 10, the sun first).
constexpr std::size_t ring_lights = LightRings::count * LightRings::capacity;

struct FrameUniform {
    float light_diffuse[4];
    float light_ambient[4];
    float light_direction[4];
    float fog_colour[4];
    float fog_distance[4]; // x: start, y: end, w: physical falloff
    detail::GpuLight lights[ring_lights];
    std::int32_t ring_counts[12];
    float shading[4]; // x: night_ambient_scale(), y: the texture LOD bias (benchmark_texture_bias()), z: 1 the frame is linear (frame_encoding()), w: 1 PBR (frame_pbr())
    float fog_sun[4];            // xy: the sun's way along the ground (0: no ring), zw: the eye's x, z
    float fog_ring[FogRing::count][4]; // the horizon's colour at each fog_ring_angle (display)
    // The ground for the light (terrain_surface_material, renderer/pbr.hpp):
    // roughness, metallic, a dielectric's F0, its specular factor. Last:
    // the water's and the depth passes' Frame end before it.
    float surface[4];
};

// A ground texture's material (TerrainMaterial in terrain.wgsl): its
// numbers, which maps it has.
struct GroundMaterialUniform {
    float factors[4]{1.0f, 0.0f, 0.04f, 0.0f}; // roughness, metallic, a dielectric's F0, specular
    float extra[4]{};                          // normal strength, occlusion strength, 1 normal map, 1 a material file
};

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

[[nodiscard]] WGPUBuffer create_buffer(const WGPUDevice device,
                                       const WGPUBufferUsage usage,
                                       const std::uint64_t size,
                                       const void* data = nullptr) {
    const WGPUBufferDescriptor descriptor{.usage = usage | WGPUBufferUsage_CopyDst, .size = size};
    const auto buffer = wgpuDeviceCreateBuffer(device, &descriptor);
    if (!buffer || !data) return buffer;
    if (const auto queue = wgpuDeviceGetQueue(device)) {
        wgpuQueueWriteBuffer(queue, buffer, 0, data, size);
        wgpuQueueRelease(queue);
    }
    return buffer;
}

void copy_vec4(float (&target)[4], const glm::vec4& value) {
    target[0] = value.x;
    target[1] = value.y;
    target[2] = value.z;
    target[3] = value.w;
}

// The openRTS water's wave map: a field of ripples that tiles (waves of
// whole cycles across the map, wavenumbers 2..20, amplitudes falling as
// k^-1.6, random phases), as normals (z up, xyz * 0.5 + 0.5). The mipmaps
// average the normals without making them whole again, so far off the water
// turns flatter and its highlight wider instead of sparkling.
struct WaveMap {
    std::uint32_t size = 0;
    std::vector<std::uint8_t> pixels;
    std::vector<std::vector<std::uint8_t>> mips;
};

[[nodiscard]] WaveMap make_wave_map() {
    constexpr std::uint32_t size = 256;
    constexpr std::size_t wave_count = 56;
    constexpr float two_pi = 2.0f * std::numbers::pi_v<float>;
    struct Wave {
        float kx, ky, amplitude, phase;
    };
    std::mt19937 random(0x5EA5u); // the same map every run
    std::uniform_int_distribution<int> wavenumber(-20, 20);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<Wave> waves;
    while (waves.size() < wave_count) {
        const int kx = wavenumber(random);
        const int ky = wavenumber(random);
        const float k = std::sqrt(static_cast<float>(kx * kx + ky * ky));
        if (k < 2.0f || k > 20.0f) continue;
        waves.push_back({static_cast<float>(kx), static_cast<float>(ky), std::pow(k, -1.6f), unit(random) * two_pi});
    }
    std::vector<glm::vec2> slopes(static_cast<std::size_t>(size) * size);
    double square_sum = 0.0;
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(size);
            const float v = static_cast<float>(y) / static_cast<float>(size);
            glm::vec2 slope{0.0f};
            for (const auto& wave : waves) {
                const float c = std::cos(two_pi * (wave.kx * u + wave.ky * v) + wave.phase) * wave.amplitude * two_pi;
                slope += glm::vec2{wave.kx * c, wave.ky * c};
            }
            slopes[static_cast<std::size_t>(y) * size + x] = slope;
            square_sum += static_cast<double>(glm::dot(slope, slope));
        }
    }
    // The slopes scaled to 0.35 (root mean square); the shader's strength
    // scales them further.
    const float scale = 0.35f / static_cast<float>(std::sqrt(square_sum / static_cast<double>(slopes.size())) + 1e-9);
    std::vector<glm::vec3> level(slopes.size());
    for (std::size_t i = 0; i < slopes.size(); ++i) level[i] = glm::normalize(glm::vec3{-slopes[i].x * scale, -slopes[i].y * scale, 1.0f});

    const auto encode = [](const std::vector<glm::vec3>& normals) {
        std::vector<std::uint8_t> pixels(normals.size() * 4);
        for (std::size_t i = 0; i < normals.size(); ++i) {
            for (int k = 0; k < 3; ++k) {
                pixels[i * 4 + k] = static_cast<std::uint8_t>(std::clamp(std::lround((normals[i][k] * 0.5f + 0.5f) * 255.0f), 0L, 255L));
            }
            pixels[i * 4 + 3] = 255;
        }
        return pixels;
    };
    WaveMap map{.size = size, .pixels = encode(level)};
    for (std::uint32_t width = size / 2; width >= 1; width /= 2) {
        std::vector<glm::vec3> smaller(static_cast<std::size_t>(width) * width);
        const auto previous = width * 2;
        for (std::uint32_t y = 0; y < width; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const auto at = [&](const std::uint32_t px, const std::uint32_t py) { return level[static_cast<std::size_t>(py) * previous + px]; };
                smaller[static_cast<std::size_t>(y) * width + x] =
                    (at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1)) * 0.25f;
            }
        }
        level = std::move(smaller);
        map.mips.push_back(encode(level));
    }
    return map;
}

template <typename T>
[[nodiscard]] bool is_ready(const std::future<T>& task) {
    using namespace std::chrono_literals;
    return task.valid() && task.wait_for(0ms) == std::future_status::ready;
}

// A tile read on a worker: openRTS's own (drawn by CDLOD) with what it needs
// besides its heights (build_own_tile_mesh), else MSTS's mesh.
struct TileJob {
    TerrainTileMesh mesh;
    std::shared_ptr<const assets::TerrainTile> own;
    // For the log, once: an MSTS tile's holes no model covers.
    std::vector<std::string> notes;
};

// An MSTS tile's holes no model covers (assets/terrain_holes.hpp): a line
// each for the log, with the models near it the game has not.
[[nodiscard]] std::vector<std::string> uncovered_holes(const std::shared_ptr<const core::Vfs>& vfs, const core::VirtualPath& route,
                                                       const formats::TerrainTile& tile, const std::int32_t tile_x, const std::int32_t tile_z) {
    std::vector<std::string> notes;
    const auto holes = assets::terrain_holes(tile, tile_x, tile_z);
    if (holes.empty()) return notes;
    const auto content = assets::RouteContent::open(*vfs, route);
    std::vector<std::shared_ptr<const formats::WorldTile>> kept;
    std::vector<const formats::WorldTile*> around;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (auto world = content->world_tile(tile_x + dx, tile_z + dz); world && world->ok()) {
                around.push_back(world.get());
                kept.push_back(std::move(world));
            }
        }
    }
    const assets::ContentResolver resolver(vfs);
    const assets::AssetContext context{.route_name = std::string(route.filename())};
    const auto found = [&](const formats::WorldObjectPlacement& o) {
        return resolver.resolve_shape(o.shape_file, context).found();
    };
    for (const auto& hole : holes) {
        const auto cover = assets::hole_cover(hole, around, found);
        if (cover.covered()) continue;
        if (cover.missing.empty()) {
            notes.push_back(ui::trf("terrain: tile %d %d: a hole of %zu quads at x %.0f, z %.0f m that no model covers", tile_x, tile_z,
                                    hole.quads, hole.centre_x(), hole.centre_z()));
        } else {
            std::string names;
            for (const auto& name : cover.missing) names += (names.empty() ? "" : ", ") + name;
            notes.push_back(ui::trf("terrain: tile %d %d: a hole of %zu quads at x %.0f, z %.0f m: models near it are missing: %s",
                                    tile_x, tile_z, hole.quads, hole.centre_x(), hole.centre_z(), names.c_str()));
        }
    }
    return notes;
}

// `msts_as_own`: a route with own tiles among MSTS's (a project being
// edited, a route partly converted): its MSTS tiles made own as they are
// read (assets::terrain_tile_from_msts: the same ground by MSTS's
// triangles), so CDLOD draws every tile and no seam is left where an own
// tile, drawn coarser than 8 m far off, met an MSTS one drawn at 8 m.
[[nodiscard]] TileJob read_tile(const std::shared_ptr<const core::Vfs>& shared, const core::VirtualPath& route, const core::VirtualPath& tiles,
                                const std::int32_t tile_x, const std::int32_t tile_z, const bool msts_as_own) {
    const core::Vfs& vfs = *shared;
    if (auto own = load_own_terrain_tile(vfs, route, tile_x, tile_z)) {
        auto mesh = build_own_tile_mesh(*own);
        return {.mesh = std::move(mesh), .own = std::move(own)};
    }
    if (msts_as_own) {
        const auto msts = formats::load_terrain_tile(vfs, tiles, tile_x, tile_z);
        if (msts.ok()) {
            const assets::HeightField field(assets::HeightField::msts_tiles(vfs, tiles));
            auto made = std::make_shared<assets::TerrainTile>(assets::terrain_tile_from_msts(field, msts));
            if (!made->heights.empty()) {
                made->tile_x = tile_x;
                made->tile_z = tile_z;
                if (made->min_max.levels.empty()) assets::update_terrain_min_max(*made);
                auto mesh = build_own_tile_mesh(*made);
                return {.mesh = std::move(mesh), .own = std::move(made), .notes = uncovered_holes(shared, route, msts, tile_x, tile_z)};
            }
        }
    }
    // MSTS's tile, its hidden quads cut; those no model covers told.
    const auto tile = formats::load_terrain_tile(vfs, tiles, tile_x, tile_z);
    if (!tile.ok()) return {.mesh = build_terrain_tile_mesh(vfs, tiles, tile_x, tile_z)};
    const auto east = formats::load_terrain_tile(vfs, tiles, tile_x + 1, tile_z);
    const auto south = formats::load_terrain_tile(vfs, tiles, tile_x, tile_z - 1);
    const auto south_east = formats::load_terrain_tile(vfs, tiles, tile_x + 1, tile_z - 1);
    TileJob job{.mesh = build_terrain_tile_mesh(tile, if_ok(east), if_ok(south), if_ok(south_east), tile_x, tile_z)};
    job.notes = uncovered_holes(shared, route, tile, tile_x, tile_z);
    return job;
}

} // namespace

struct TerrainRenderer::Impl {
    struct GpuTile {
        // An own tile (CDLOD draws it): vertices and indices the rays' mesh
        // alone (none without rays), its patches their textures.
        bool own = false;
        WGPUBuffer vertices = nullptr;
        WGPUBuffer indices = nullptr;
        std::vector<TerrainPatchMesh> patches;
        // The patches as render() goes through them: their bounding spheres
        // with the tile at `placed_at`, and each one's material once it is
        // in (null before), of `bindings_of` (Impl::materials_made).
        SphereList spheres;
        glm::vec3 placed_at{0.0f};
        std::vector<WGPUBindGroup> bindings;
        std::uint64_t bindings_of = 0;
        WGPUBuffer water = nullptr;
        std::uint32_t water_vertices = 0;
        WGPUBuffer surface_vertices = nullptr; // the openRTS water
        WGPUBuffer surface_indices = nullptr;
        std::uint32_t surface_index_count = 0;
#ifdef OPENRTS_HAS_RAY_QUERY
        WGPUBlas blas = nullptr; // the ground's, for the ray scene (ray_scene.hpp)
        // The surface its rays meet (effects/ray_hit): each triangle's normal
        // (the tile's own space), each patch's material (made once its
        // textures are in), its entry in the cut-outs' table (0: none yet,
        // entry 0's: opaque, nothing known).
        std::uint32_t ray_normals = detail::RayScene::none;
        std::uint32_t ray_normal_count = 0;
        std::uint32_t ray_materials = detail::RayScene::none;
        std::uint32_t ray_material_count = 0;
        std::uint32_t ray_patch_triangles = 0;
        std::uint32_t ray_entry = 0;
        bool ray_surface_tried = false;
        // Made without the rays' data (the experimental path not chosen yet).
        bool rays_left_out = false;
#endif
    };

    // An openRTS water draw render() prepared for render_water().
    struct SurfaceDraw {
        WGPUBuffer vertices = nullptr;
        WGPUBuffer indices = nullptr;
        std::uint32_t index_count = 0;
        std::uint32_t uniform_offset = 0;
        std::uint32_t ring = 0;
    };

    // An environment water layer and where its animation is (0x4A2144):
    // flag 1 tiles, 2 scrolls, 4 stamps frames in turn.
    struct WaterLayer {
        std::optional<core::VirtualPath> texture;
        bool blended = false;
        bool sky_reflection = false;
        float height = 0.0f;
        std::uint32_t flags = 0;
        float tiles[2]{1.0f, 1.0f};
        float scroll_speed[2]{};
        std::vector<std::array<float, 4>> stamps;
        float frame_length = 0.0f;
        float scroll[2]{};
        float frame = 0.0f;
    };

    struct GpuTexture {
        std::future<formats::AceDecodeResult> decoding;
        WgpuTextureUploadResult texture;
        WGPUTextureView view = nullptr;
        bool failed = false;
        glm::vec3 mean{0.0f}; // in linear light (detail::linear_mean), for the rays
        std::optional<core::VirtualPath> path; // its file, to finish it in update()
    };

    WGPUDevice device = nullptr;
    // The ground textures' materials (load_terrain_material), by the texture's path.
    struct GroundMaterial {
        std::future<TerrainMaterialAsset> loading;
        WgpuTextureUploadResult normal, orm;
        WGPUTextureView normal_view = nullptr, orm_view = nullptr;
        WGPUBuffer uniform = nullptr;
        bool ready = false;
    };
    std::map<std::string, GroundMaterial> ground_materials;
    WgpuTextureUploadResult flat;  // no normal map: straight up
    WgpuTextureUploadResult white; // no ORM map: the factors alone
    WGPUTextureView flat_view = nullptr, white_view = nullptr;
    WGPUBuffer plain_material = nullptr; // no material file
    WGPUBindGroupLayout material_layout = nullptr;
    WGPUBindGroupLayout frame_layout = nullptr;
    WGPURenderPipeline pipeline = nullptr;
    WGPURenderPipeline experimental_pipeline = nullptr;
    WGPURenderPipeline water_pipelines[2][2]{}; // [experimental][blended]
    std::vector<WaterLayer> water_layers;
    glm::vec3 eye{};
    // The openRTS water: its pipelines ([experimental]), the wave map, the
    // sky probe (a black cube standing in until one is given), the clock,
    // the surface's height above the water level (the environment's topmost
    // layer, where RTS shows the water), this frame's draws.
    WGPUBindGroupLayout surface_layout = nullptr;
    WGPURenderPipeline surface_pipelines[2]{};
    WgpuTextureUploadResult waves;
    WGPUTextureView waves_view = nullptr;
    WGPUTexture blank_cube = nullptr;
    WGPUTextureView blank_cube_view = nullptr;
    WGPUTextureView sky_probe = nullptr;
    WGPUBindGroup surface_binding = nullptr;
    WGPUTextureView surface_binding_probe = nullptr;
    double water_clock = 0.0;
    float surface_height = 0.0f;
    std::vector<SurfaceDraw> surface_draws;
    WGPUBindGroup frame_effects = nullptr; // render()'s, for render_water()
    bool native_this_frame = false;
    std::size_t last_surface_draws = 0;
    ShadingPath shading = ShadingPath::rts_compatible;
    // The experimental path chosen in this run: tiles made with the rays'
    // data (with ray queries; upload()).
    bool ray_data = false;
    // Group 2 (SceneEffects), read by the experimental pipeline; a built-in
    // one with every effect off when none is given.
    WGPUBindGroupLayout effects_layout = nullptr;
    std::unique_ptr<SceneEffects> fallback_effects;
    // Depth only: a view-projection per slot and tile (dynamic offset).
    static constexpr std::uint32_t depth_slots = ModelRenderer::depth_slots; // as the models'
    WGPUBindGroupLayout depth_layout = nullptr;
    WGPURenderPipeline shadow_pipeline = nullptr;
    WGPURenderPipeline camera_depth_pipeline = nullptr;
    WGPURenderPipeline surfaces_pipeline = nullptr; // DepthPassKind::camera_surfaces
    WGPURenderPipeline pick_pipeline = nullptr; // the map editor's (DepthPassKind::pick)
    WGPUBuffer depth_buffer = nullptr;
    std::uint64_t depth_capacity = 0; // tiles a slot holds
    WGPUBindGroup depth_binding = nullptr;
    WGPUSampler sampler = nullptr;
    WgpuTextureUploadResult black;  // failed base texture: RTS draws with texture 0
    WgpuTextureUploadResult grey;   // missing microtexture: neutral under the * 2 detail blend
    WGPUTextureView black_view = nullptr;
    WGPUTextureView grey_view = nullptr;

    WGPUBuffer frame_buffer = nullptr;
    WGPUBuffer draw_buffer = nullptr;
    std::uint64_t draw_capacity = 0;
    WGPUBindGroup frame_binding = nullptr;

    std::shared_ptr<const core::Vfs> vfs;
    core::VirtualPath route;
    // MSTS tiles whose uncovered holes the log has had.
    std::set<TileKey> holes_told;
    formats::RoutePosition origin;
    int radius = 2;
    rts::Season season = rts::Season::summer;
    rts::Weather weather = rts::Weather::clear;

    std::map<TileKey, GpuTile> tiles;
    std::map<TileKey, std::future<TileJob>> tile_jobs;
    // openRTS's own tiles (made at the first one), the tiles the editor
    // gave (kept till reload_tile, also while the eye is away: drawn again
    // from here when it comes back; none for a tile given as none), the eye
    // in the render space.
    std::unique_ptr<detail::CdlodTerrain> cdlod;
    std::map<TileKey, std::shared_ptr<const assets::TerrainTile>> given_tiles;
    // Own tiles shown on this route: its MSTS tiles drawn as own too (read_tile).
    bool msts_as_own = false;
    std::set<TileKey> reload_tiles;
    formats::RoutePosition camera{}; // update()'s: the morph's eye
    WGPUTextureFormat target_format = WGPUTextureFormat_Undefined;

    // A tile's place in the render space.
    [[nodiscard]] glm::vec3 tile_offset(const TileKey& key) const {
        constexpr double size = formats::route_tile_size;
        return {static_cast<float>((key.first - origin.tile_x) * size - origin.x), static_cast<float>(-origin.y),
                static_cast<float>((key.second - origin.tile_z) * size - origin.z)};
    }
    // The morph's eye in the render space (as the origin is now).
    [[nodiscard]] glm::vec3 morph_eye() const {
        constexpr double size = formats::route_tile_size;
        return {static_cast<float>((camera.tile_x - origin.tile_x) * size + camera.x - origin.x), static_cast<float>(camera.y - origin.y),
                static_cast<float>((camera.tile_z - origin.tile_z) * size + camera.z - origin.z)};
    }
    std::map<TileKey, bool> failed_tiles;
    std::map<std::string, GpuTexture> textures; // by virtual path key
    std::map<std::pair<std::string, std::string>, WGPUBindGroup> materials;
    // Grows when they are let go: what holds one of them looks for it again.
    std::uint64_t materials_made = 1;
    std::vector<SeenSphere> seen_patches; // render()'s, kept between frames
    // openRTS's grass: the blades near the eye, their buffer, its pipelines
    // ([experimental] as the terrain's; the RTS path draws none).
    detail::GrassGrower grass;
    std::chrono::steady_clock::time_point grass_updated{}; // the last update_grass
    WGPUBuffer grass_buffer = nullptr;
    std::uint64_t grass_capacity = 0; // blades it holds
    std::uint32_t grass_count = 0;
    WGPURenderPipeline grass_pipeline = nullptr;
    std::size_t grass_drawn = 0;

    ~Impl() {
        cdlod.reset();
        if (grass_buffer) wgpuBufferRelease(grass_buffer);
        if (grass_pipeline) wgpuRenderPipelineRelease(grass_pipeline);
        for (auto& [_, job] : tile_jobs) {
            if (job.valid()) job.wait();
        }
        for (auto& [_, texture] : textures) {
            if (texture.decoding.valid()) texture.decoding.wait();
        }
        release_materials();
        for (auto& [_, ground] : ground_materials) {
            if (ground.loading.valid()) ground.loading.wait();
            if (ground.normal_view) wgpuTextureViewRelease(ground.normal_view);
            if (ground.orm_view) wgpuTextureViewRelease(ground.orm_view);
            if (ground.uniform) wgpuBufferRelease(ground.uniform);
        }
        if (flat_view) wgpuTextureViewRelease(flat_view);
        if (white_view) wgpuTextureViewRelease(white_view);
        if (plain_material) wgpuBufferRelease(plain_material);
#ifdef OPENRTS_HAS_RAY_QUERY
        detail::RayScene::get().remove_adder(this);
#endif
        for (auto& [_, tile] : tiles) release_tile(tile);
        for (auto& [_, texture] : textures) {
            if (texture.view) wgpuTextureViewRelease(texture.view);
        }
        if (frame_binding) wgpuBindGroupRelease(frame_binding);
        if (draw_buffer) wgpuBufferRelease(draw_buffer);
        if (frame_buffer) wgpuBufferRelease(frame_buffer);
        if (grey_view) wgpuTextureViewRelease(grey_view);
        if (black_view) wgpuTextureViewRelease(black_view);
        if (sampler) wgpuSamplerRelease(sampler);
        if (pipeline) wgpuRenderPipelineRelease(pipeline);
        if (experimental_pipeline) wgpuRenderPipelineRelease(experimental_pipeline);
        for (auto& pair : water_pipelines) {
            for (auto& water_pipeline : pair) {
                if (water_pipeline) wgpuRenderPipelineRelease(water_pipeline);
            }
        }
        for (auto& surface_pipeline : surface_pipelines) {
            if (surface_pipeline) wgpuRenderPipelineRelease(surface_pipeline);
        }
        if (surface_binding) wgpuBindGroupRelease(surface_binding);
        if (waves_view) wgpuTextureViewRelease(waves_view);
        if (blank_cube_view) wgpuTextureViewRelease(blank_cube_view);
        if (blank_cube) wgpuTextureRelease(blank_cube);
        if (surface_layout) wgpuBindGroupLayoutRelease(surface_layout);
        fallback_effects.reset();
        if (depth_binding) wgpuBindGroupRelease(depth_binding);
        if (depth_buffer) wgpuBufferRelease(depth_buffer);
        if (shadow_pipeline) wgpuRenderPipelineRelease(shadow_pipeline);
        if (camera_depth_pipeline) wgpuRenderPipelineRelease(camera_depth_pipeline);
        if (surfaces_pipeline) wgpuRenderPipelineRelease(surfaces_pipeline);
        if (pick_pipeline) wgpuRenderPipelineRelease(pick_pipeline);
        if (depth_layout) wgpuBindGroupLayoutRelease(depth_layout);
        if (effects_layout) wgpuBindGroupLayoutRelease(effects_layout);
        if (frame_layout) wgpuBindGroupLayoutRelease(frame_layout);
        if (material_layout) wgpuBindGroupLayoutRelease(material_layout);
    }

    static std::uint64_t tile_bytes(const GpuTile& tile) {
        std::uint64_t bytes = 0;
        for (const auto buffer : {tile.vertices, tile.indices, tile.water, tile.surface_vertices, tile.surface_indices})
            if (buffer) bytes += wgpuBufferGetSize(buffer);
        return bytes;
    }
    static void release_tile(GpuTile& tile) {
#ifdef OPENRTS_HAS_RAY_QUERY
        if (tile.blas) wgpuBlasRelease(tile.blas);
        auto& scene = detail::RayScene::get();
        if (tile.ray_normals != detail::RayScene::none) scene.release_normals(tile.ray_normals, tile.ray_normal_count);
        if (tile.ray_materials != detail::RayScene::none) scene.release_materials(tile.ray_materials, tile.ray_material_count);
        if (tile.ray_entry != 0) scene.release_entries(tile.ray_entry, 1);
#endif
        terrain_tile_bytes -= tile_bytes(tile);
        if (tile.surface_indices) wgpuBufferRelease(tile.surface_indices);
        if (tile.surface_vertices) wgpuBufferRelease(tile.surface_vertices);
        if (tile.water) wgpuBufferRelease(tile.water);
        if (tile.indices) wgpuBufferRelease(tile.indices);
        if (tile.vertices) wgpuBufferRelease(tile.vertices);
        tile = {};
    }

    void release_materials() {
        for (auto& [_, binding] : materials) {
            if (binding) wgpuBindGroupRelease(binding);
        }
        materials.clear();
        ++materials_made;
    }

    // Returns the texture view once decoded and uploaded; starts decoding on first use.
    [[nodiscard]] std::optional<WGPUTextureView> texture_view(const std::string& name, const WGPUTextureView fallback) {
        if (name.empty()) return fallback;
        const auto path = resolve_terrain_texture(*vfs, route, name, season, weather);
        if (!path) return fallback;
        return texture_view_at(path, fallback);
    }

    [[nodiscard]] std::optional<WGPUTextureView> texture_view_at(const std::optional<core::VirtualPath>& path, const WGPUTextureView fallback) {
        if (!path) return fallback;
        auto [it, inserted] = textures.try_emplace(path->key());
        auto& texture = it->second;
        if (inserted) {
            texture.path = path;
            texture.decoding = std::async(std::launch::async, [vfs = vfs, path = *path] { const core::LoadSlot load_slot; return assets::load_texture_image(*vfs, path); });
        }
        if (is_ready(texture.decoding)) {
            auto decoded = texture.decoding.get();
            if (decoded.ok()) {
                texture.texture = upload_rgba8_texture(
                    device,
                    {.width = decoded.image->width, .height = decoded.image->height, .pixels = &decoded.image->pixels,
                     .mips = &decoded.image->mips},
                    std::string(path->filename()));
                if (texture.texture.ok()) texture.view = wgpuTextureCreateView(texture.texture.texture.get(), nullptr);
#ifdef OPENRTS_HAS_RAY_QUERY
                if (ray_queries()) texture.mean = detail::linear_mean(decoded.image->width, decoded.image->height, decoded.image->pixels.data());
#endif
            }
            if (!texture.view) {
                texture.failed = true;
                std::cout << ui::trf("terrain texture '%s': %s", path->str().c_str(),
                                     decoded.ok() ? ui::tr("upload failed") : decoded.error.c_str())
                          << '\n';
            }
        }
        if (texture.view) return texture.view;
        if (texture.failed) return fallback;
        return std::nullopt;
    }

#ifdef OPENRTS_HAS_RAY_QUERY
    // A ground texture's mean in linear light once it is in (`fallback`'s
    // for a texture not found or failed: black for the base, the grey of
    // the micro texture's stand-in), none while it loads.
    [[nodiscard]] std::optional<glm::vec3> texture_mean(const std::string& name, const glm::vec3 fallback) {
        if (name.empty()) return fallback;
        const auto path = resolve_terrain_texture(*vfs, route, name, season, weather);
        if (!path) return fallback;
        if (!texture_view_at(path, nullptr)) return std::nullopt;
        const auto it = textures.find(path->key());
        if (it == textures.end() || it->second.failed || !it->second.view) return fallback;
        return it->second.mean;
    }

    // The surface a tile's rays meet: each patch's material (as terrain.wgsl
    // draws it: to_linear(base * micro * 2), taken as the means' product,
    // 2^2.2 the factor in linear light) and its entry; tried each build till
    // its textures are in.
    void make_ray_surface(const TileKey& key, GpuTile& tile) {
        if (tile.ray_surface_tried || tile.ray_normals == detail::RayScene::none || tile.patches.empty()) return;
        constexpr float doubled = 4.594794f; // 2^2.2
        const glm::vec3 micro_grey{0.2158605f}; // the grey stand-in's 128 in linear light
        std::vector<std::uint32_t> words;
        words.reserve(tile.patches.size() * 4);
        // An own tile of painted layers alone: their colours by their weights.
        std::optional<std::vector<glm::vec3>> layers;
        if (tile.own && cdlod) {
            const auto own = cdlod->tile(key);
            if (own && !own->layers.empty() && own->patches.empty()) {
                layers = cdlod->layer_albedo(key);
                if (!layers || layers->size() != tile.patches.size()) return; // still loading: next build
            }
        }
        for (std::size_t p = 0; p < tile.patches.size(); ++p) {
            const auto& patch = tile.patches[p];
            glm::vec3 albedo{0.0f};
            if (layers) {
                albedo = glm::min((*layers)[p], glm::vec3{0.95f});
            } else {
                const auto base = texture_mean(patch.texture, glm::vec3{0.0f});
                const auto micro = texture_mean(patch.microtexture, micro_grey);
                if (!base || !micro) return; // still loading: next build
                albedo = glm::min(*base * *micro * doubled, glm::vec3{0.95f});
            }
            auto packed = detail::pack_hit_material(albedo, glm::vec3{0.0f});
            packed[3] = 1u;
            words.insert(words.end(), packed.begin(), packed.end());
        }
        tile.ray_surface_tried = true;
        auto& scene = detail::RayScene::get();
        const auto first = scene.add_materials(device, words.data(), tile.patches.size());
        if (!first) return;
        tile.ray_materials = *first;
        tile.ray_material_count = static_cast<std::uint32_t>(tile.patches.size());
        const std::uint32_t entry[detail::RayScene::entry_words] = {
            0u, detail::RayScene::opaque_layer, 0u, 0u, tile.ray_normals, tile.ray_materials, tile.ray_patch_triangles, 0u};
        if (const auto at = scene.add_entries(device, entry, 1)) tile.ray_entry = *at;
    }

    // The tiles' materials for the rays made again (another season or
    // weather: other textures); their normals stay.
    void forget_ray_surfaces() {
        auto& scene = detail::RayScene::get();
        for (auto& [_, tile] : tiles) {
            if (tile.ray_materials != detail::RayScene::none) scene.release_materials(tile.ray_materials, tile.ray_material_count);
            if (tile.ray_entry != 0) scene.release_entries(tile.ray_entry, 1);
            tile.ray_materials = detail::RayScene::none;
            tile.ray_material_count = 0;
            tile.ray_entry = 0;
            tile.ray_surface_tried = false;
        }
    }
#endif

    // A ground texture's material once loaded (nullptr while it loads; one
    // with nothing for a texture that is not found or has no file).
    [[nodiscard]] const GroundMaterial* ground_material(const std::string& name) {
        static const GroundMaterial none{.ready = true};
        if (name.empty()) return &none;
        const auto path = resolve_terrain_texture(*vfs, route, name, season, weather);
        if (!path) return &none;
        auto [it, inserted] = ground_materials.try_emplace(path->key());
        auto& ground = it->second;
        if (inserted) ground.loading = std::async(std::launch::async, [vfs = vfs, path = *path] { const core::LoadSlot load_slot; return load_terrain_material(*vfs, path); });
        if (ground.ready) return &ground;
        if (!is_ready(ground.loading)) return nullptr;
        const auto asset = core::guarded_job([&] { return ground.loading.get(); }, [](const std::string&) { return TerrainMaterialAsset{}; });
        ground.ready = true;
        if (!asset.found) return &ground;
        const auto upload = [&](const std::shared_ptr<const formats::AceDecodeResult>& image, WgpuTextureUploadResult& texture,
                                WGPUTextureView& view, const char* what) {
            if (!image || !image->ok()) return;
            texture = upload_rgba8_texture(device,
                                           {.width = image->image->width, .height = image->image->height, .pixels = &image->image->pixels,
                                            .mips = &image->image->mips},
                                           std::string(path->filename()) + what);
            if (texture.ok()) view = wgpuTextureCreateView(texture.texture.get(), nullptr);
        };
        upload(asset.normal, ground.normal, ground.normal_view, " normal");
        upload(asset.orm, ground.orm, ground.orm_view, " orm");
        const auto& m = asset.material;
        GroundMaterialUniform u;
        u.factors[0] = m.roughness;
        u.factors[1] = m.metallic;
        u.factors[2] = m.reflectance;
        u.factors[3] = m.specular;
        u.extra[0] = m.normal_strength;
        u.extra[1] = m.ao_strength;
        u.extra[2] = ground.normal_view ? 1.0f : 0.0f;
        u.extra[3] = 1.0f;
        ground.uniform = create_buffer(device, WGPUBufferUsage_Uniform, sizeof(u), &u);
        return &ground;
    }

    // A water layer's material: its texture and the neutral grey detail.
    [[nodiscard]] WGPUBindGroup water_material(const WaterLayer& layer) {
        const auto key = std::pair{std::string("water:") + (layer.texture ? layer.texture->key() : std::string()), std::string()};
        if (const auto it = materials.find(key); it != materials.end()) return it->second;
        const auto base = texture_view_at(layer.texture, black_view);
        if (!base) return nullptr;
        std::array<WGPUBindGroupEntry, 6> entries{};
        entries[0].binding = 0;
        entries[0].textureView = *base;
        entries[1].binding = 1;
        entries[1].textureView = grey_view;
        entries[2].binding = 2;
        entries[2].sampler = sampler;
        entries[3].binding = 3;
        entries[3].textureView = flat_view;
        entries[4].binding = 4;
        entries[4].textureView = white_view;
        entries[5].binding = 5;
        entries[5].buffer = plain_material;
        entries[5].size = sizeof(GroundMaterialUniform);
        const WGPUBindGroupDescriptor descriptor{.layout = material_layout, .entryCount = entries.size(), .entries = entries.data()};
        const auto binding = wgpuDeviceCreateBindGroup(device, &descriptor);
        materials.emplace(key, binding);
        return binding;
    }

    [[nodiscard]] WGPUBindGroup material(const TerrainPatchMesh& patch) {
        const auto key = std::pair{patch.texture, patch.microtexture};
        if (const auto it = materials.find(key); it != materials.end()) return it->second;

        const auto base = texture_view(patch.texture, black_view);
        const auto micro = texture_view(patch.microtexture, grey_view);
        if (!base || !micro) return nullptr; // still decoding
        const auto* ground = ground_material(patch.texture);
        if (!ground) return nullptr; // its material still loading

        std::array<WGPUBindGroupEntry, 6> entries{};
        entries[0].binding = 0;
        entries[0].textureView = *base;
        entries[1].binding = 1;
        entries[1].textureView = *micro;
        entries[2].binding = 2;
        entries[2].sampler = sampler;
        entries[3].binding = 3;
        entries[3].textureView = ground->normal_view ? ground->normal_view : flat_view;
        entries[4].binding = 4;
        entries[4].textureView = ground->orm_view ? ground->orm_view : white_view;
        entries[5].binding = 5;
        entries[5].buffer = ground->uniform ? ground->uniform : plain_material;
        entries[5].size = sizeof(GroundMaterialUniform);
        const WGPUBindGroupDescriptor descriptor{
            .layout = material_layout,
            .entryCount = entries.size(),
            .entries = entries.data(),
        };
        const auto binding = wgpuDeviceCreateBindGroup(device, &descriptor);
        materials.emplace(key, binding);
        return binding;
    }

    void ensure_draw_capacity(const std::uint64_t count) {
        if (count <= draw_capacity && draw_buffer) return;
        auto capacity = (std::max)(draw_capacity, std::uint64_t{32});
        while (capacity < count) capacity *= 2;

        if (frame_binding) wgpuBindGroupRelease(frame_binding);
        if (draw_buffer) wgpuBufferRelease(draw_buffer);
        draw_buffer = create_buffer(device, WGPUBufferUsage_Uniform, capacity * draw_uniform_stride);
        draw_capacity = capacity;

        std::array<WGPUBindGroupEntry, 2> entries{};
        entries[0].binding = 0;
        entries[0].buffer = draw_buffer;
        entries[0].size = sizeof(DrawUniform);
        entries[1].binding = 1;
        entries[1].buffer = frame_buffer;
        entries[1].size = sizeof(FrameUniform);
        const WGPUBindGroupDescriptor descriptor{
            .layout = frame_layout,
            .entryCount = entries.size(),
            .entries = entries.data(),
        };
        frame_binding = wgpuDeviceCreateBindGroup(device, &descriptor);
    }

    void ensure_depth_capacity(const std::uint64_t tiles_count) {
        if (depth_buffer && tiles_count <= depth_capacity) return;
        auto capacity = (std::max)(depth_capacity, std::uint64_t{32});
        while (capacity < tiles_count) capacity *= 2;
        if (depth_binding) wgpuBindGroupRelease(depth_binding);
        if (depth_buffer) wgpuBufferRelease(depth_buffer);
        depth_buffer = create_buffer(device, WGPUBufferUsage_Uniform, capacity * depth_slots * draw_uniform_stride);
        depth_capacity = capacity;
        const WGPUBindGroupEntry entry{.binding = 0, .buffer = depth_buffer, .size = sizeof(DrawUniform)};
        const WGPUBindGroupDescriptor descriptor{.layout = depth_layout, .entryCount = 1, .entries = &entry};
        depth_binding = wgpuDeviceCreateBindGroup(device, &descriptor);
    }

    // The CDLOD side, made at the first own tile; false when it cannot be.
    bool ensure_cdlod() {
        if (cdlod) return cdlod->ready();
        cdlod = std::make_unique<detail::CdlodTerrain>(
            device, target_format,
            detail::CdlodTerrain::Layouts{.material = material_layout, .frame = frame_layout, .effects = effects_layout, .depth = depth_layout},
            vfs, route);
        cdlod->set_conditions(season, weather);
        if (!cdlod->ready()) std::cout << ui::tr("terrain: the own tiles' renderer could not be made (their MSTS tiles drawn)") << '\n';
        return cdlod->ready();
    }

    void upload(TileJob&& job) {
        auto& mesh = job.mesh;
        const TileKey key{mesh.tile_x, mesh.tile_z};
        if (!job.notes.empty() && holes_told.insert(key).second) {
            for (const auto& note : job.notes) std::cout << note << '\n';
        }
        if (job.own && !ensure_cdlod()) {
            // The own tile's renderer failed: the MSTS tile, if there is one.
            job = TileJob{.mesh = build_terrain_tile_mesh(*vfs, route.resolve(std::string_view("TILES")).value_or(route), key.first, key.second)};
        }
        if (!mesh.ok()) {
            failed_tiles[key] = true;
            // A tile read again and gone (its files deleted).
            if (const auto old = tiles.find(key); old != tiles.end()) {
                release_tile(old->second);
                tiles.erase(old);
                grass.remove_tile(key.first, key.second);
            }
            if (cdlod) cdlod->remove_tile(key);
            return;
        }
        const bool own = static_cast<bool>(job.own);
        // The first own tile: the MSTS ones drawn read again as own.
        if (own && !msts_as_own) {
            msts_as_own = true;
            for (const auto& [other, drawn] : tiles)
                if (!drawn.own && other != key) reload_tiles.insert(other);
        }
        // The grass on the mesh (an own tile's: its samples 8 m apart).
        if (own) {
            cdlod->add_tile(job.own);
        } else if (cdlod) {
            cdlod->remove_tile(key);
        }
        grass.add_tile(mesh);
        GpuTile tile;
        tile.own = own;
        WGPUBufferUsage rays = WGPUBufferUsage_None;
#ifdef OPENRTS_HAS_RAY_QUERY
        // The rays' mesh, BLAS and surface once the experimental path was
        // chosen (the editor's tiles at once: they are not read again); a
        // tile made before then is read again then (update()). On the RTS
        // path alone a 4 GB card kept them for nothing: 384 MB of 2.4 GB at
        // Uspensk (2026-12-15).
        if (ray_queries() && (ray_data || given_tiles.contains(key))) rays = WGPUBufferUsage_BlasInput;
        tile.rays_left_out = ray_queries() && rays == WGPUBufferUsage_None;
#endif
        // An own tile's mesh is the rays' alone.
        if (!own || rays != WGPUBufferUsage_None) {
            tile.vertices = create_buffer(device, WGPUBufferUsage_Vertex | rays, mesh.vertices.size() * sizeof(TerrainVertex),
                                          mesh.vertices.data());
            tile.indices = create_buffer(device, WGPUBufferUsage_Index | rays, mesh.indices.size() * sizeof(std::uint32_t),
                                         mesh.indices.data());
        }
#ifdef OPENRTS_HAS_RAY_QUERY
        // The ground in the ray scene: the tile's whole mesh, built now.
        if (rays && tile.vertices && tile.indices && mesh.indices.size() >= 3) {
            const WGPUBlasTriangleGeometrySize size{
                .vertexFormat = WGPUVertexFormat_Float32x3,
                .vertexCount = static_cast<std::uint32_t>(mesh.vertices.size()),
                .indexFormat = WGPUIndexFormat_Uint32,
                .indexCount = static_cast<std::uint32_t>(mesh.indices.size()),
                .flags = WGPUAccelerationStructureGeometryFlag_Opaque,
            };
            const WGPUBlasDescriptor descriptor{
                .label = {.data = "terrain tile", .length = WGPU_STRLEN},
                .flags = WGPUAccelerationStructureFlag_PreferFastTrace,
                .updateMode = WGPUAccelerationStructureUpdateMode_Build,
                .geometryCount = 1,
                .geometries = &size,
            };
            tile.blas = wgpuDeviceCreateBlas(device, &descriptor);
            if (tile.blas) {
                const WGPUBlasTriangleGeometry geometry{
                    .size = size,
                    .vertexBuffer = tile.vertices,
                    .firstVertex = 0,
                    .vertexStride = sizeof(TerrainVertex),
                    .indexBuffer = tile.indices,
                };
                detail::RayScene::get().build_blas(device, {.blas = tile.blas, .geometryCount = 1, .geometries = &geometry});
                // Its triangles' normals (the tile's own space: its instance
                // only moves it); a patch's triangles in a row, as many each.
                std::vector<std::uint32_t> normals(mesh.indices.size() / 3);
                for (std::size_t t = 0; t < normals.size(); ++t) {
                    glm::vec3 corner[3]{};
                    for (std::size_t k = 0; k < 3; ++k) {
                        const auto v = mesh.indices[t * 3 + k];
                        if (v < mesh.vertices.size())
                            corner[k] = {mesh.vertices[v].position[0], mesh.vertices[v].position[1], mesh.vertices[v].position[2]};
                    }
                    normals[t] = detail::pack_hit_normal(glm::cross(corner[1] - corner[0], corner[2] - corner[0]));
                }
                const bool even = !mesh.patches.empty() && std::all_of(mesh.patches.begin(), mesh.patches.end(), [&](const auto& p) {
                    return p.index_count == mesh.patches.front().index_count;
                });
                if (even && mesh.patches.front().index_count >= 3) {
                    if (const auto first = detail::RayScene::get().add_normals(device, normals.data(), normals.size())) {
                        tile.ray_normals = *first;
                        tile.ray_normal_count = static_cast<std::uint32_t>(normals.size());
                        tile.ray_patch_triangles = mesh.patches.front().index_count / 3;
                    }
                }
            }
        }
#endif
        tile.patches = std::move(mesh.patches);
        if (!mesh.water.empty()) {
            tile.water = create_buffer(device, WGPUBufferUsage_Vertex, mesh.water.size() * sizeof(TerrainWaterVertex), mesh.water.data());
            tile.water_vertices = static_cast<std::uint32_t>(mesh.water.size());
        }
        if (!mesh.water_surface_indices.empty()) {
            tile.surface_vertices = create_buffer(device, WGPUBufferUsage_Vertex,
                                                  mesh.water_surface.size() * sizeof(TerrainWaterSurfaceVertex), mesh.water_surface.data());
            tile.surface_indices = create_buffer(device, WGPUBufferUsage_Index, mesh.water_surface_indices.size() * sizeof(std::uint32_t),
                                                 mesh.water_surface_indices.data());
            tile.surface_index_count = static_cast<std::uint32_t>(mesh.water_surface_indices.size());
        }
        terrain_tile_bytes += tile_bytes(tile);
        if (const auto old = tiles.find(key); old != tiles.end()) release_tile(old->second);
        tiles[key] = std::move(tile);
    }

    // The openRTS water's group 0: the wave map, the sky probe (or the
    // blank cube), the sampler; made again when the probe changes.
    [[nodiscard]] WGPUBindGroup water_surface_binding() {
        const auto probe = sky_probe ? sky_probe : blank_cube_view;
        if (surface_binding && surface_binding_probe == probe) return surface_binding;
        if (surface_binding) wgpuBindGroupRelease(surface_binding);
        surface_binding = nullptr;
        if (!surface_layout || !waves_view || !probe) return nullptr;
        std::array<WGPUBindGroupEntry, 3> entries{};
        entries[0].binding = 0;
        entries[0].textureView = waves_view;
        entries[1].binding = 1;
        entries[1].textureView = probe;
        entries[2].binding = 2;
        entries[2].sampler = sampler;
        const WGPUBindGroupDescriptor descriptor{.layout = surface_layout, .entryCount = entries.size(), .entries = entries.data()};
        surface_binding = wgpuDeviceCreateBindGroup(device, &descriptor);
        surface_binding_probe = probe;
        return surface_binding;
    }

    // The openRTS water is drawn this frame instead of the layers.
    [[nodiscard]] bool native_active() const {
        return native_water() && season != rts::Season::winter && surface_pipelines[0] && surface_pipelines[1] && waves_view
               && blank_cube_view;
    }
};

namespace {

[[nodiscard]] WGPUBindGroupLayout create_material_layout(const WGPUDevice device) {
    std::array<WGPUBindGroupLayoutEntry, 6> entries{};
    for (std::uint32_t i : {0u, 1u, 3u, 4u}) {
        entries[i].binding = i;
        entries[i].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment; // the grass tests its ground in the vertex shader
        entries[i].texture.sampleType = WGPUTextureSampleType_Float;
        entries[i].texture.viewDimension = WGPUTextureViewDimension_2D;
    }
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[2].sampler.type = WGPUSamplerBindingType_Filtering;
    // The ground's material (normal map 3, ORM 4, its numbers 5).
    entries[5].binding = 5;
    entries[5].visibility = WGPUShaderStage_Fragment;
    entries[5].buffer.type = WGPUBufferBindingType_Uniform;
    entries[5].buffer.minBindingSize = sizeof(GroundMaterialUniform);
    const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
    return wgpuDeviceCreateBindGroupLayout(device, &descriptor);
}

[[nodiscard]] WGPUBindGroupLayout create_frame_layout(const WGPUDevice device) {
    std::array<WGPUBindGroupLayoutEntry, 2> entries{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment; // the openRTS water reads it in both
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[0].buffer.hasDynamicOffset = true;
    entries[0].buffer.minBindingSize = sizeof(DrawUniform);
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[1].buffer.type = WGPUBufferBindingType_Uniform;
    entries[1].buffer.minBindingSize = sizeof(FrameUniform);
    const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
    return wgpuDeviceCreateBindGroupLayout(device, &descriptor);
}

[[nodiscard]] WGPURenderPipeline create_depth_pipeline(const WGPUDevice device, const WGPUPipelineLayout layout, const WGPUShaderModule shader,
                                                       const bool shadow, const bool pick = false, const bool surfaces = false) {
    const WGPUVertexAttribute attribute{.format = WGPUVertexFormat_Float32x3, .offset = offsetof(TerrainVertex, position), .shaderLocation = 0};
    const WGPUVertexBufferLayout vertex_layout{
        .stepMode = WGPUVertexStepMode_Vertex,
        .arrayStride = sizeof(TerrainVertex),
        .attributeCount = 1,
        .attributes = &attribute,
    };
    constexpr WGPUStencilFaceState keep{
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = WGPUStencilOperation_Keep,
    };
    const WGPUDepthStencilState depth{
        .format = depth_format,
        .depthWriteEnabled = WGPUOptionalBool_True,
        .depthCompare = shadow ? WGPUCompareFunction_LessEqual : depth_nearer_or_equal,
        .stencilFront = keep,
        .stencilBack = keep,
        .stencilReadMask = ~0u,
        .stencilWriteMask = ~0u,
        .depthBias = shadow ? 2 : 0,
        .depthBiasSlopeScale = shadow ? 2.0f : 0.0f,
        .depthBiasClamp = 0.0f,
    };
    // The map editor's pick: the ground's id (pick_terrain); the camera's
    // pass with the surfaces (DepthPassKind::camera_surfaces): none traced.
    const WGPUColorTargetState id_target{.format = pick ? pick_format : surfaces_format, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState id_fragment{
        .module = shader, .entryPoint = wgsl_name(pick ? "fs_pick" : "fs_surfaces"), .targetCount = 1, .targets = &id_target};
    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_depth"), .bufferCount = 1, .buffers = &vertex_layout},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .depthStencil = &depth,
        .multisample = {.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false},
        .fragment = pick || surfaces ? &id_fragment : nullptr,
    };
    return wgpuDeviceCreateRenderPipeline(device, &descriptor);
}

[[nodiscard]] WGPURenderPipeline create_pipeline(const WGPUDevice device,
                                                 const WGPUPipelineLayout layout,
                                                 const WGPUShaderModule shader,
                                                 const WGPUTextureFormat target_format, const bool experimental) {
    const std::array<WGPUVertexAttribute, 3> attributes{{
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(TerrainVertex, position), .shaderLocation = 0},
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(TerrainVertex, normal), .shaderLocation = 1},
        {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(TerrainVertex, uv), .shaderLocation = 2},
    }};
    const WGPUVertexBufferLayout vertex_layout{
        .stepMode = WGPUVertexStepMode_Vertex,
        .arrayStride = sizeof(TerrainVertex),
        .attributeCount = attributes.size(),
        .attributes = attributes.data(),
    };
    constexpr WGPUStencilFaceState keep_stencil{
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = WGPUStencilOperation_Keep,
    };
    // RTS terrain: depth test GL_LEQUAL with writes, blend and alpha test off.
    // The new renderer's comes after the solid models (ground_after_models):
    // at the same depth they stay, as they did when drawn over it.
    const WGPUDepthStencilState depth{
        .format = depth_format,
        .depthWriteEnabled = WGPUOptionalBool_True,
        .depthCompare = experimental ? depth_nearer : depth_nearer_or_equal,
        .stencilFront = keep_stencil,
        .stencilBack = keep_stencil,
        .stencilReadMask = ~0u,
        .stencilWriteMask = ~0u,
    };
    const WGPUColorTargetState target{.format = target_format, .writeMask = WGPUColorWriteMask_All};
    const std::array<WGPUConstantEntry, 2> constants{{
        {.key = wgsl_name("experimental"), .value = experimental ? 1.0 : 0.0},
        {.key = wgsl_name("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
    }};
    const WGPUFragmentState fragment{
        .module = shader,
        .entryPoint = wgsl_name("fs_main"),
        .constantCount = constants.size(),
        .constants = constants.data(),
        .targetCount = 1,
        .targets = &target,
    };
    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {
            .module = shader,
            .entryPoint = wgsl_name("vs_main"),
            .bufferCount = 1,
            .buffers = &vertex_layout,
        },
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .depthStencil = &depth,
        .multisample = scene_multisample(),
        .fragment = &fragment,
    };
    return wgpuDeviceCreateRenderPipeline(device, &descriptor);
}

// The grass (docs/grass.md): the terrain's fragment shader, its blades from
// an instance buffer (GrassInstance), both faces drawn.
[[nodiscard]] WGPURenderPipeline create_grass_pipeline(const WGPUDevice device, const WGPUPipelineLayout layout,
                                                       const WGPUShaderModule shader, const WGPUTextureFormat target_format) {
    const std::array<WGPUVertexAttribute, 2> attributes{{
        {.format = WGPUVertexFormat_Float32x4, .offset = 0, .shaderLocation = 6},
        {.format = WGPUVertexFormat_Float32x4, .offset = 16, .shaderLocation = 7},
    }};
    const WGPUVertexBufferLayout vertex_layout{
        .stepMode = WGPUVertexStepMode_Instance,
        .arrayStride = sizeof(detail::GrassInstance),
        .attributeCount = attributes.size(),
        .attributes = attributes.data(),
    };
    constexpr WGPUStencilFaceState keep_stencil{
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = WGPUStencilOperation_Keep,
    };
    const WGPUDepthStencilState depth{
        .format = depth_format,
        .depthWriteEnabled = WGPUOptionalBool_True,
        .depthCompare = depth_nearer_or_equal,
        .stencilFront = keep_stencil,
        .stencilBack = keep_stencil,
        .stencilReadMask = ~0u,
        .stencilWriteMask = ~0u,
    };
    const WGPUColorTargetState target{.format = target_format, .writeMask = WGPUColorWriteMask_All};
    const std::array<WGPUConstantEntry, 2> constants{{
        {.key = wgsl_name("experimental"), .value = 1.0},
        {.key = wgsl_name("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
    }};
    const WGPUFragmentState fragment{
        .module = shader,
        .entryPoint = wgsl_name("fs_grass"),
        .constantCount = constants.size(),
        .constants = constants.data(),
        .targetCount = 1,
        .targets = &target,
    };
    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_grass"), .bufferCount = 1, .buffers = &vertex_layout},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList, .cullMode = WGPUCullMode_None},
        .depthStencil = &depth,
        .multisample = scene_multisample(),
        .fragment = &fragment,
    };
    return wgpuDeviceCreateRenderPipeline(device, &descriptor);
}

// A water layer (RTS 0x4A2144): depth test GL_LEQUAL with writes; the
// blend shaders laid over by alpha, the others drawn opaque.
[[nodiscard]] WGPURenderPipeline create_water_pipeline(const WGPUDevice device, const WGPUPipelineLayout layout, const WGPUShaderModule shader,
                                                       const WGPUTextureFormat target_format, const bool experimental, const bool blended) {
    const std::array<WGPUVertexAttribute, 3> attributes{{
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(TerrainWaterVertex, position), .shaderLocation = 0},
        {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(TerrainWaterVertex, patch), .shaderLocation = 1},
        {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(TerrainWaterVertex, corner), .shaderLocation = 2},
    }};
    const WGPUVertexBufferLayout vertex_layout{
        .stepMode = WGPUVertexStepMode_Vertex,
        .arrayStride = sizeof(TerrainWaterVertex),
        .attributeCount = attributes.size(),
        .attributes = attributes.data(),
    };
    constexpr WGPUStencilFaceState keep_stencil{
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = WGPUStencilOperation_Keep,
    };
    const WGPUDepthStencilState depth{
        .format = depth_format,
        .depthWriteEnabled = WGPUOptionalBool_True,
        .depthCompare = depth_nearer_or_equal,
        .stencilFront = keep_stencil,
        .stencilBack = keep_stencil,
        .stencilReadMask = ~0u,
        .stencilWriteMask = ~0u,
    };
    const WGPUBlendState over{
        .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_SrcAlpha, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
        .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
    };
    const WGPUColorTargetState target{.format = target_format, .blend = blended ? &over : nullptr, .writeMask = WGPUColorWriteMask_All};
    const std::array<WGPUConstantEntry, 2> constants{{
        {.key = wgsl_name("experimental"), .value = experimental ? 1.0 : 0.0},
        {.key = wgsl_name("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
    }};
    const WGPUFragmentState fragment{
        .module = shader,
        .entryPoint = wgsl_name("fs_main"),
        .constantCount = constants.size(),
        .constants = constants.data(),
        .targetCount = 1,
        .targets = &target,
    };
    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_water"), .bufferCount = 1, .buffers = &vertex_layout},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .depthStencil = &depth,
        .multisample = scene_multisample(),
        .fragment = &fragment,
    };
    return wgpuDeviceCreateRenderPipeline(device, &descriptor);
}

// The openRTS water: laid over by alpha, depth tested and written (what is
// translucent and drawn later stays behind it), both faces.
[[nodiscard]] WGPURenderPipeline create_water_surface_pipeline(const WGPUDevice device, const WGPUPipelineLayout layout,
                                                               const WGPUShaderModule shader, const WGPUTextureFormat target_format,
                                                               const bool experimental) {
    const std::array<WGPUVertexAttribute, 2> attributes{{
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(TerrainWaterSurfaceVertex, position), .shaderLocation = 0},
        {.format = WGPUVertexFormat_Float32, .offset = offsetof(TerrainWaterSurfaceVertex, depth), .shaderLocation = 1},
    }};
    const WGPUVertexBufferLayout vertex_layout{
        .stepMode = WGPUVertexStepMode_Vertex,
        .arrayStride = sizeof(TerrainWaterSurfaceVertex),
        .attributeCount = attributes.size(),
        .attributes = attributes.data(),
    };
    constexpr WGPUStencilFaceState keep_stencil{
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = WGPUStencilOperation_Keep,
    };
    const WGPUDepthStencilState depth{
        .format = depth_format,
        .depthWriteEnabled = WGPUOptionalBool_True,
        .depthCompare = depth_nearer_or_equal,
        .stencilFront = keep_stencil,
        .stencilBack = keep_stencil,
        .stencilReadMask = ~0u,
        .stencilWriteMask = ~0u,
    };
    const WGPUBlendState over{
        .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_SrcAlpha, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
        .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
    };
    const WGPUColorTargetState target{.format = target_format, .blend = &over, .writeMask = WGPUColorWriteMask_All};
    const std::array<WGPUConstantEntry, 2> constants{{
        {.key = wgsl_name("experimental"), .value = experimental ? 1.0 : 0.0},
        {.key = wgsl_name("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
    }};
    const WGPUFragmentState fragment{
        .module = shader,
        .entryPoint = wgsl_name("fs_surface"),
        .constantCount = constants.size(),
        .constants = constants.data(),
        .targetCount = 1,
        .targets = &target,
    };
    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_surface"), .bufferCount = 1, .buffers = &vertex_layout},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .depthStencil = &depth,
        .multisample = scene_multisample(),
        .fragment = &fragment,
    };
    return wgpuDeviceCreateRenderPipeline(device, &descriptor);
}

// The openRTS water's group 0: the wave map (2D), the sky probe (cube), a
// filtering sampler.
[[nodiscard]] WGPUBindGroupLayout create_water_surface_layout(const WGPUDevice device) {
    std::array<WGPUBindGroupLayoutEntry, 3> entries{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Fragment;
    entries[0].texture.sampleType = WGPUTextureSampleType_Float;
    entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Fragment;
    entries[1].texture.sampleType = WGPUTextureSampleType_Float;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_Cube;
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Fragment;
    entries[2].sampler.type = WGPUSamplerBindingType_Filtering;
    const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
    return wgpuDeviceCreateBindGroupLayout(device, &descriptor);
}

} // namespace

TerrainRenderer::TerrainRenderer(const WGPUDevice device,
                                 const WGPUTextureFormat target_format,
                                 std::shared_ptr<const core::Vfs> vfs,
                                 core::VirtualPath route,
                                 const formats::RoutePosition origin,
                                 const int radius)
    : impl_(std::make_unique<Impl>()) {
    impl_->device = device;
#ifdef OPENRTS_HAS_RAY_QUERY
    // The ground's tiles in each build of the ray scene, as they are then.
    if (ray_queries()) {
        detail::RayScene::get().set_adder(impl_.get(), [impl = impl_.get()](detail::RayScene& scene) {
            if (!ray_scene_wanted()) return;
            constexpr double size = formats::route_tile_size;
            for (auto& [key, tile] : impl->tiles) {
                if (!tile.blas) continue;
                impl->make_ray_surface(key, tile);
                glm::mat4 place{1.0f};
                place[3] = glm::vec4{static_cast<float>((key.first - impl->origin.tile_x) * size - impl->origin.x),
                                     static_cast<float>(-impl->origin.y),
                                     static_cast<float>((key.second - impl->origin.tile_z) * size - impl->origin.z), 1.0f};
                // An own tile is drawn by its 2 m cells, its rays' mesh has
                // 8 m ones: by the heights' 1 cm step the ground drawn lies
                // up to a centimetre under it. A shadow's ray starts a
                // millimetre off near the eye (shadow_start): the ground
                // would shade itself in patches, so the rays' lies lower.
                if (tile.own) place[3].y -= 0.03f;
                scene.add(tile.blas, place, tile.ray_entry);
            }
        });
    }
#endif
    impl_->vfs = std::move(vfs);
    impl_->route = std::move(route);
    impl_->origin = origin;
    impl_->radius = (std::max)(radius, 0);
    impl_->target_format = target_format;
    impl_->material_layout = create_material_layout(device);
    impl_->frame_layout = create_frame_layout(device);
    impl_->frame_buffer = create_buffer(device, WGPUBufferUsage_Uniform, sizeof(FrameUniform));

    const WGPUSamplerDescriptor sampler{
        .addressModeU = WGPUAddressMode_Repeat,
        .addressModeV = WGPUAddressMode_Repeat,
        .addressModeW = WGPUAddressMode_Repeat,
        .magFilter = WGPUFilterMode_Linear,
        .minFilter = WGPUFilterMode_Linear,
        .mipmapFilter = WGPUMipmapFilterMode_Linear,
        .lodMaxClamp = 32.0f,
        .maxAnisotropy = max_anisotropy,
    };
    impl_->sampler = wgpuDeviceCreateSampler(device, &sampler);

    static const std::vector<std::uint8_t> black_pixel{0, 0, 0, 255};
    static const std::vector<std::uint8_t> grey_pixel{128, 128, 128, 255};
    impl_->black = upload_rgba8_texture(device, {.width = 1, .height = 1, .pixels = &black_pixel}, "terrain-black");
    impl_->grey = upload_rgba8_texture(device, {.width = 1, .height = 1, .pixels = &grey_pixel}, "terrain-grey");
    if (impl_->black.ok()) impl_->black_view = wgpuTextureCreateView(impl_->black.texture.get(), nullptr);
    if (impl_->grey.ok()) impl_->grey_view = wgpuTextureCreateView(impl_->grey.texture.get(), nullptr);
    static const std::vector<std::uint8_t> flat_pixel{128, 128, 255, 255};
    static const std::vector<std::uint8_t> white_pixel{255, 255, 255, 255};
    impl_->flat = upload_rgba8_texture(device, {.width = 1, .height = 1, .pixels = &flat_pixel}, "terrain-flat");
    impl_->white = upload_rgba8_texture(device, {.width = 1, .height = 1, .pixels = &white_pixel}, "terrain-white");
    if (impl_->flat.ok()) impl_->flat_view = wgpuTextureCreateView(impl_->flat.texture.get(), nullptr);
    if (impl_->white.ok()) impl_->white_view = wgpuTextureCreateView(impl_->white.texture.get(), nullptr);
    {
        const GroundMaterialUniform plain;
        impl_->plain_material = create_buffer(device, WGPUBufferUsage_Uniform, sizeof(plain), &plain);
    }

    // One module for both paths (the `experimental` override): both read
    // the effects (group 2), so both layouts have it.
    const auto shader_code = std::string(detail::shader_code("common/light_shapes")) + detail::shader_code("common/effects_struct") + detail::shader_code("common/mist") + detail::shader_code("common/effects_main") + detail::wet_code() + detail::ray_shadow_code() + detail::shader_code("common/fog_ring") + detail::shader_code("common/pbr") + detail::shader_code("terrain/terrain");
    const WGPUShaderSourceWGSL source{
        .chain = {.sType = WGPUSType_ShaderSourceWGSL},
        .code = {.data = shader_code.data(), .length = shader_code.size()},
    };
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
    const auto shader = detail::create_own_shader_module(device, &shader_descriptor);
    impl_->effects_layout = create_scene_effects_layout(device);
    const std::array<WGPUBindGroupLayout, 3> layouts{impl_->material_layout, impl_->frame_layout, impl_->effects_layout};
    const WGPUPipelineLayoutDescriptor layout_descriptor{
        .bindGroupLayoutCount = layouts.size(),
        .bindGroupLayouts = layouts.data(),
    };
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
    impl_->pipeline = create_pipeline(device, pipeline_layout, shader, target_format, false);
    impl_->experimental_pipeline = create_pipeline(device, pipeline_layout, shader, target_format, true);
    impl_->grass_pipeline = create_grass_pipeline(device, pipeline_layout, shader, target_format);
    impl_->grass.set_settings(formats::load_route_grass(*impl_->vfs, impl_->route));
    for (int experimental = 0; experimental < 2; ++experimental) {
        for (int blended = 0; blended < 2; ++blended) {
            impl_->water_pipelines[experimental][blended] =
                create_water_pipeline(device, pipeline_layout, shader, target_format, experimental != 0, blended != 0);
        }
    }
    wgpuPipelineLayoutRelease(pipeline_layout);
    wgpuShaderModuleRelease(shader);

    // The openRTS water: its own module and group 0, the terrain's frame
    // uniforms and the effects.
    {
        const auto water_code =
            std::string(detail::shader_code("common/light_shapes")) + detail::shader_code("common/effects_struct") + detail::shader_code("common/mist") + detail::shader_code("common/effects_main") + detail::ray_shadow_code() + detail::shader_code("common/fog_ring") + detail::shader_code("terrain/water");
        const WGPUShaderSourceWGSL water_source{
            .chain = {.sType = WGPUSType_ShaderSourceWGSL},
            .code = {.data = water_code.data(), .length = water_code.size()},
        };
        const WGPUShaderModuleDescriptor water_descriptor{.nextInChain = &water_source.chain};
        const auto water_shader = detail::create_own_shader_module(device, &water_descriptor);
        impl_->surface_layout = create_water_surface_layout(device);
        const std::array<WGPUBindGroupLayout, 3> water_layouts{impl_->surface_layout, impl_->frame_layout, impl_->effects_layout};
        const WGPUPipelineLayoutDescriptor water_layout_descriptor{
            .bindGroupLayoutCount = water_layouts.size(),
            .bindGroupLayouts = water_layouts.data(),
        };
        const auto water_pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &water_layout_descriptor);
        for (int experimental = 0; experimental < 2; ++experimental) {
            impl_->surface_pipelines[experimental] =
                create_water_surface_pipeline(device, water_pipeline_layout, water_shader, target_format, experimental != 0);
        }
        wgpuPipelineLayoutRelease(water_pipeline_layout);
        wgpuShaderModuleRelease(water_shader);

        const auto map = make_wave_map();
        impl_->waves = upload_rgba8_texture(device, {.width = map.size, .height = map.size, .pixels = &map.pixels, .mips = &map.mips},
                                            "water-waves");
        if (impl_->waves.ok()) impl_->waves_view = wgpuTextureCreateView(impl_->waves.texture.get(), nullptr);
        const WGPUTextureDescriptor cube{
            .label = {.data = "water-blank-sky", .length = WGPU_STRLEN},
            .usage = WGPUTextureUsage_TextureBinding,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = 1, .height = 1, .depthOrArrayLayers = 6},
            .format = WGPUTextureFormat_RGBA8Unorm,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        impl_->blank_cube = wgpuDeviceCreateTexture(device, &cube);
        if (impl_->blank_cube) {
            const WGPUTextureViewDescriptor view{
                .format = WGPUTextureFormat_RGBA8Unorm,
                .dimension = WGPUTextureViewDimension_Cube,
                .baseMipLevel = 0,
                .mipLevelCount = 1,
                .baseArrayLayer = 0,
                .arrayLayerCount = 6,
                .aspect = WGPUTextureAspect_All,
            };
            impl_->blank_cube_view = wgpuTextureCreateView(impl_->blank_cube, &view);
        }
    }

    {
        WGPUBindGroupLayoutEntry entry{};
        entry.binding = 0;
        entry.visibility = WGPUShaderStage_Vertex;
        entry.buffer.type = WGPUBufferBindingType_Uniform;
        entry.buffer.hasDynamicOffset = true;
        entry.buffer.minBindingSize = sizeof(DrawUniform);
        const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = 1, .entries = &entry};
        impl_->depth_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
        const WGPUPipelineLayoutDescriptor depth_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl_->depth_layout};
        const auto depth_pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &depth_layout_descriptor);
        const WGPUShaderSourceWGSL depth_source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = wgsl_name(detail::shader_code("terrain/depth"))};
        const WGPUShaderModuleDescriptor depth_descriptor{.nextInChain = &depth_source.chain};
        const auto depth_shader = wgpuDeviceCreateShaderModule(device, &depth_descriptor);
        impl_->shadow_pipeline = create_depth_pipeline(device, depth_pipeline_layout, depth_shader, true);
        impl_->camera_depth_pipeline = create_depth_pipeline(device, depth_pipeline_layout, depth_shader, false);
        impl_->surfaces_pipeline = create_depth_pipeline(device, depth_pipeline_layout, depth_shader, false, false, true);
        impl_->pick_pipeline = create_depth_pipeline(device, depth_pipeline_layout, depth_shader, false, true);
        wgpuShaderModuleRelease(depth_shader);
        wgpuPipelineLayoutRelease(depth_pipeline_layout);
    }
}

TerrainRenderer::~TerrainRenderer() = default;

std::uint64_t terrain_tile_buffer_bytes() noexcept {
    return terrain_tile_bytes.load();
}
TerrainRenderer::TerrainRenderer(TerrainRenderer&&) noexcept = default;
TerrainRenderer& TerrainRenderer::operator=(TerrainRenderer&&) noexcept = default;

bool TerrainRenderer::ready() const noexcept {
    return impl_ && impl_->pipeline && impl_->sampler && impl_->frame_buffer && impl_->black_view && impl_->grey_view;
}

void TerrainRenderer::set_conditions(const rts::Season season, const rts::Weather weather) {
    if (impl_->season == season && impl_->weather == weather) return;
    impl_->season = season;
    impl_->weather = weather;
    if (impl_->cdlod) impl_->cdlod->set_conditions(season, weather);
    // Texture paths depend on the conditions; decoded textures stay cached by path.
    impl_->release_materials();
#ifdef OPENRTS_HAS_RAY_QUERY
    impl_->forget_ray_surfaces();
#endif
}

void TerrainRenderer::set_shading_path(const ShadingPath path) noexcept {
    if (impl_) impl_->shading = path;
}

void TerrainRenderer::set_origin(const formats::RoutePosition& origin) {
    if (impl_) impl_->origin = origin;
}

void TerrainRenderer::update(const formats::RoutePosition& camera) {
    auto& impl = *impl_;
    const auto tiles = impl.route.resolve(std::string_view("TILES")).value_or(impl.route);

    // The experimental path chosen for the first time: the tiles made
    // without the rays' data read again (the old drawn meanwhile).
    if (!impl.ray_data && impl.shading == ShadingPath::experimental) {
        impl.ray_data = true;
        for (const auto& [key, tile] : impl.tiles) {
            if (tile.rays_left_out && !impl.given_tiles.contains(key)) impl.reload_tiles.insert(key);
        }
    }

    // Collect finished tile meshes.
    for (auto it = impl.tile_jobs.begin(); it != impl.tile_jobs.end();) {
        if (!is_ready(it->second)) {
            ++it;
            continue;
        }
        const TileKey key = it->first;
        // A throw while it read (core/guarded_job.hpp): the tile's error.
        auto job = core::guarded_job([&] { return it->second.get(); }, [&](const std::string& what) {
            TileJob failed;
            failed.mesh.tile_x = key.first;
            failed.mesh.tile_z = key.second;
            failed.mesh.error = "exception: " + what;
            return failed;
        });
        it = impl.tile_jobs.erase(it);
        // The editor's tile came meanwhile: it stays.
        if (impl.given_tiles.contains(key)) continue;
        impl.upload(std::move(job));
    }

    // Textures decoded and not yet asked for again finished here: the rays'
    // materials start those of patches not drawn (make_ray_surface), and the
    // ray scene may not be built again (a still view, paused), the loading
    // waiting for them meanwhile (Vulkan, 2026-12-08: "terrain 1" for 120 s).
    for (auto& [key, texture] : impl.textures) {
        if (!texture.view && !texture.failed && texture.path && is_ready(texture.decoding)) (void)impl.texture_view_at(texture.path, nullptr);
    }

    // Wanted tiles, nearest first.
    std::vector<TileKey> wanted;
    for (int dz = -impl.radius; dz <= impl.radius; ++dz) {
        for (int dx = -impl.radius; dx <= impl.radius; ++dx) wanted.push_back({camera.tile_x + dx, camera.tile_z + dz});
    }
    std::sort(wanted.begin(), wanted.end(), [&](const TileKey& a, const TileKey& b) {
        const auto distance = [&](const TileKey& key) {
            return std::abs(key.first - camera.tile_x) + std::abs(key.second - camera.tile_z);
        };
        return distance(a) < distance(b);
    });
    const auto start = [&](const TileKey& key) {
        impl.tile_jobs.emplace(key, std::async(std::launch::async, [vfs = impl.vfs, route = impl.route, tiles, key, as_own = impl.msts_as_own] {
                                   const core::LoadSlot load_slot; // the loading threads' budget
                                   return read_tile(vfs, route, tiles, key.first, key.second, as_own);
                               }));
    };
    // Tiles read again (their files changed): the old drawn meanwhile.
    for (auto it = impl.reload_tiles.begin(); it != impl.reload_tiles.end();) {
        if (impl.tile_jobs.size() >= max_concurrent_tile_jobs) break;
        if (impl.tile_jobs.contains(*it)) {
            ++it;
            continue;
        }
        impl.failed_tiles.erase(*it);
        if (impl.tiles.contains(*it)) start(*it);
        it = impl.reload_tiles.erase(it);
    }
    for (const auto& key : wanted) {
        if (impl.tiles.contains(key) || impl.tile_jobs.contains(key) || impl.failed_tiles.contains(key)) continue;
        // The editor's tile (the eye away meanwhile): its own again, not the route's.
        if (const auto given = impl.given_tiles.find(key); given != impl.given_tiles.end()) {
            if (given->second) {
                auto mesh = build_own_tile_mesh(*given->second);
                impl.upload(TileJob{.mesh = std::move(mesh), .own = given->second});
            } else {
                impl.failed_tiles[key] = true;
            }
            continue;
        }
        if (impl.tile_jobs.size() >= max_concurrent_tile_jobs) break;
        start(key);
    }

    // Drop tiles well outside the radius.
    const auto keep = impl.radius + 1;
    for (auto it = impl.tiles.begin(); it != impl.tiles.end();) {
        if (std::abs(it->first.first - camera.tile_x) > keep || std::abs(it->first.second - camera.tile_z) > keep) {
            Impl::release_tile(it->second);
            impl.grass.remove_tile(it->first.first, it->first.second);
            if (impl.cdlod) impl.cdlod->remove_tile(it->first);
            it = impl.tiles.erase(it);
        } else {
            ++it;
        }
    }

    // The own tiles' nodes for this frame (the depth passes come next).
    impl.camera = camera;
    if (impl.cdlod) {
        impl.cdlod->update();
        impl.cdlod->select([&](const TileKey& key) {
            constexpr double size = formats::route_tile_size;
            return glm::dvec3{(camera.tile_x - key.first) * size + camera.x, camera.y, (camera.tile_z - key.second) * size + camera.z};
        });
    }

    // The grass near the eye (the experimental path; docs/grass.md).
    const bool grass_on = impl.shading == ShadingPath::experimental && impl.grass_pipeline;
    const auto grass_from = std::chrono::steady_clock::now();
    struct GrassTimed {
        std::chrono::steady_clock::time_point from;
        bool rebuilt = false;
        ~GrassTimed() {
            auto& stats = grass_update_stats();
            stats.ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            if (rebuilt) ++stats.rebuilds;
        }
    } grass_timed{grass_from};
    const auto grass_last = std::exchange(impl.grass_updated, grass_from);
    const double grass_seconds =
        grass_last.time_since_epoch().count() != 0 ? std::chrono::duration<double>(grass_from - grass_last).count() : 0.0;
    if (impl.grass.update(camera, impl.season, impl.weather, grass_reach(), grass_on ? grass_density() : 0.0f, grass_seconds)) {
        grass_timed.rebuilt = true;
        const auto& blades = impl.grass.instances();
        impl.grass_count = static_cast<std::uint32_t>(blades.size());
        if (!blades.empty()) {
            if (!impl.grass_buffer || impl.grass_capacity < blades.size()) {
                if (impl.grass_buffer) wgpuBufferRelease(impl.grass_buffer);
                impl.grass_capacity = (std::max<std::uint64_t>)(blades.size() + blades.size() / 2, 4096);
                impl.grass_buffer = create_buffer(impl.device, WGPUBufferUsage_Vertex, impl.grass_capacity * sizeof(detail::GrassInstance), nullptr);
            }
            const auto queue = wgpuDeviceGetQueue(impl.device);
            wgpuQueueWriteBuffer(queue, impl.grass_buffer, 0, blades.data(), blades.size() * sizeof(detail::GrassInstance));
            if (queue) wgpuQueueRelease(queue);
        }
    }
}

std::size_t TerrainRenderer::grass_blades() const noexcept {
    return impl_->grass_drawn;
}

void TerrainRenderer::prepare_depth() {
    if (!ready() || impl_->tiles.empty()) return;
    impl_->ensure_depth_capacity(impl_->tiles.size());
}

void TerrainRenderer::render_depth(const WGPURenderPassEncoder pass, const std::uint32_t slot, const glm::mat4& view_projection,
                                   const DepthPassKind kind) {
    OPENRTS_ZONE("terrain: depth pass");
    if (!ready() || impl_->tiles.empty() || slot >= Impl::depth_slots) return;
    auto& impl = *impl_;
    // Depth passes may run on several threads: nothing shared is changed here
    // (prepare_depth() sized the buffer before them).
    if (!impl.depth_binding || impl.depth_capacity < impl.tiles.size()) return;
    constexpr double tile_size = formats::route_tile_size;
    std::vector<std::byte> uniforms(impl.tiles.size() * draw_uniform_stride);
    std::size_t index = 0;
    const auto eye = impl.morph_eye();
    for (const auto& [key, tile] : impl.tiles) {
        const auto offset = impl.tile_offset(key);
        glm::mat4 model{1.0f};
        model[3] = glm::vec4{offset, 1.0f};
        DrawUniform uniform{.mvp = view_projection * model, .offset = {offset.x, offset.y, offset.z, 0.0f}};
        // An own tile's: the morph's eye.
        if (tile.own) {
            uniform.uv_rect[0] = eye.x;
            uniform.uv_rect[1] = eye.y;
            uniform.uv_rect[2] = eye.z;
        }
        std::memcpy(uniforms.data() + index * draw_uniform_stride, &uniform, sizeof(uniform));
        ++index;
    }
    const auto base = static_cast<std::uint64_t>(slot) * impl.depth_capacity * draw_uniform_stride;
    const auto queue = wgpuDeviceGetQueue(impl.device);
    wgpuQueueWriteBuffer(queue, impl.depth_buffer, base, uniforms.data(), uniforms.size());
    if (queue) wgpuQueueRelease(queue);
    wgpuRenderPassEncoderSetPipeline(pass, kind == DepthPassKind::pick              ? impl.pick_pipeline
                                           : kind == DepthPassKind::camera_surfaces ? impl.surfaces_pipeline
                                           : kind != DepthPassKind::camera          ? impl.shadow_pipeline
                                                                                    : impl.camera_depth_pipeline);
    const auto frustum = Frustum::from_view_projection(view_projection);
    index = 0;
    bool own_tiles = false;
    for (auto& [key, tile] : impl.tiles) {
        const auto offset = static_cast<std::uint32_t>(base + index++ * draw_uniform_stride);
        own_tiles = own_tiles || tile.own;
        if (tile.patches.empty() || tile.own) continue;
        const auto tile_offset = glm::vec3{
            static_cast<float>((key.first - impl.origin.tile_x) * tile_size - impl.origin.x),
            static_cast<float>(-impl.origin.y),
            static_cast<float>((key.second - impl.origin.tile_z) * tile_size - impl.origin.z),
        };
        bool bound = false;
        // Runs of contiguous patches in view, one draw each.
        std::uint32_t run_first = 0, run_count = 0;
        const auto flush = [&] {
            if (run_count == 0) return;
            if (!bound) {
                wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.depth_binding, 1, &offset);
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, tile.vertices, 0, WGPU_WHOLE_SIZE);
                wgpuRenderPassEncoderSetIndexBuffer(pass, tile.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
                bound = true;
            }
            wgpuRenderPassEncoderDrawIndexed(pass, run_count, 1, run_first, 0, 0);
            run_count = 0;
        };
        for (const auto& patch : tile.patches) {
            const glm::vec3 centre = tile_offset + glm::vec3{patch.center[0], patch.center[1], patch.center[2]};
            if (!frustum.intersects_sphere(centre, patch.radius)) {
                flush();
                continue;
            }
            if (run_count > 0 && run_first + run_count == patch.first_index) {
                run_count += patch.index_count;
            } else {
                flush();
                run_first = patch.first_index;
                run_count = patch.index_count;
            }
        }
        flush();
    }
    // The own tiles by CDLOD (their pipelines' group 1 the heights).
    if (!own_tiles || !impl.cdlod) return;
    index = 0;
    for (const auto& [key, tile] : impl.tiles) {
        const auto offset = static_cast<std::uint32_t>(base + index++ * draw_uniform_stride);
        if (!tile.own) continue;
        wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.depth_binding, 1, &offset);
        impl.cdlod->draw_depth(pass, key, frustum, impl.tile_offset(key), kind);
    }
}

void TerrainRenderer::render(const WGPURenderPassEncoder pass,
                             const glm::mat4& view_projection,
                             const ModelLighting& lighting,
                             WGPUBindGroup effects,
                             const bool grass) {
    OPENRTS_ZONE("terrain: main pass");
    if (!ready() || impl_->tiles.empty()) return;
    auto& impl = *impl_;
    if (!effects) {
        if (!impl.fallback_effects) impl.fallback_effects = std::make_unique<SceneEffects>(impl.device);
        effects = impl.fallback_effects->bind_group();
    }
    if (!effects) return;

    // A draw for each tile, then one for each tile with water and each layer
    // (or, the openRTS water, one for each tile with water above the ground).
    const bool native = impl.native_active();
    impl.native_this_frame = false;
    impl.surface_draws.clear();
    impl.frame_effects = effects;
    std::size_t water_tiles = 0;
    std::size_t surface_tiles = 0;
    for (const auto& [_, tile] : impl.tiles) {
        water_tiles += tile.water_vertices > 0 ? 1 : 0;
        surface_tiles += tile.surface_index_count > 0 ? 1 : 0;
    }
    const bool grass_on = grass && impl.shading == ShadingPath::experimental && impl.grass_pipeline && impl.grass_buffer && impl.grass_count > 0;
    const auto& grass_groups = impl.grass.groups();
    const std::size_t draws = impl.tiles.size() + (native ? surface_tiles : water_tiles * impl.water_layers.size())
        + (grass_on ? grass_groups.size() : 0);
    impl.ensure_draw_capacity(draws);
    if (!impl.frame_binding) return;

    constexpr double tile_size = formats::route_tile_size;
    std::vector<std::byte> uniforms(draws * draw_uniform_stride);
    std::size_t index = 0;
    const auto eye = impl.morph_eye();
    for (const auto& [key, tile] : impl.tiles) {
        // Tile-centred vertices, placed relative to the route origin.
        const auto offset = impl.tile_offset(key);
        glm::mat4 model{1.0f};
        model[3] = glm::vec4{offset, 1.0f};
        DrawUniform uniform{.mvp = view_projection * model, .offset = {offset.x, offset.y, offset.z, 0.0f}};
        // An own tile's: the morph's eye (terrain/cdlod).
        if (tile.own) {
            uniform.uv_rect[0] = eye.x;
            uniform.uv_rect[1] = eye.y;
            uniform.uv_rect[2] = eye.z;
        }
        std::memcpy(uniforms.data() + index * draw_uniform_stride, &uniform, sizeof(uniform));
        ++index;
    }
    const std::size_t first_water_draw = index;
    if (native) {
        const auto view_frustum = Frustum::from_view_projection(view_projection);
        for (const auto& [key, tile] : impl.tiles) {
            if (tile.surface_index_count == 0) continue;
            const auto tile_offset = glm::vec3{
                static_cast<float>((key.first - impl.origin.tile_x) * tile_size - impl.origin.x),
                static_cast<float>(-impl.origin.y),
                static_cast<float>((key.second - impl.origin.tile_z) * tile_size - impl.origin.z),
            };
            const auto offset = tile_offset + glm::vec3{0.0f, impl.surface_height, 0.0f};
            glm::mat4 model{1.0f};
            model[3] = glm::vec4{offset, 1.0f};
            // uv_rect: the eye and the clock; uv_mode: the probe, the
            // surface's height, the waves' strength (water_surface_shader).
            DrawUniform uniform{.mvp = view_projection * model, .offset = {offset.x, offset.y, offset.z, 0.0f}};
            uniform.uv_rect[0] = impl.eye.x;
            uniform.uv_rect[1] = impl.eye.y;
            uniform.uv_rect[2] = impl.eye.z;
            uniform.uv_rect[3] = static_cast<float>(impl.water_clock);
            uniform.uv_mode[0] = impl.sky_probe ? 1.0f : 0.0f;
            uniform.uv_mode[1] = impl.surface_height;
            uniform.uv_mode[2] = 0.22f;
            uniform.uv_mode[3] = 0.0f;
            std::memcpy(uniforms.data() + index * draw_uniform_stride, &uniform, sizeof(uniform));
            const auto uniform_offset = static_cast<std::uint32_t>(index * draw_uniform_stride);
            ++index;
            const auto radius = static_cast<float>(tile_size * 0.75);
            if (!view_frustum.intersects_sphere(tile_offset, radius)) continue;
            impl.surface_draws.push_back({.vertices = tile.surface_vertices,
                                          .indices = tile.surface_indices,
                                          .index_count = tile.surface_index_count,
                                          .uniform_offset = uniform_offset,
                                          .ring = lighting.light_rings.ring_for(tile_offset, radius)});
        }
        impl.native_this_frame = true;
    }
    for (const auto& [key, tile] : impl.tiles) {
        if (native) break;
        if (tile.water_vertices == 0) continue;
        for (const auto& layer : impl.water_layers) {
            // RTS 0x4A2144: the layer's height above the water, its UVs a
            // patch (tiles, a frame's stamp) moved by the scroll.
            const auto offset = glm::vec3{
                static_cast<float>((key.first - impl.origin.tile_x) * tile_size - impl.origin.x),
                static_cast<float>(-impl.origin.y) + layer.height,
                static_cast<float>((key.second - impl.origin.tile_z) * tile_size - impl.origin.z),
            };
            glm::mat4 model{1.0f};
            model[3] = glm::vec4{offset, 1.0f};
            DrawUniform uniform{.mvp = view_projection * model, .offset = {offset.x, offset.y, offset.z, 0.0f}};
            float rect[4]{0.0f, 0.0f, 1.0f, 1.0f};
            if ((layer.flags & 4u) != 0 && !layer.stamps.empty()) {
                const auto frame = (std::min)(static_cast<std::size_t>(layer.frame), layer.stamps.size() - 1);
                const auto& stamp = layer.stamps[frame];
                rect[0] = stamp[0];
                rect[1] = stamp[1];
                rect[2] = stamp[2] - stamp[0];
                rect[3] = stamp[3] - stamp[1];
            } else if ((layer.flags & 1u) != 0) {
                rect[2] = layer.tiles[0];
                rect[3] = layer.tiles[1];
            }
            if ((layer.flags & 2u) != 0) {
                rect[0] += layer.scroll[0];
                rect[1] += layer.scroll[1];
            }
            std::copy(std::begin(rect), std::end(rect), uniform.uv_rect);
            if (layer.sky_reflection) {
                uniform.uv_mode[0] = 1.0f;
                uniform.uv_mode[1] = impl.eye.x;
                uniform.uv_mode[2] = impl.eye.z;
                uniform.uv_mode[3] = static_cast<float>(tile_size / 16.0);
            }
            std::memcpy(uniforms.data() + index * draw_uniform_stride, &uniform, sizeof(uniform));
            ++index;
        }
    }

    // The grass groups' (docs/grass.md): their tile's place, the clock, the
    // reach, the colour test (no .rtst), the wind; the lamps' ring.
    const std::size_t first_grass_draw = index;
    if (grass_on) {
        for (const auto& group : grass_groups) {
            const auto offset = glm::vec3{
                static_cast<float>((group.tile.first - impl.origin.tile_x) * tile_size - impl.origin.x),
                static_cast<float>(-impl.origin.y),
                static_cast<float>((group.tile.second - impl.origin.tile_z) * tile_size - impl.origin.z),
            };
            glm::mat4 model{1.0f};
            model[3] = glm::vec4{offset, 1.0f};
            DrawUniform uniform{.mvp = view_projection * model, .offset = {offset.x, offset.y, offset.z, 0.0f}};
            const auto tile = impl.tiles.find(group.tile);
            const auto* patch = tile != impl.tiles.end() && group.patch < tile->second.patches.size() ? &tile->second.patches[group.patch] : nullptr;
            uniform.uv_rect[0] = patch ? static_cast<float>(lighting.light_rings.ring_for(offset + glm::vec3{patch->center[0], patch->center[1], patch->center[2]}, patch->radius))
                                       : 0.0f;
            uniform.uv_mode[0] = static_cast<float>(std::fmod(impl.water_clock, 3600.0));
            uniform.uv_mode[1] = grass_reach();
            uniform.uv_mode[2] = group.test_colour ? 1.0f : 0.0f;
            uniform.uv_mode[3] = 0.35f;
            std::memcpy(uniforms.data() + index * draw_uniform_stride, &uniform, sizeof(uniform));
            ++index;
        }
    }

    FrameUniform frame{};
    copy_vec4(frame.light_diffuse, lighting.sun_diffuse);
    copy_vec4(frame.light_ambient, lighting.sun_ambient + lighting.flash);
    copy_vec4(frame.light_direction, glm::vec4{lighting.sun_direction, 0.0f});
    copy_vec4(frame.fog_colour, lighting.fog_colour);
    frame.fog_distance[0] = lighting.fog_start;
    frame.fog_distance[1] = lighting.fog_end;
    frame.fog_distance[3] = physical_light_falloff() ? 1.0f : 0.0f;
    frame.shading[0] = night_ambient_scale();
    frame.shading[1] = std::clamp(benchmark_texture_bias(), -16.0f, 15.0f);
    frame.shading[2] = frame_linear() ? 1.0f : 0.0f;
    frame.shading[3] = frame_pbr() ? 1.0f : 0.0f;
    frame.surface[0] = terrain_surface_material.roughness;
    frame.surface[1] = terrain_surface_material.metallic;
    frame.surface[2] = terrain_surface_material.reflectance;
    frame.surface[3] = terrain_surface_material.specular;
    frame.fog_sun[0] = lighting.fog_ring.on ? lighting.fog_ring.sun.x : 0.0f;
    frame.fog_sun[1] = lighting.fog_ring.on ? lighting.fog_ring.sun.y : 0.0f;
    frame.fog_sun[2] = impl.eye.x;
    frame.fog_sun[3] = impl.eye.z;
    for (std::size_t i = 0; i < FogRing::count; ++i) {
        copy_vec4(frame.fog_ring[i], glm::vec4{lighting.fog_ring.colours[i], 1.0f});
    }
    const auto& rings = lighting.light_rings;
    for (std::size_t k = 0; k < LightRings::count; ++k) {
        const auto n = (std::min)(rings.lights[k].size(), LightRings::capacity);
        frame.ring_counts[k] = static_cast<std::int32_t>(n);
        for (std::size_t i = 0; i < n; ++i) detail::pack_light(frame.lights[k * LightRings::capacity + i], rings.lights[k][i]);
    }

    const auto queue = wgpuDeviceGetQueue(impl.device);
    wgpuQueueWriteBuffer(queue, impl.draw_buffer, 0, uniforms.data(), uniforms.size());
    wgpuQueueWriteBuffer(queue, impl.frame_buffer, 0, &frame, sizeof(frame));
    if (queue) wgpuQueueRelease(queue);

    wgpuRenderPassEncoderSetPipeline(
        pass, impl.shading == ShadingPath::experimental && impl.experimental_pipeline ? impl.experimental_pipeline : impl.pipeline);
    wgpuRenderPassEncoderSetBindGroup(pass, 2, effects, 0, nullptr);
    const auto frustum = Frustum::from_view_projection(view_projection);
    index = 0;
    bool own_tiles = false;
    WGPUBindGroup bound_material = nullptr;
    for (auto& [key, tile] : impl.tiles) {
        const auto tile_offset = impl.tile_offset(key);
        const auto offset = static_cast<std::uint32_t>(index++ * draw_uniform_stride);
        own_tiles = own_tiles || tile.own;
        if (tile.own) continue;
        const auto patches = tile.patches.size();
        if (tile.spheres.size() != patches || tile.placed_at != tile_offset) {
            tile.spheres.resize(patches);
            for (std::size_t p = 0; p < patches; ++p) {
                const auto& patch = tile.patches[p];
                tile.spheres.set(p, tile_offset + glm::vec3{patch.center[0], patch.center[1], patch.center[2]}, patch.radius);
            }
            tile.placed_at = tile_offset;
        }
        if (tile.bindings.size() != patches || tile.bindings_of != impl.materials_made) {
            tile.bindings.assign(patches, nullptr);
            tile.bindings_of = impl.materials_made;
        }
        cull_spheres(tile.spheres, frustum, impl.eye, std::numeric_limits<float>::infinity(), 0.0f, impl.seen_patches);
        // Neighbours in the tile's indices with the same material and ring
        // are one draw, their triangles in the same order.
        struct {
            WGPUBindGroup material = nullptr;
            std::uint32_t ring = 0, first = 0, count = 0;
        } run;
        bool tile_bound = false;
        const auto draw_run = [&] {
            if (run.count == 0) return;
            if (!tile_bound) {
                tile_bound = true;
                wgpuRenderPassEncoderSetBindGroup(pass, 1, impl.frame_binding, 1, &offset);
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, tile.vertices, 0, WGPU_WHOLE_SIZE);
                wgpuRenderPassEncoderSetIndexBuffer(pass, tile.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
            }
            if (run.material != bound_material) {
                bound_material = run.material;
                wgpuRenderPassEncoderSetBindGroup(pass, 0, run.material, 0, nullptr);
            }
            wgpuRenderPassEncoderDrawIndexed(pass, run.count, 1, run.first, 0, run.ring);
        };
        for (const auto& seen : impl.seen_patches) {
            const auto p = std::size_t{seen.index};
            const auto& patch = tile.patches[p];
            auto& material = tile.bindings[p];
            if (!material) material = impl.material(patch);
            if (!material) continue;
            // The patch's ring of further lights (RTS 0x4A2AD4) as the first instance.
            const auto ring = rings.ring_for(glm::vec3{tile.spheres.x[p], tile.spheres.y[p], tile.spheres.z[p]}, patch.radius);
            if (run.count > 0 && material == run.material && ring == run.ring && patch.first_index == run.first + run.count) {
                run.count += patch.index_count;
                continue;
            }
            draw_run();
            run.material = material;
            run.ring = ring;
            run.first = patch.first_index;
            run.count = patch.index_count;
        }
        draw_run();
    }

    // The own tiles by CDLOD: a draw a node's part under one MSTS patch (its
    // material in group 0), a node a draw without them.
    if (own_tiles && impl.cdlod && impl.cdlod->ready()) {
        OPENRTS_ZONE("terrain: own tiles");
        struct TileDraws {
            TileKey key;
            std::uint32_t uniform_offset = 0;
            std::size_t first = 0, count = 0;
        };
        std::vector<TileDraws> tile_draws;
        std::vector<detail::CdlodTerrain::ColourDraw> cdlod_draws;
        const auto ring_of = [&](const glm::vec3& centre, const float radius) { return rings.ring_for(centre, radius); };
        impl.cdlod->begin_colour();
        index = 0;
        for (const auto& [key, tile] : impl.tiles) {
            const auto offset = static_cast<std::uint32_t>(index++ * draw_uniform_stride);
            if (!tile.own) continue;
            const auto first = cdlod_draws.size();
            impl.cdlod->colour_draws(key, frustum, impl.tile_offset(key), ring_of, cdlod_draws);
            tile_draws.push_back({.key = key, .uniform_offset = offset, .first = first, .count = cdlod_draws.size() - first});
        }
        impl.cdlod->end_colour();
        impl.cdlod->bind_colour(pass, impl.shading == ShadingPath::experimental);
        wgpuRenderPassEncoderSetBindGroup(pass, 2, effects, 0, nullptr);
        const auto plain = impl.material(TerrainPatchMesh{});
        WGPURenderPipeline pipeline_set = nullptr;
        for (const auto& entry : tile_draws) {
            if (entry.count == 0) continue;
            if (const auto pipeline = impl.cdlod->colour_pipeline(entry.key, impl.shading == ShadingPath::experimental); pipeline != pipeline_set) {
                wgpuRenderPassEncoderSetPipeline(pass, pipeline);
                pipeline_set = pipeline;
            }
            wgpuRenderPassEncoderSetBindGroup(pass, 1, impl.frame_binding, 1, &entry.uniform_offset);
            const auto own = impl.cdlod->tile(entry.key);
            WGPUBindGroup bound = nullptr;
            for (std::size_t d = entry.first; d < entry.first + entry.count; ++d) {
                const auto& draw = cdlod_draws[d];
                WGPUBindGroup material = plain;
                if (draw.patch >= 0 && own && static_cast<std::size_t>(draw.patch) < own->patches.size()) {
                    // MSTS's patch's textures (as build_terrain_tile_mesh's).
                    TerrainPatchMesh patch;
                    const auto shader = own->patches[static_cast<std::size_t>(draw.patch)].shader_index;
                    if (shader < own->patch_shaders.size()) {
                        const auto& textures = own->patch_shaders[shader].textures;
                        if (!textures.empty()) patch.texture = textures[0];
                        if (textures.size() > 1) patch.microtexture = textures[1];
                    }
                    material = impl.material(patch);
                }
                if (!material) continue; // still loading
                if (material != bound) {
                    wgpuRenderPassEncoderSetBindGroup(pass, 0, material, 0, nullptr);
                    bound = material;
                }
                detail::CdlodTerrain::draw(pass, draw);
            }
        }
    }

    // The grass over the ground.
    impl.grass_drawn = 0;
    if (grass_on) {
        gpu_group_mark(pass, GpuGroup::grass); // the main pass's split (GpuPassTimer)
        wgpuRenderPassEncoderSetPipeline(pass, impl.grass_pipeline);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, impl.grass_buffer, 0, WGPU_WHOLE_SIZE);
        std::size_t g = first_grass_draw;
        for (const auto& group : grass_groups) {
            const auto offset = static_cast<std::uint32_t>(g++ * draw_uniform_stride);
            const auto tile = impl.tiles.find(group.tile);
            if (tile == impl.tiles.end() || group.patch >= tile->second.patches.size()) continue;
            const auto material = impl.material(tile->second.patches[group.patch]);
            if (!material) continue;
            wgpuRenderPassEncoderSetBindGroup(pass, 0, material, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(pass, 1, impl.frame_binding, 1, &offset);
            wgpuRenderPassEncoderDraw(pass, 45, group.count, 0, group.first);
            impl.grass_drawn += group.count;
        }
    }

    // The water layers in order over the water patches (RTS: right after the
    // terrain); the openRTS water is drawn later (render_water).
    if (native || impl.water_layers.empty() || water_tiles == 0) return;
    gpu_group_mark(pass, GpuGroup::water);
    const int path = impl.shading == ShadingPath::experimental ? 1 : 0;
    index = first_water_draw;
    for (auto& [key, tile] : impl.tiles) {
        if (tile.water_vertices == 0) continue;
        const auto tile_offset = glm::vec3{
            static_cast<float>((key.first - impl.origin.tile_x) * tile_size - impl.origin.x),
            static_cast<float>(-impl.origin.y),
            static_cast<float>((key.second - impl.origin.tile_z) * tile_size - impl.origin.z),
        };
        const bool visible = frustum.intersects_sphere(tile_offset, static_cast<float>(tile_size * 0.75));
        const auto ring = rings.ring_for(tile_offset, static_cast<float>(tile_size * 0.75));
        for (const auto& layer : impl.water_layers) {
            const auto offset = static_cast<std::uint32_t>(index++ * draw_uniform_stride);
            if (!visible) continue;
            const auto material = impl.water_material(layer);
            const auto pipeline = impl.water_pipelines[path][layer.blended ? 1 : 0];
            if (!material || !pipeline) continue;
            wgpuRenderPassEncoderSetPipeline(pass, pipeline);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, material, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(pass, 1, impl.frame_binding, 1, &offset);
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, tile.water, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDraw(pass, tile.water_vertices, 1, 0, ring);
        }
    }
}

void TerrainRenderer::set_water(const formats::EnvWater* water, std::vector<core::VirtualPath> texture_folders) {
    auto& impl = *impl_;
    impl.water_layers.clear();
    impl.surface_height = 0.0f;
    if (!water) return;
    // The openRTS water lies where RTS shows the water: the topmost layer.
    if (!water->layers.empty()) {
        impl.surface_height = -1e30f;
        for (const auto& source : water->layers) impl.surface_height = (std::max)(impl.surface_height, source.height);
    }
    for (const auto& source : water->layers) {
        Impl::WaterLayer layer;
        layer.height = source.height;
        layer.sky_reflection = source.sky_reflection;
        const auto& shader = source.shader;
        // Tex / TexDiff opaque; BlendATex(Diff) and AddATex(Diff) by alpha (0x4A2144).
        std::string name = shader.shader_name;
        for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        layer.blended = name.find("blend") != std::string::npos || name.find("add") != std::string::npos;
        for (const auto& folder : texture_folders) {
            if (shader.texture.empty()) break;
            if (auto file = folder.resolve(shader.texture); file && assets::exists(*impl.vfs, *file)) {
                layer.texture = *file;
                break;
            }
        }
        if (!shader.frames.empty()) {
            const auto& first = shader.frames.front();
            if (first.has_uv_tiles) {
                layer.flags |= 1u;
                layer.tiles[0] = first.uv_tiles[0];
                layer.tiles[1] = first.uv_tiles[1];
            }
            if (first.has_uv_scroll) {
                layer.flags |= 2u;
                layer.scroll_speed[0] = first.uv_scroll[0];
                layer.scroll_speed[1] = first.uv_scroll[1];
            }
            for (const auto& frame : shader.frames) {
                if (frame.has_uv_stamp) layer.stamps.push_back({frame.uv_stamp[0], frame.uv_stamp[1], frame.uv_stamp[2], frame.uv_stamp[3]});
            }
            if (!layer.stamps.empty()) layer.flags |= 4u;
        }
        layer.frame_length = shader.frame_length;
        impl.water_layers.push_back(std::move(layer));
    }
}

void TerrainRenderer::render_water(const WGPURenderPassEncoder pass) {
    OPENRTS_ZONE("terrain: openRTS water");
    if (!ready()) return;
    auto& impl = *impl_;
    const auto draws = std::move(impl.surface_draws);
    impl.surface_draws.clear();
    impl.last_surface_draws = 0;
    if (draws.empty() || !impl.frame_effects || !impl.frame_binding) return;
    const auto binding = impl.water_surface_binding();
    const auto pipeline = impl.surface_pipelines[impl.shading == ShadingPath::experimental ? 1 : 0];
    if (!binding || !pipeline) return;
    wgpuRenderPassEncoderSetPipeline(pass, pipeline);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, binding, 0, nullptr);
    wgpuRenderPassEncoderSetBindGroup(pass, 2, impl.frame_effects, 0, nullptr);
    for (const auto& draw : draws) {
        wgpuRenderPassEncoderSetBindGroup(pass, 1, impl.frame_binding, 1, &draw.uniform_offset);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, draw.vertices, 0, WGPU_WHOLE_SIZE);
        wgpuRenderPassEncoderSetIndexBuffer(pass, draw.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        wgpuRenderPassEncoderDrawIndexed(pass, draw.index_count, 1, 0, 0, draw.ring);
    }
    impl.last_surface_draws = draws.size();
}

void TerrainRenderer::set_sky_probe(const WGPUTextureView cube) {
    if (impl_) impl_->sky_probe = cube;
}

bool TerrainRenderer::lays_clear_water(const glm::mat4& view_projection) const {
    if (!impl_ || impl_->native_active()) return false;
    if (std::none_of(impl_->water_layers.begin(), impl_->water_layers.end(), [](const auto& layer) { return layer.blended; })) return false;
    const auto frustum = Frustum::from_view_projection(view_projection);
    return std::any_of(impl_->tiles.begin(), impl_->tiles.end(), [&](const auto& entry) {
        return entry.second.water_vertices > 0
               && frustum.intersects_sphere(impl_->tile_offset(entry.first), static_cast<float>(formats::route_tile_size * 0.75));
    });
}

bool TerrainRenderer::draws_native_water() const noexcept {
    return impl_ && impl_->native_this_frame;
}

std::size_t TerrainRenderer::water_surface_draws() const noexcept {
    return impl_ ? impl_->last_surface_draws : 0;
}

void TerrainRenderer::update_water(const float elapsed, const glm::vec3& eye) {
    auto& impl = *impl_;
    impl.eye = eye;
    // The openRTS water's clock, wrapping where its waves' offsets are whole.
    impl.water_clock = std::fmod(impl.water_clock + static_cast<double>(elapsed), 600.0);
    for (auto& layer : impl.water_layers) {
        // 0x4A2144: the scroll wraps past 1, the frames over their count.
        if ((layer.flags & 2u) != 0) {
            for (int k = 0; k < 2; ++k) {
                layer.scroll[k] += layer.scroll_speed[k] * elapsed;
                if (std::fabs(layer.scroll[k]) > 1.0f) layer.scroll[k] = std::fmod(layer.scroll[k], 1.0f);
            }
        }
        if ((layer.flags & 4u) != 0 && layer.frame_length > 0.0f) {
            layer.frame += elapsed / layer.frame_length;
            const auto frames = static_cast<float>(layer.stamps.size());
            if (layer.frame >= frames) layer.frame = std::fmod(layer.frame, frames);
        }
    }
}

std::size_t TerrainRenderer::water_quads() const noexcept {
    if (!impl_) return 0;
    std::size_t quads = 0;
    for (const auto& [_, tile] : impl_->tiles) quads += tile.water_vertices / 6;
    return quads;
}

std::size_t TerrainRenderer::loaded_tiles() const noexcept {
    return impl_ ? impl_->tiles.size() : 0;
}

std::size_t TerrainRenderer::pending_jobs() const noexcept {
    return impl_ ? impl_->tile_jobs.size() : 0;
}

void TerrainRenderer::set_own_tile(std::shared_ptr<const assets::TerrainTile> tile) {
    if (!impl_ || !tile) return;
    auto& impl = *impl_;
    const TileKey key{tile->tile_x, tile->tile_z};
    impl.given_tiles[key] = tile;
    impl.reload_tiles.erase(key);
    impl.failed_tiles.erase(key);
    auto mesh = build_own_tile_mesh(*tile);
    impl.upload(TileJob{.mesh = std::move(mesh), .own = std::move(tile)});
}

void TerrainRenderer::update_own_heights(std::shared_ptr<const assets::TerrainTile> tile, const std::uint32_t row0, const std::uint32_t column0,
                                         const std::uint32_t rows, const std::uint32_t columns) {
    if (!impl_ || !tile) return;
    auto& impl = *impl_;
    const TileKey key{tile->tile_x, tile->tile_z};
    if (!impl.cdlod || !impl.cdlod->has(key)) {
        set_own_tile(std::move(tile));
        return;
    }
    impl.given_tiles[key] = tile;
    impl.cdlod->update_heights(std::move(tile), row0, column0, rows, columns);
    // The rays' mesh, the grass and the water follow when the edit ends
    // (set_own_tile): a stroke sends only its heights.
}

void TerrainRenderer::update_own_cells(std::shared_ptr<const assets::TerrainTile> tile, const std::uint32_t row0, const std::uint32_t column0,
                                       const std::uint32_t rows, const std::uint32_t columns) {
    if (!impl_ || !tile) return;
    auto& impl = *impl_;
    const TileKey key{tile->tile_x, tile->tile_z};
    if (!impl.cdlod || !impl.cdlod->has(key)) {
        set_own_tile(std::move(tile));
        return;
    }
    impl.given_tiles[key] = tile;
    impl.cdlod->update_cells(std::move(tile), row0, column0, rows, columns);
}

void TerrainRenderer::set_no_tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    if (!impl_) return;
    auto& impl = *impl_;
    const TileKey key{tile_x, tile_z};
    // Given (as none): not read from the route till reload_tile.
    impl.given_tiles[key] = nullptr;
    impl.reload_tiles.erase(key);
    impl.failed_tiles[key] = true;
    if (const auto old = impl.tiles.find(key); old != impl.tiles.end()) {
        Impl::release_tile(old->second);
        impl.tiles.erase(old);
        impl.grass.remove_tile(tile_x, tile_z);
    }
    if (impl.cdlod) impl.cdlod->remove_tile(key);
}

void TerrainRenderer::reload_tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    if (!impl_) return;
    const TileKey key{tile_x, tile_z};
    impl_->given_tiles.erase(key);
    impl_->failed_tiles.erase(key);
    impl_->reload_tiles.insert(key);
}

void TerrainRenderer::notify_changes(const std::span<const core::VirtualPath> changed) {
    if (!impl_) return;
    const auto terrain = impl_->route.resolve(std::string_view("Terrain"));
    const auto tiles = impl_->route.resolve(std::string_view("TILES"));
    for (const auto& path : changed) {
        const auto parent = path.parent();
        const bool own = terrain && parent.key() == terrain->key();
        const bool msts = tiles && parent.key() == tiles->key();
        if (!own && !msts) continue;
        if (own) {
            if (const auto key = assets::terrain_tile_of(path.filename())) reload_tile(key->first, key->second);
            continue;
        }
        // An MSTS tile's files: the tile under an own one comes back when
        // that is deleted (TILES's names are not by tile number: all read
        // again, the editor's given ones too: it gives its unsaved again).
        std::vector<TileKey> keys;
        for (const auto& [key, _] : impl_->tiles) keys.push_back(key);
        for (const auto& [key, _] : impl_->given_tiles) keys.push_back(key);
        for (const auto& key : keys) reload_tile(key.first, key.second);
        break;
    }
}

std::size_t TerrainRenderer::own_tiles() const noexcept {
    return impl_ && impl_->cdlod ? impl_->cdlod->tile_count() : 0;
}

std::size_t TerrainRenderer::own_areas() const noexcept {
    return impl_ && impl_->cdlod ? impl_->cdlod->selected_areas() : 0;
}

std::uint64_t TerrainRenderer::own_triangles() const noexcept {
    return impl_ && impl_->cdlod ? impl_->cdlod->triangles_drawn() : 0;
}

std::size_t TerrainRenderer::pending_textures() const noexcept {
    if (!impl_) return 0;
    std::size_t count = 0;
    for (const auto& [_, texture] : impl_->textures) {
        if (!texture.view && !texture.failed) ++count;
    }
    return count;
}

} // namespace openrts::renderer
#endif
