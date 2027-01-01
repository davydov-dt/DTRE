// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/height_field.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include <openrts/assets/container.hpp>

namespace openrts::assets {

namespace {

// A sample of a tile's grid, past its edges into the neighbours'.
[[nodiscard]] std::optional<float> sample_of(const HeightField& field, const std::shared_ptr<const HeightGrid>& grid,
                                             std::int32_t tile_x, std::int32_t tile_z, std::int64_t row, std::int64_t column,
                                             const std::function<std::shared_ptr<const HeightGrid>(std::int32_t, std::int32_t)>& load) {
    const auto samples = static_cast<std::int64_t>(grid->samples);
    if (row >= 0 && column >= 0 && row < samples && column < samples) return grid->heights[static_cast<std::size_t>(row * samples + column)];
    const auto cells = static_cast<std::int64_t>(grid->cells);
    std::int64_t r = row, c = column;
    std::int32_t x = tile_x, z = tile_z;
    while (c >= samples) {
        c -= cells;
        ++x;
    }
    while (c < 0) {
        c += cells;
        --x;
    }
    while (r >= samples) {
        r -= cells;
        --z;
    }
    while (r < 0) {
        r += cells;
        ++z;
    }
    const auto neighbour = load(x, z);
    if (!neighbour) return std::nullopt;
    if (neighbour->cells == grid->cells && neighbour->spacing == grid->spacing)
        return neighbour->heights[static_cast<std::size_t>(r * samples + c)];
    // A neighbour of another grid (MSTS's beside openRTS's): its own
    // triangles' height at the same place, just inside it (its north or
    // east edge is the next tile's by HeightField::height: from there that
    // tile's edge sample asked for this one's, back and forth for ever when
    // an own tile lay south of an MSTS one; the map editor's, 2026-12-18).
    const double half = static_cast<double>(grid->cells) * grid->spacing * 0.5;
    const double inside = half - 1e-6;
    return field.height(x, z, std::clamp(static_cast<double>(c) * grid->spacing - half, -half, inside),
                        std::clamp(half - static_cast<double>(r) * grid->spacing, -half, inside));
}

// The cell (r0, c0) holding a point of a tile and the point's place in it.
struct Cell {
    std::int64_t r0 = 0, c0 = 0;
    float fr = 0.0f, fc = 0.0f;
};

[[nodiscard]] Cell cell_of(const HeightGrid& grid, const double x, const double z) {
    const double half = static_cast<double>(grid.cells) * grid.spacing * 0.5;
    const double column = (x + half) / grid.spacing;
    const double row = (half - z) / grid.spacing;
    const auto last = static_cast<std::int64_t>(grid.cells) - 1;
    Cell cell;
    cell.c0 = std::clamp(static_cast<std::int64_t>(std::floor(column)), std::int64_t{0}, last);
    cell.r0 = std::clamp(static_cast<std::int64_t>(std::floor(row)), std::int64_t{0}, last);
    cell.fc = static_cast<float>(column - static_cast<double>(cell.c0));
    cell.fr = static_cast<float>(row - static_cast<double>(cell.r0));
    return cell;
}

[[nodiscard]] bool hole_at(const HeightGrid& grid, const Cell& cell) {
    if (grid.holes.empty()) return false;
    const auto at = static_cast<std::size_t>(cell.r0) * grid.cells + static_cast<std::size_t>(cell.c0);
    return at / 8 < grid.holes.size() && (grid.holes[at / 8] >> (at % 8) & 1) != 0;
}

// Into the tile that holds a point (metres from a tile's centre).
void into_tile(const HeightGrid& grid, std::int32_t& tile_x, std::int32_t& tile_z, double& x, double& z, bool& moved) {
    const double size = static_cast<double>(grid.cells) * grid.spacing;
    const double half = size * 0.5;
    const auto shift_x = static_cast<std::int32_t>(std::floor((x + half) / size));
    const auto shift_z = static_cast<std::int32_t>(std::floor((z + half) / size));
    moved = shift_x != 0 || shift_z != 0;
    tile_x += shift_x;
    tile_z += shift_z;
    x -= shift_x * size;
    z -= shift_z * size;
}

} // namespace

HeightGrid height_grid(const formats::TerrainTile& msts) {
    HeightGrid grid;
    grid.samples = msts.sample_count;
    grid.cells = msts.sample_count;
    grid.spacing = msts.sample_size;
    grid.heights.resize(static_cast<std::size_t>(grid.samples) * grid.samples);
    for (std::uint32_t r = 0; r < grid.samples; ++r) {
        for (std::uint32_t c = 0; c < grid.samples; ++c) grid.heights[static_cast<std::size_t>(r) * grid.samples + c] = msts.height(r, c);
    }
    // Hidden quads (_f.raw's bit 0x04): no ground there, as the renderer
    // cuts them (a cell is the quad from its sample on).
    if (!msts.flags.empty()) {
        for (std::uint32_t r = 0; r < grid.cells; ++r) {
            for (std::uint32_t c = 0; c < grid.cells; ++c) {
                if (!msts.hidden(r, c)) continue;
                if (grid.holes.empty()) grid.holes.assign((static_cast<std::size_t>(grid.cells) * grid.cells + 7) / 8, 0);
                const auto at = static_cast<std::size_t>(r) * grid.cells + c;
                grid.holes[at / 8] = static_cast<std::uint8_t>(grid.holes[at / 8] | (1u << (at % 8)));
            }
        }
    }
    return grid;
}

HeightGrid height_grid(const TerrainTile& own) {
    HeightGrid grid;
    grid.samples = terrain_samples;
    grid.cells = terrain_cells;
    grid.spacing = terrain_spacing;
    grid.heights.resize(own.heights.size());
    for (std::size_t i = 0; i < own.heights.size(); ++i) grid.heights[i] = static_cast<float>(own.floor + own.step * own.heights[i]);
    grid.holes = own.holes;
    return grid;
}

HeightField::Loader HeightField::msts_tiles(const core::Vfs& vfs, core::VirtualPath tiles) {
    return [&vfs, tiles = std::move(tiles)](const std::int32_t tile_x, const std::int32_t tile_z) -> std::shared_ptr<const HeightGrid> {
        const auto tile = formats::load_terrain_tile(vfs, tiles, tile_x, tile_z);
        if (!tile.ok() || tile.sample_count < 2 || tile.sample_size <= 0.0f) return nullptr;
        return std::make_shared<const HeightGrid>(height_grid(tile));
    };
}

HeightField::Loader HeightField::route_tiles(const core::Vfs& vfs, core::VirtualPath route) {
    auto msts = msts_tiles(vfs, route.resolve("TILES").value_or(route));
    return [&vfs, route = std::move(route), msts = std::move(msts)](const std::int32_t tile_x,
                                                                    const std::int32_t tile_z) -> std::shared_ptr<const HeightGrid> {
        const auto name = "Terrain/" + std::to_string(tile_x) + "_" + std::to_string(tile_z) + ".terrain.json5.orc";
        if (const auto path = route.resolve(name)) {
            if (const auto bytes = vfs.read(*path)) {
                std::string error;
                if (const auto container = read_container(*bytes, error)) {
                    if (const auto tile = terrain_tile_from_container(*container, error)) return std::make_shared<const HeightGrid>(height_grid(*tile));
                }
            }
        }
        return msts(tile_x, tile_z);
    };
}

std::shared_ptr<const HeightGrid> HeightField::load(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto key = std::pair{tile_x, tile_z};
    {
        const std::lock_guard lock(mutex_);
        if (const auto found = cache_.find(key); found != cache_.end()) return found->second;
    }
    // Read outside the lock (a tile takes a while); the first one kept.
    auto grid = loader_ ? loader_(tile_x, tile_z) : nullptr;
    if (grid && (grid->cells < 2 || grid->samples < grid->cells || grid->spacing <= 0.0 ||
                 grid->heights.size() != static_cast<std::size_t>(grid->samples) * grid->samples))
        grid.reset();
    const std::lock_guard lock(mutex_);
    return cache_.emplace(key, std::move(grid)).first->second;
}

std::optional<float> HeightField::height(const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double z) const {
    return sample(tile_x, tile_z, x, z, true);
}

std::optional<float> HeightField::surface(const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double z) const {
    return sample(tile_x, tile_z, x, z, false);
}

std::optional<float> HeightField::sample(std::int32_t tile_x, std::int32_t tile_z, double x, double z, const bool cut) const {
    auto grid = load(tile_x, tile_z);
    if (!grid) return std::nullopt;
    bool moved = false;
    into_tile(*grid, tile_x, tile_z, x, z, moved);
    if (moved) {
        grid = load(tile_x, tile_z);
        if (!grid) return std::nullopt;
    }
    const auto cell = cell_of(*grid, x, z);
    if (cut && hole_at(*grid, cell)) return std::nullopt;
    const auto loader = [this](const std::int32_t tx, const std::int32_t tz) { return load(tx, tz); };
    const auto at = [&](const std::int64_t r, const std::int64_t c) { return sample_of(*this, grid, tile_x, tile_z, r, c, loader); };
    const auto a = at(cell.r0, cell.c0);
    const auto b = at(cell.r0, cell.c0 + 1);
    const auto c = at(cell.r0 + 1, cell.c0);
    const auto d = at(cell.r0 + 1, cell.c0 + 1);
    if (!a || !b || !c || !d) return std::nullopt;
    const float fc = cell.fc, fr = cell.fr;
    if ((cell.r0 % 2) == (cell.c0 % 2)) { // diagonal a-d
        if (fc >= fr) return *a + (*b - *a) * fc + (*d - *b) * fr;
        return *a + (*c - *a) * fr + (*d - *c) * fc;
    }
    // diagonal b-c
    if (fc + fr <= 1.0f) return *a + (*b - *a) * fc + (*c - *a) * fr;
    return *d + (*c - *d) * (1.0f - fc) + (*b - *d) * (1.0f - fr);
}

std::optional<std::array<float, 3>> HeightField::normal(std::int32_t tile_x, std::int32_t tile_z, double x, double z) const {
    auto grid = load(tile_x, tile_z);
    if (!grid) return std::nullopt;
    bool moved = false;
    into_tile(*grid, tile_x, tile_z, x, z, moved);
    if (moved) {
        grid = load(tile_x, tile_z);
        if (!grid) return std::nullopt;
    }
    const auto cell = cell_of(*grid, x, z);
    if (hole_at(*grid, cell)) return std::nullopt;
    const auto loader = [this](const std::int32_t tx, const std::int32_t tz) { return load(tx, tz); };
    const auto at = [&](const std::int64_t r, const std::int64_t c) { return sample_of(*this, grid, tile_x, tile_z, r, c, loader); };
    const auto a = at(cell.r0, cell.c0);
    const auto b = at(cell.r0, cell.c0 + 1);
    const auto c = at(cell.r0 + 1, cell.c0);
    const auto d = at(cell.r0 + 1, cell.c0 + 1);
    if (!a || !b || !c || !d) return std::nullopt;
    // The height's change a cell east (columns) and a cell south (rows) on
    // the point's triangle.
    float east = 0.0f, south = 0.0f;
    if ((cell.r0 % 2) == (cell.c0 % 2)) {
        if (cell.fc >= cell.fr) {
            east = *b - *a;
            south = *d - *b;
        } else {
            east = *d - *c;
            south = *c - *a;
        }
    } else if (cell.fc + cell.fr <= 1.0f) {
        east = *b - *a;
        south = *c - *a;
    } else {
        east = *d - *c;
        south = *d - *b;
    }
    const auto size = static_cast<float>(grid->spacing);
    // Up x the slopes: (-dh/dx, 1, -dh/dz), z north (a row south is -z).
    const float nx = -east / size, nz = south / size;
    const float length = std::sqrt(nx * nx + 1.0f + nz * nz);
    return std::array<float, 3>{nx / length, 1.0f / length, nz / length};
}

std::optional<double> HeightField::ray(const std::int32_t tile_x, const std::int32_t tile_z, const std::array<double, 3>& origin,
                                       const std::array<double, 3>& direction, const double range) const {
    const double length = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
    if (!(length > 0.0) || !(range > 0.0)) return std::nullopt;
    const std::array<double, 3> unit{direction[0] / length, direction[1] / length, direction[2] / length};
    const auto above = [&](const double t) -> std::optional<double> {
        const auto h = height(tile_x, tile_z, origin[0] + unit[0] * t, origin[2] + unit[2] * t);
        if (!h) return std::nullopt;
        return origin[1] + unit[1] * t - static_cast<double>(*h);
    };
    // Steps of half a cell; a crossing found by halving.
    const auto grid = load(tile_x, tile_z);
    const double step = grid ? grid->spacing * 0.5 : 1.0;
    std::optional<double> previous_t;
    for (double t = 0.0;; t = (std::min)(t + step, range)) {
        const auto d = above(t);
        if (d && *d <= 0.0) {
            if (!previous_t) return t;
            double low = *previous_t, high = t;
            for (int i = 0; i < 32; ++i) {
                const double middle = (low + high) * 0.5;
                const auto m = above(middle);
                if (m && *m <= 0.0) high = middle;
                else low = middle;
            }
            return high;
        }
        previous_t = d ? std::optional<double>(t) : std::nullopt;
        if (t >= range) break;
    }
    return std::nullopt;
}

std::optional<HeightField::Grid> HeightField::grid(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto g = load(tile_x, tile_z);
    if (!g) return std::nullopt;
    return Grid{.size = g->spacing, .count = static_cast<std::int64_t>(g->cells)};
}

std::optional<float> HeightField::corner(const std::int32_t tile_x, const std::int32_t tile_z, const std::int64_t row, const std::int64_t column) const {
    const auto g = load(tile_x, tile_z);
    if (!g) return std::nullopt;
    const auto loader = [this](const std::int32_t tx, const std::int32_t tz) { return load(tx, tz); };
    return sample_of(*this, g, tile_x, tile_z, row, column, loader);
}

void HeightField::forget(const std::int32_t tile_x, const std::int32_t tile_z) {
    const std::lock_guard lock(mutex_);
    cache_.erase(std::pair{tile_x, tile_z});
}

void HeightField::forget_all() {
    const std::lock_guard lock(mutex_);
    cache_.clear();
}

TerrainTile terrain_tile_from_msts(const HeightField& msts_field, const formats::TerrainTile& msts) {
    TerrainTile own;
    own.tile_x = msts.tile_x;
    own.tile_z = msts.tile_z;
    if (!msts.ok() || msts.sample_count != 256 || msts.patches_per_side != 16 || msts.patches.size() != 256) return own;
    // The 2 m samples on MSTS's triangles; past the tile's own samples (its
    // last row and column) the neighbours' as MSTS draws them, else its edge.
    std::vector<float> metres(static_cast<std::size_t>(terrain_samples) * terrain_samples);
    const double half = terrain_tile_size * 0.5;
    for (std::uint32_t r = 0; r < terrain_samples; ++r) {
        for (std::uint32_t c = 0; c < terrain_samples; ++c) {
            // A sample on an edge just inside it (the tile's own triangles
            // hold it; a neighbour may be missing).
            const double x = std::clamp(static_cast<double>(c) * terrain_spacing - half, -half + 1e-6, half - 1e-6);
            const double z = std::clamp(half - static_cast<double>(r) * terrain_spacing, -half + 1e-6, half - 1e-6);
            // The ground under a hole too (its edges are its neighbours').
            auto h = msts_field.surface(msts.tile_x, msts.tile_z, x, z);
            if (!h) {
                // No neighbour east or south (its last quads need its
                // samples): the tile's own last column and row carried on,
                // on their triangles (no nearest sample: 18 cm off on a
                // slope of Kievskij hod).
                const double last = half - static_cast<double>(msts.sample_size) - 1e-6;
                h = msts_field.surface(msts.tile_x, msts.tile_z, (std::min)(x, last), (std::max)(z, -last));
            }
            if (!h) {
                const auto row = (std::min)(r / 4, 255u), column = (std::min)(c / 4, 255u);
                h = msts.height(row, column);
            }
            metres[static_cast<std::size_t>(r) * terrain_samples + c] = *h;
        }
    }
    set_terrain_heights(own, metres);
    own.patch_shaders = msts.shaders;
    own.patches_per_side = msts.patches_per_side;
    own.patches = msts.patches;
    // Hidden quads (_f.raw's bit 0x04) as holes: an 8 m quad is 4 x 4 cells.
    if (!msts.flags.empty()) {
        constexpr std::uint32_t quad_cells = terrain_cells / 256;
        for (std::uint32_t r = 0; r < 256; ++r) {
            for (std::uint32_t c = 0; c < 256; ++c) {
                if (!msts.hidden(r, c)) continue;
                if (own.holes.empty()) own.holes.assign(static_cast<std::size_t>(terrain_cells) * terrain_cells / 8, 0);
                for (std::uint32_t cr = r * quad_cells; cr < (r + 1) * quad_cells; ++cr)
                    for (std::uint32_t cc = c * quad_cells; cc < (c + 1) * quad_cells; ++cc) set_cell_bit(own.holes, cr, cc, true);
            }
        }
    }
    bool any_water = false;
    TerrainWater water;
    water.mask.assign(static_cast<std::size_t>(terrain_cells) * terrain_cells / 8, 0);
    constexpr std::uint32_t patch_cells = terrain_cells / 16;
    for (std::uint32_t pr = 0; pr < 16; ++pr) {
        for (std::uint32_t pc = 0; pc < 16; ++pc) {
            if ((msts.patches[static_cast<std::size_t>(pr) * 16 + pc].flags & 0xC0u) == 0) continue;
            any_water = true;
            for (std::uint32_t r = pr * patch_cells; r < (pr + 1) * patch_cells; ++r) {
                for (std::uint32_t c = pc * patch_cells; c < (pc + 1) * patch_cells; ++c) set_cell_bit(water.mask, r, c, true);
            }
        }
    }
    if (any_water) {
        const auto given = msts.water_heights.value_or(std::array<float, 4>{});
        const float sw = given[0];
        water.heights = {sw, given[1] != 0.0f ? given[1] : sw, given[2] != 0.0f ? given[2] : sw, given[3] != 0.0f ? given[3] : sw};
        own.water = std::move(water);
    }
    return own;
}

} // namespace openrts::assets
