// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own terrain tiles drawn by CDLOD (docs/editor.md 3.2; Strugar,
// "Continuous Distance-Dependent Level of Detail for Rendering
// Heightmaps", 2009). A quadtree a tile: its leaves 64 cells (128 m) a
// side, 16 x 16 of them, up to the whole tile (assets::TerrainMinMax). For
// each node chosen one grid of 64 x 64 cells is drawn, its step 2, 4, 8, 16
// or 32 m by the node's level. Nodes nearer the eye than their level's
// range are split into the finer level's.
//
// The morph: a vertex nearing its level's range takes, bit by bit, the
// height and normal the next coarser level's triangles have at its place
// (on a coarse cell's edge the mean of the edge's ends, in its middle the
// mean of the coarse cell's diagonal's ends, MSTS's checkerboard a level
// up). A node's vertices at its range are the coarser level's surface, so
// the levels meet without cracks and a node turning into its parent's
// quarter changes nothing on the screen. The vertices stay where they are
// (no sideways morph): the triangles keep MSTS's checkerboard at every
// level, a converted tile's 8 m level is MSTS's own mesh.
//
// The heights are read in the vertex shader (terrain/cdlod_heights.wgsl)
// from an array of R16Uint textures, a tile a layer, past a tile's edges
// from its neighbours' layers. Internal to openrts_renderer.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/rts_season.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <webgpu/webgpu.h>
#endif

namespace openrts::renderer {
class Frustum;
enum class DepthPassKind;
} // namespace openrts::renderer

namespace openrts::renderer::detail {

inline constexpr std::uint32_t cdlod_grid = 64;   // cells a side of the grid mesh
inline constexpr std::uint32_t cdlod_levels = 5;  // 2, 4, 8, 16, 32 m
inline constexpr std::uint32_t cdlod_top = cdlod_levels - 1;
inline constexpr std::uint32_t cdlod_grid_cells = cdlod_grid * cdlod_grid;
inline constexpr std::uint32_t cdlod_grid_indices_count = cdlod_grid_cells * 6;
// MSTS's patches of a converted tile a side at most (each 64 cells, a leaf).
inline constexpr std::uint32_t cdlod_max_patches = 256;

// The ranges (m from the eye) nearer than which a level's nodes are split
// into the finer level's; a vertex morphs towards the next coarser level
// from `morph_share` of its level's range to the range. For the levels to
// meet, (2 * morph_share - 1) * the finest range has to be over a leaf's
// diagonal (its box's, heights in): 450 m holds leaves of 128 m whose
// heights are up to 140 m apart.
struct CdlodRanges {
    std::array<float, cdlod_levels> range{450.0f, 900.0f, 1800.0f, 3600.0f, 1e30f};
    float morph_share = 0.75f;
    [[nodiscard]] float morph_start(std::uint32_t level) const noexcept {
        return level >= cdlod_top ? 1e30f : range[level] * morph_share;
    }
    [[nodiscard]] float morph_end(std::uint32_t level) const noexcept { return level >= cdlod_top ? 2e30f : range[level]; }
};

// A node, or a quarter of one, to draw.
struct CdlodArea {
    std::uint32_t level = 0;           // 0: 2 m .. cdlod_top: 32 m
    std::uint32_t column = 0, row = 0; // the node's first cell (2 m) in the tile, row 0 the north edge
    std::uint32_t first_cell = 0;      // its cells in the grid's Morton order
    std::uint32_t cell_count = 0;      // cdlod_grid_cells (the node) or a quarter of it
    float centre[3]{};                 // its box's bounding sphere, the tile's space (x east, y up, z north)
    float radius = 0.0f;
    [[nodiscard]] std::uint32_t step() const noexcept { return 1u << level; } // cells (2 m) a grid step
};

// Each leaf's (64 x 64 cells; 16 x 16 leaves, rows north to south)
// coarsest level that draws its heights as they are (its samples, edges
// in, on that level's triangles within 1.5 height steps): at least 2
// (8 m) for an MSTS tile made openRTS's own, cdlod_top where it is flat,
// 0 where it has 2 m detail. A node drawn whole at such a level leaves
// no crack to finer neighbours: their edge samples lie on its edges.
// The update works out again the leaves overlapping the cells (row0,
// column0) .. (row0 + rows, column0 + columns).
using CdlodExact = std::array<std::uint8_t, 256>;
[[nodiscard]] CdlodExact cdlod_exact_levels(const assets::TerrainTile& tile);
void update_cdlod_exact_levels(const assets::TerrainTile& tile, CdlodExact& exact, std::uint32_t row0, std::uint32_t column0, std::uint32_t rows,
                               std::uint32_t columns);

// The tile's areas to draw seen from `eye` (metres in the tile's space:
// x east, y up, z north from its middle). Each 2 m cell of the tile lies
// in exactly one of them. With `exact`, a node is not split where its
// level draws its heights as they are already.
[[nodiscard]] std::vector<CdlodArea> select_cdlod(const assets::TerrainTile& tile, const glm::dvec3& eye, const CdlodRanges& ranges,
                                                  const CdlodExact* exact = nullptr);

// The grid's cells in Morton order: x (east) in the even bits, y (south)
// in the odd ones, so an aligned square of 2^k cells a side is a run.
[[nodiscard]] constexpr std::uint32_t cdlod_morton(const std::uint32_t x, const std::uint32_t y) noexcept {
    std::uint32_t m = 0;
    for (std::uint32_t bit = 0; bit < 8; ++bit) m |= ((x >> bit) & 1u) << (2 * bit) | ((y >> bit) & 1u) << (2 * bit + 1);
    return m;
}
// The grid's vertices (x, y: 0..cdlod_grid, two floats each) and its
// triangles cell by cell in Morton order (six indices a cell), each
// cell's diagonal by MSTS's checkerboard (row % 2 == column % 2: north-west
// to south-east).
[[nodiscard]] std::vector<float> cdlod_grid_vertices();
[[nodiscard]] std::vector<std::uint16_t> cdlod_grid_indices();

// A tile's sample (row, column), past its edges into the neighbours'.
using CdlodHeights = std::function<float(std::int64_t row, std::int64_t column)>;
// What the vertex shader makes of vertex (gx, gy) of an area's grid seen
// from `eye` (the tile's space): its place in the tile. The shader's rule
// on the CPU, for the tests.
[[nodiscard]] glm::vec3 cdlod_vertex(const CdlodHeights& heights, const CdlodArea& area, std::uint32_t gx, std::uint32_t gy,
                                    const glm::dvec3& eye, const CdlodRanges& ranges);

#ifdef OPENRTS_HAS_WGPU
// The GPU side: the tiles' heights (an R16Uint array, a layer a tile),
// their table, their patches' texture coordinates, holes, the layers'
// weights (an RGBA8 array, two layers a painted tile) and the layers'
// materials (the palette: an RGBA8 array, three layers a material: base
// colour with its height map in alpha, normal map, ORM), the grid, the
// pipelines. TerrainRenderer drives it: what is bound in group 0 (an MSTS
// patch's material) and 1 (the draw's uniforms) is its.
class CdlodTerrain {
public:
    struct Layouts {
        WGPUBindGroupLayout material = nullptr; // TerrainRenderer's group 0
        WGPUBindGroupLayout frame = nullptr;    // group 1
        WGPUBindGroupLayout effects = nullptr;  // group 2
        WGPUBindGroupLayout depth = nullptr;    // the depth passes' group 0
    };
    using TileKey = std::pair<std::int32_t, std::int32_t>;

    CdlodTerrain(WGPUDevice device, WGPUTextureFormat target_format, const Layouts& layouts, std::shared_ptr<const core::Vfs> vfs,
                 core::VirtualPath route);
    ~CdlodTerrain();
    CdlodTerrain(const CdlodTerrain&) = delete;
    CdlodTerrain& operator=(const CdlodTerrain&) = delete;

    [[nodiscard]] bool ready() const noexcept;

    // A tile in, or made again (its heights, holes, patches, layers).
    void add_tile(std::shared_ptr<const assets::TerrainTile> tile);
    void remove_tile(TileKey key);
    // Cells (row0, column0) .. (row0 + rows, column0 + columns) of a tile
    // in changed (an edit): those heights sent again, `tile` kept (its
    // min/max tree updated by the editor).
    void update_heights(std::shared_ptr<const assets::TerrainTile> tile, std::uint32_t row0, std::uint32_t column0, std::uint32_t rows,
                        std::uint32_t columns);
    // The same for their layers' weights and the holes (an edit that
    // painted or cut; new layers or new weights: the tile in again).
    void update_cells(std::shared_ptr<const assets::TerrainTile> tile, std::uint32_t row0, std::uint32_t column0, std::uint32_t rows,
                      std::uint32_t columns);
    [[nodiscard]] bool has(TileKey key) const noexcept;
    [[nodiscard]] std::shared_ptr<const assets::TerrainTile> tile(TileKey key) const;
    [[nodiscard]] std::size_t tile_count() const noexcept;

    // The layers' textures for the season and weather (their folders as
    // TERRTEX's, beside each map).
    void set_conditions(rts::Season season, rts::Weather weather);
    // Finishes the palette's loads; true when the bind group changed.
    void update();

    // This frame's nodes from the eye (`eye_local`: in a tile's space).
    // The depth passes' entries written; the colour passes' after them.
    void select(const std::function<glm::dvec3(TileKey)>& eye_local);
    [[nodiscard]] std::size_t selected_areas() const noexcept { return depth_entries_; }
    [[nodiscard]] std::uint64_t triangles_drawn() const noexcept { return triangles_; }

    // The colour pass: begin_colour, then for each tile colour_draws (the
    // draws in view, a patch each when it has MSTS's), then end_colour
    // (the entries sent), then the draws through draw. Several views a
    // frame (VR's eyes, probes) each their own entries.
    struct ColourDraw {
        std::uint32_t first_index = 0, index_count = 0, instance = 0;
        std::int32_t patch = -1; // MSTS's patch (its material in group 0), -1 none
    };
    void begin_colour();
    void colour_draws(TileKey key, const Frustum& frustum, const glm::vec3& tile_offset,
                      const std::function<std::uint32_t(const glm::vec3&, float)>& ring_of, std::vector<ColourDraw>& out);
    void end_colour();
    // Binds the pipeline (by the path; a tile without holes), the grid and group 3.
    void bind_colour(WGPURenderPassEncoder pass, bool experimental);
    // A tile's colour pipeline: with holes one that discards their cells.
    [[nodiscard]] WGPURenderPipeline colour_pipeline(TileKey key, bool experimental) const;
    static void draw(WGPURenderPassEncoder pass, const ColourDraw& draw);

    // A tile's depth: its areas in `frustum` with the depth pass's
    // pipeline for `kind`, group 0 (the depth uniform) bound by the caller.
    void draw_depth(WGPURenderPassEncoder pass, TileKey key, const Frustum& frustum, const glm::vec3& tile_offset, DepthPassKind kind);

    // The mean colour (linear light) of the layers over each patch's area
    // (16 x 16, rows north to south) once their textures are in; none for
    // a tile without layers or while they load (the rays' materials).
    [[nodiscard]] std::optional<std::vector<glm::vec3>> layer_albedo(TileKey key) const;

    // Bytes on the GPU (heights, tables, weights, palette).
    [[nodiscard]] std::uint64_t gpu_bytes() const noexcept;
    [[nodiscard]] std::size_t pending_loads() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::size_t depth_entries_ = 0;
    std::uint64_t triangles_ = 0;
};
#endif

} // namespace openrts::renderer::detail
