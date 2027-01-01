// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own terrain tile (docs/editor.md, 3.2). A 2048 m tile on a 2 m
// grid: 1025 x 1025 heights, the last row and column the neighbours' first
// (shared edges), four times as dense as MSTS's 8 m. Heights are u16 with a
// floor and a step (1 cm while the tile's heights span 655.35 m or less,
// coarser above). Holes are a bit a cell; up to 8 layers of the project's
// materials painted by two RGBA8 weight maps; water a mask and its
// surface's heights at the corners; a converted tile keeps its MSTS patches
// under the painted layers. The triangles are MSTS's rule
// (assets/height_field.hpp): each 2 x 2 block of cells fanned round its
// middle sample, so a cell's diagonal alternates in a checkerboard.
//
// Sources in a project's Terrain/ folder: <x>_<z>.terrain.json5 (floor,
// step, layers, water, patches) with images beside it, which other programs
// can edit too:
//   <x>_<z>.height.png   16-bit grey, 1025 x 1025: a sample's height is
//                        floor + step * grey (required)
//   <x>_<z>.splat0.png   RGBA8, 1024 x 1024: layers 0-3's weights a cell
//   <x>_<z>.splat1.png   likewise layers 4-7
//   <x>_<z>.holes.png    grey, 1024 x 1024: a cell over 127 is a hole
//   <x>_<z>.water.png    grey, 1024 x 1024: a cell over 127 is water
// Built into Terrain/<x>_<z>.terrain.json5.orc (terrain_tile_container).

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/assets/container.hpp>
#include <openrts/formats/terrain.hpp>

namespace openrts::assets {

inline constexpr std::uint32_t terrain_cells = 1024;                  // a side
inline constexpr std::uint32_t terrain_samples = terrain_cells + 1;   // a side, edges shared
inline constexpr double terrain_spacing = 2.0;                        // metres between samples
inline constexpr double terrain_tile_size = terrain_cells * terrain_spacing; // 2048 m, MSTS's tile
inline constexpr std::size_t terrain_max_layers = 8;
// The renderer's (CDLOD) leaves: 64 x 64 cells, 128 m; 16 x 16 to a tile.
inline constexpr std::uint32_t terrain_leaf_cells = 64;
inline constexpr std::uint32_t terrain_tile_container_version = 1;
inline constexpr std::uint32_t terrain_importer_version = 1;

struct TerrainLayer {
    std::string material;      // a .material.json5, its path in the route
    float tiling = 4.0f;       // metres a repeat of its textures
    float height_blend = 0.0f; // 0: by the weights alone; more: the weights sharpened by the materials' height maps over this much (m)
    bool operator==(const TerrainLayer&) const = default;
};

struct TerrainWater {
    std::vector<std::uint8_t> mask; // a bit a cell (terrain_cells x terrain_cells, rows north to south)
    // Its surface's height (m) at the corners, as MSTS keeps them: south-west,
    // south-east, north-east, north-west; spread bilinearly.
    std::array<float, 4> heights{};
};

// The heights' least and greatest (samples, u16) under each node of the
// renderer's quadtree: level 0 the leaves (16 x 16, terrain_leaf_cells
// cells a side, their edge samples in), each next level half as many a
// side, the last one the whole tile.
struct TerrainMinMax {
    std::vector<std::vector<std::array<std::uint16_t, 2>>> levels;
};

struct TerrainTile {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    double floor = 0.0; // metres: a sample of 0
    double step = 0.01; // metres a unit of a sample
    std::vector<std::uint16_t> heights; // terrain_samples x terrain_samples, row 0 the north edge, column 0 the west
    std::vector<std::uint8_t> holes;    // a bit a cell (as TerrainWater::mask); empty: none
    std::vector<TerrainLayer> layers;
    // RGBA8 of terrain_cells x terrain_cells: layers 0-3 and 4-7, a cell's
    // weights; empty: layer 0 all over (the second: no layer past 3).
    std::array<std::vector<std::uint8_t>, 2> weights;
    std::optional<TerrainWater> water;
    // A converted tile's MSTS patches, drawn under the painted layers (none:
    // patches empty).
    std::vector<formats::TerrainShader> patch_shaders;
    std::uint32_t patches_per_side = 0;
    std::vector<formats::TerrainPatch> patches;
    TerrainMinMax min_max;

    // A sample's height (m); row 0 the north edge.
    [[nodiscard]] float height(std::uint32_t row, std::uint32_t column) const noexcept {
        return static_cast<float>(floor + step * heights[static_cast<std::size_t>(row) * terrain_samples + column]);
    }
    [[nodiscard]] bool hole(std::uint32_t row, std::uint32_t column) const noexcept; // a cell's
    [[nodiscard]] bool water_at(std::uint32_t row, std::uint32_t column) const noexcept; // a cell's
    // The water's surface (m): `east` 0 at the west edge .. 1 at the east,
    // `south` 0 at the north edge .. 1 at the south.
    [[nodiscard]] float water_height(float east, float south) const noexcept;
};

// A tile `height` metres high all over, no layer but none painted.
[[nodiscard]] TerrainTile flat_terrain_tile(std::int32_t tile_x, std::int32_t tile_z, double height);
// The floor and the step for heights from `low` to `high` (m): the floor
// `low` (to the centimetre below), the step 1 cm while they span 655.35 m or
// less, the least whole centimetres that hold them above that.
[[nodiscard]] std::pair<double, double> terrain_floor_step(double low, double high);
// The tile's heights from metres (terrain_samples x terrain_samples, rows
// north to south), its floor and step chosen for them; the min/max tree
// made again. False (nothing changed) when the count is wrong.
bool set_terrain_heights(TerrainTile& tile, std::span<const float> metres);
// The min/max tree made again: all of it, or the nodes over cells (row0,
// column0) .. (row0 + rows, column0 + columns) (an edit's rectangle).
void update_terrain_min_max(TerrainTile& tile);
void update_terrain_min_max(TerrainTile& tile, std::uint32_t row0, std::uint32_t column0, std::uint32_t rows, std::uint32_t columns);
// A bit of a cell mask (holes, water): sized terrain_cells x terrain_cells.
[[nodiscard]] bool cell_bit(const std::vector<std::uint8_t>& mask, std::uint32_t row, std::uint32_t column) noexcept;
void set_cell_bit(std::vector<std::uint8_t>& mask, std::uint32_t row, std::uint32_t column, bool on);

// A tile in a container (type terrain_tile, version
// terrain_tile_container_version): heights zstd-packed, the min/max tree,
// holes, weights, layers, water and patches as sections.
[[nodiscard]] Container terrain_tile_container(const TerrainTile& tile);
[[nodiscard]] std::optional<TerrainTile> terrain_tile_from_container(const Container& container, std::string& error);

// (x, z) of a source's or a built tile's name: "<x>_<z>.terrain.json5"
// (".orc" after it or not), case not counted.
[[nodiscard]] std::optional<std::pair<std::int32_t, std::int32_t>> terrain_tile_of(std::string_view file_name);

struct TerrainImport {
    TerrainTile tile;
    std::vector<std::string> depends; // the images read beside it (file names)
    std::vector<std::string> warnings;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};
// A tile from its .terrain.json5 (`name` its file name, "<x>_<z>.terrain.json5")
// and the images beside it: `read_beside` gives a file's bytes by its name,
// nullopt when there is none.
using TerrainFileReader = std::function<std::optional<std::string>(std::string_view file_name)>;
[[nodiscard]] TerrainImport import_terrain_tile(std::string_view text, std::string_view name, const TerrainFileReader& read_beside);

// A tile as its sources (to save it): the .terrain.json5's text and its
// images by file name (only those it has: no holes, no holes.png).
struct TerrainSources {
    std::string description;
    std::map<std::string, std::string> files;
};
[[nodiscard]] TerrainSources terrain_tile_sources(const TerrainTile& tile);

} // namespace openrts::assets
