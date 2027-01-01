// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The ground's height under a point as the terrain's triangles have it
// (docs/editor.md, 3.2): one sampler for MSTS's tiles (8 m, 256 samples a
// side, the last row and column the neighbours') and openRTS's own (2 m,
// 1025, edges shared). The rule is the terrain mesh's (TerrainRenderer):
// each 2 x 2 block of cells fanned round its middle sample, so a cell's
// diagonal alternates in a checkerboard. Transfers and forests lie on it,
// the people walk on it, the editor's brushes hit it. Safe from several
// threads.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/terrain.hpp>

namespace openrts::assets {

// One tile's heights as the sampler reads them (an MSTS tile's hidden
// quads, _f.raw's bit 0x04, its holes).
struct HeightGrid {
    std::uint32_t samples = 0;       // a side
    std::uint32_t cells = 0;         // a side: MSTS's `samples` (its last ones the neighbours'), openRTS's samples - 1
    double spacing = 0.0;            // metres between samples
    std::vector<float> heights;      // samples x samples, row 0 the north edge, column 0 the west
    std::vector<std::uint8_t> holes; // a bit a cell (cells x cells, as TerrainTile::holes); empty: none
};
[[nodiscard]] HeightGrid height_grid(const formats::TerrainTile& msts);
[[nodiscard]] HeightGrid height_grid(const TerrainTile& own);

class HeightField {
public:
    // A tile's grid by its (x, z); nullptr where there is none.
    using Loader = std::function<std::shared_ptr<const HeightGrid>(std::int32_t tile_x, std::int32_t tile_z)>;
    explicit HeightField(Loader loader) : loader_(std::move(loader)) {}

    // MSTS's tiles in a route's TILES folder.
    [[nodiscard]] static Loader msts_tiles(const core::Vfs& vfs, core::VirtualPath tiles);
    // A route's own tiles (Terrain/<x>_<z>.terrain.json5.orc, a built
    // openRTS route's), MSTS's in its TILES where it has none.
    [[nodiscard]] static Loader route_tiles(const core::Vfs& vfs, core::VirtualPath route);

    // The height (m) at metres (x east, z north) from the centre of tile
    // (tile_x, tile_z), the point in whichever tile holds it; nullopt off
    // the terrain or over a hole.
    [[nodiscard]] std::optional<float> height(std::int32_t tile_x, std::int32_t tile_z, double x, double z) const;
    // The ground's triangles there whether a hole cuts them or not (a
    // hole's edges are the ground beside it).
    [[nodiscard]] std::optional<float> surface(std::int32_t tile_x, std::int32_t tile_z, double x, double z) const;
    // The same (the renderer's name).
    [[nodiscard]] std::optional<float> at(std::int32_t tile_x, std::int32_t tile_z, double x, double z) const { return height(tile_x, tile_z, x, z); }
    // The surface's normal there (x east, y up, z north; its triangle's).
    [[nodiscard]] std::optional<std::array<float, 3>> normal(std::int32_t tile_x, std::int32_t tile_z, double x, double z) const;
    // Where a ray from `origin` (metres from the tile's centre: x east, y up,
    // z north) along `direction` (any length) first meets the ground: its
    // distance along the unit direction, within `range` m.
    [[nodiscard]] std::optional<double> ray(std::int32_t tile_x, std::int32_t tile_z, const std::array<double, 3>& origin,
                                            const std::array<double, 3>& direction, double range) const;

    // A tile's cells: their size (m) and count a side.
    struct Grid {
        double size = 0.0;
        std::int64_t count = 0;
    };
    [[nodiscard]] std::optional<Grid> grid(std::int32_t tile_x, std::int32_t tile_z) const;
    // Sample (row, column) counted from tile (tile_x, tile_z)'s first, rows
    // growing south, past its edges into the neighbours' (row r, column c at
    // x = c * size - half, z = half - r * size).
    [[nodiscard]] std::optional<float> corner(std::int32_t tile_x, std::int32_t tile_z, std::int64_t row, std::int64_t column) const;

    // A tile read again on its next use (an edited one); every tile.
    void forget(std::int32_t tile_x, std::int32_t tile_z);
    void forget_all();

private:
    [[nodiscard]] std::shared_ptr<const HeightGrid> load(std::int32_t tile_x, std::int32_t tile_z) const;
    [[nodiscard]] std::optional<float> sample(std::int32_t tile_x, std::int32_t tile_z, double x, double z, bool cut) const;

    Loader loader_;
    mutable std::mutex mutex_;
    mutable std::map<std::pair<std::int32_t, std::int32_t>, std::shared_ptr<const HeightGrid>> cache_;
};

// An MSTS tile as openRTS's own (docs/editor.md 3.5): its 2 m heights the
// MSTS ground there by its triangles (`msts_field` over MSTS's tiles, so its
// east and south edges take the neighbours' samples as MSTS draws them), its
// patches the patch layer (their texture coordinates as MSTS's: 16 to a
// patch's side), its water patches (flags 0xC0) water cells with its
// corners' heights (a corner given as 0 the south-west one's, as MSTS
// spreads them), its hidden quads (`_f.raw`'s bit 0x04) holes of 4 x 4
// cells. No layers. Empty heights when `msts` is not a 256-sample tile of
// 16 x 16 patches.
[[nodiscard]] TerrainTile terrain_tile_from_msts(const HeightField& msts_field, const formats::TerrainTile& msts);

} // namespace openrts::assets
