// openRTS's own terrain tile and the height sampler (docs/editor.md, 3.2):
// the floor and step, the container and the sources there and back, the
// min/max tree, the sampler's rule against MSTS's, an MSTS tile turned into
// openRTS's own giving the same ground, shared edges, rays.

#include <cmath>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <openrts/assets/container.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/terrain.hpp>

using namespace openrts;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

// A synthetic MSTS tile: 256 samples of 8 m, random heights.
[[nodiscard]] formats::TerrainTile msts_tile(const std::int32_t x, const std::int32_t z, std::mt19937& random) {
    formats::TerrainTile tile;
    tile.tile_x = x;
    tile.tile_z = z;
    tile.sample_count = 256;
    tile.sample_size = 8.0f;
    tile.sample_floor = 80.0f;
    tile.sample_scale = 0.01f;
    tile.heights.resize(256 * 256);
    for (auto& h : tile.heights) h = static_cast<std::uint16_t>(random() % 6000);
    return tile;
}

// RTS's rule as openRTS's renderer had it (renderer/src/terrain_heights.hpp
// before 3.2), on one MSTS tile and its neighbours.
[[nodiscard]] std::optional<float> old_rule(const std::map<std::pair<int, int>, formats::TerrainTile>& tiles, std::int32_t tile_x,
                                            std::int32_t tile_z, double x, double z) {
    const auto sample = [&](std::int32_t tx, std::int32_t tz, std::int64_t row, std::int64_t column) -> std::optional<float> {
        const std::int64_t n = 256;
        while (column >= n) {
            column -= n;
            ++tx;
        }
        while (row >= n) {
            row -= n;
            --tz;
        }
        const auto found = tiles.find({tx, tz});
        if (found == tiles.end()) return std::nullopt;
        return found->second.height(static_cast<std::uint32_t>(row), static_cast<std::uint32_t>(column));
    };
    const double half = 1024.0;
    const double column = (x + half) / 8.0;
    const double row = (half - z) / 8.0;
    const auto c0 = static_cast<std::int64_t>(std::floor(column));
    const auto r0 = static_cast<std::int64_t>(std::floor(row));
    const auto fc = static_cast<float>(column - static_cast<double>(c0));
    const auto fr = static_cast<float>(row - static_cast<double>(r0));
    const auto a = sample(tile_x, tile_z, r0, c0), b = sample(tile_x, tile_z, r0, c0 + 1);
    const auto c = sample(tile_x, tile_z, r0 + 1, c0), d = sample(tile_x, tile_z, r0 + 1, c0 + 1);
    if (!a || !b || !c || !d) return std::nullopt;
    if ((r0 % 2) == (c0 % 2)) {
        if (fc >= fr) return *a + (*b - *a) * fc + (*d - *b) * fr;
        return *a + (*c - *a) * fr + (*d - *c) * fc;
    }
    if (fc + fr <= 1.0f) return *a + (*b - *a) * fc + (*c - *a) * fr;
    return *d + (*c - *d) * (1.0f - fc) + (*b - *d) * (1.0f - fr);
}

void floor_step_checks() {
    const auto [floor, step] = assets::terrain_floor_step(100.004, 200.0);
    check(std::abs(floor - 100.0) < 1e-9 && step == 0.01, "1 cm a step over 100 m, the floor to the centimetre below");
    check(assets::terrain_floor_step(0.0, 655.35).second == 0.01, "1 cm up to 655.35 m");
    check(std::abs(assets::terrain_floor_step(0.0, 700.0).second - 0.02) < 1e-12, "2 cm over 700 m");
    check(assets::terrain_floor_step(-50.0, 1300.0).second * 65535.0 >= 1350.0, "the step holds the span");
    const auto flat = assets::flat_terrain_tile(3, -4, 123.456);
    check(flat.heights.size() == assets::terrain_samples * assets::terrain_samples && std::abs(flat.height(500, 500) - 123.456f) < 0.006f,
          "a flat tile at its height");
}

void tile_checks() {
    std::mt19937 random(1209);
    assets::TerrainTile tile;
    tile.tile_x = -7;
    tile.tile_z = 12;
    std::vector<float> metres(assets::terrain_samples * assets::terrain_samples);
    for (std::uint32_t r = 0; r < assets::terrain_samples; ++r) {
        for (std::uint32_t c = 0; c < assets::terrain_samples; ++c)
            metres[r * assets::terrain_samples + c] = 150.0f + 40.0f * std::sin(r * 0.013f) * std::cos(c * 0.007f) + static_cast<float>(random() % 100) * 0.001f;
    }
    check(assets::set_terrain_heights(tile, metres), "heights set");
    check(!assets::set_terrain_heights(tile, std::vector<float>(10)), "a wrong count refused");
    float worst = 0.0f;
    for (std::uint32_t r = 0; r < assets::terrain_samples; r += 7) {
        for (std::uint32_t c = 0; c < assets::terrain_samples; c += 5)
            worst = std::max(worst, std::abs(tile.height(r, c) - metres[r * assets::terrain_samples + c]));
    }
    check(worst <= 0.0051f, "heights kept to half a centimetre (" + std::to_string(worst) + ")");

    // The min/max tree: 16 x 16 leaves up to the tile.
    check(tile.min_max.levels.size() == 5 && tile.min_max.levels[0].size() == 256 && tile.min_max.levels[4].size() == 1, "the min/max tree's levels");
    std::uint16_t low = 65535, high = 0;
    for (const auto h : tile.heights) {
        low = std::min(low, h);
        high = std::max(high, h);
    }
    check(tile.min_max.levels[4][0][0] == low && tile.min_max.levels[4][0][1] == high, "the root's min and max the tile's");
    // An edit at a leaf's corner (sample 64, 64: four leaves) updated alone.
    tile.heights[64 * assets::terrain_samples + 64] = 65535;
    assets::update_terrain_min_max(tile, 63, 63, 2, 2);
    check(tile.min_max.levels[0][0][1] == 65535 && tile.min_max.levels[0][1][1] == 65535 && tile.min_max.levels[0][16][1] == 65535 &&
              tile.min_max.levels[0][17][1] == 65535 && tile.min_max.levels[0][2][1] != 65535 && tile.min_max.levels[4][0][1] == 65535,
          "an edit's leaves and their parents updated");
    tile.heights[64 * assets::terrain_samples + 64] = 100;
    assets::update_terrain_min_max(tile);

    // Layers, weights, holes, water, patches.
    tile.layers = {{.material = "MATERIALS/grass.material.json5", .tiling = 4.0f, .height_blend = 0.1f},
                   {.material = "MATERIALS/rock.material.json5", .tiling = 8.0f}};
    tile.weights[0].resize(assets::terrain_cells * assets::terrain_cells * 4);
    for (auto& w : tile.weights[0]) w = static_cast<std::uint8_t>(random());
    assets::set_cell_bit(tile.holes, 10, 20, true);
    assets::set_cell_bit(tile.holes, 1023, 1023, true);
    assets::TerrainWater water;
    water.heights = {101.5f, 101.5f, 101.0f, 101.0f};
    assets::set_cell_bit(water.mask, 500, 600, true);
    tile.water = water;
    tile.patch_shaders = {{.name = "DetailTerrain", .textures = {"grass.ace", "microtex.ace"}}};
    tile.patches_per_side = 2;
    for (int i = 0; i < 4; ++i) {
        formats::TerrainPatch p;
        p.flags = static_cast<std::uint32_t>(i == 3 ? 0xC0 : 0);
        p.centre[0] = 64.0f + i;
        p.u0 = 0.25f * i;
        p.du_dx = 0.125f;
        p.error_bias = 1.0f;
        tile.patches.push_back(p);
    }
    check(tile.hole(10, 20) && !tile.hole(10, 21) && tile.hole(1023, 1023), "holes a bit a cell");
    check(tile.water_at(500, 600) && !tile.water_at(500, 601), "water's cells");
    check(std::abs(tile.water_height(0.5f, 0.0f) - 101.0f) < 1e-5f && std::abs(tile.water_height(0.5f, 1.0f) - 101.5f) < 1e-5f, "water's height spread");

    const auto same = [&](const assets::TerrainTile& b, const std::string& how) {
        check(b.tile_x == tile.tile_x && b.tile_z == tile.tile_z && b.floor == tile.floor && b.step == tile.step, how + ": the tile, floor and step");
        check(b.heights == tile.heights, how + ": the heights");
        check(b.layers == tile.layers, how + ": the layers");
        check(b.weights[0] == tile.weights[0] && b.weights[1].empty(), how + ": the weights");
        check(b.holes == tile.holes, how + ": the holes");
        check(b.water && b.water->heights == tile.water->heights && b.water->mask == tile.water->mask, how + ": the water");
        check(b.patches_per_side == 2 && b.patches.size() == 4 && b.patches[3].flags == 0xC0 && b.patches[2].u0 == 0.5f && b.patches[1].centre[0] == 65.0f &&
                  b.patch_shaders.size() == 1 && b.patch_shaders[0].textures.size() == 2,
              how + ": the patches");
        check(b.min_max.levels == tile.min_max.levels, how + ": the min/max tree");
    };
    {
        const auto bytes = assets::write_container(assets::terrain_tile_container(tile));
        std::string error;
        const auto container = assets::read_container(bytes, error);
        check(container.has_value(), "the container read: " + error);
        if (container) {
            const auto back = assets::terrain_tile_from_container(*container, error);
            check(back.has_value(), "the tile from its container: " + error);
            if (back) same(*back, "container");
        }
        std::cout << "terrain tile built: " << bytes.size() / 1024 << " KB" << std::endl;
    }
    {
        const auto sources = assets::terrain_tile_sources(tile);
        check(sources.files.contains("-7_12.height.png") && sources.files.contains("-7_12.splat0.png") && !sources.files.contains("-7_12.splat1.png") &&
                  sources.files.contains("-7_12.holes.png") && sources.files.contains("-7_12.water.png"),
              "the sources' images");
        const auto imported = assets::import_terrain_tile(sources.description, "-7_12.terrain.json5", [&](const std::string_view name) -> std::optional<std::string> {
            const auto found = sources.files.find(std::string(name));
            if (found == sources.files.end()) return std::nullopt;
            return found->second;
        });
        check(imported.ok(), "the sources read back: " + imported.error);
        check(imported.warnings.empty(), "the sources read without warnings" + (imported.warnings.empty() ? std::string() : ": " + imported.warnings[0]));
        if (imported.ok()) same(imported.tile, "sources");
        const auto bad = assets::import_terrain_tile("{ format: 'openrts-terrain/1' }", "-7_12.terrain.json5", [](std::string_view) { return std::nullopt; });
        check(!bad.ok() && bad.error.find("height.png") != std::string::npos, "the heights' image required");
        const auto other = assets::import_terrain_tile("{ format: 'x' }", "-7_12.terrain.json5", [](std::string_view) { return std::nullopt; });
        check(!other.ok(), "another format refused");
    }
    check(assets::terrain_tile_of("12_-3.terrain.json5") == std::pair{12, -3} && assets::terrain_tile_of("-5_7.Terrain.JSON5.orc") == std::pair{-5, 7} &&
              !assets::terrain_tile_of("x_1.terrain.json5") && !assets::terrain_tile_of("1_2.scene.json5"),
          "a tile's (x, z) by its name");
}

void sampler_checks() {
    std::mt19937 random(77);
    // 3 x 3 MSTS tiles of random heights round (10, 20).
    std::map<std::pair<int, int>, formats::TerrainTile> msts;
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dz = -1; dz <= 1; ++dz) msts[{10 + dx, 20 + dz}] = msts_tile(10 + dx, 20 + dz, random);
    }
    const assets::HeightField on_msts([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        const auto found = msts.find({x, z});
        if (found == msts.end()) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(found->second));
    });
    // The rule as the renderer had it, at random points (across the tile's
    // east and south edges too).
    std::uniform_real_distribution<double> across(-1024.0, 1024.0);
    float worst = 0.0f;
    int missing = 0;
    for (int i = 0; i < 100000; ++i) {
        const double x = across(random), z = across(random);
        const auto a = on_msts.height(10, 20, x, z);
        const auto b = old_rule(msts, 10, 20, x, z);
        if (!a || !b) {
            ++missing;
            continue;
        }
        worst = std::max(worst, std::abs(*a - *b));
    }
    check(missing == 0 && worst < 1e-4f, "MSTS's rule as the renderer had it (" + std::to_string(worst) + " m, " + std::to_string(missing) + " missing)");
    check(on_msts.grid(10, 20) && on_msts.grid(10, 20)->count == 256 && on_msts.grid(10, 20)->size == 8.0, "an MSTS tile's grid");
    check(on_msts.corner(10, 20, 256, 3) == msts.at({10, 19}).height(0, 3), "a sample past the south edge the neighbour's first");
    check(!on_msts.height(30, 30, 0.0, 0.0), "no ground without a tile");

    // The middle MSTS tile turned into openRTS's own: its 2 m samples the
    // MSTS ground there. The 2 m checkerboard has MSTS's 8 m diagonals as
    // edges, so the ground is the same but for the heights' step.
    assets::TerrainTile own;
    own.tile_x = 10;
    own.tile_z = 20;
    std::vector<float> metres(assets::terrain_samples * assets::terrain_samples);
    for (std::uint32_t r = 0; r < assets::terrain_samples; ++r) {
        for (std::uint32_t c = 0; c < assets::terrain_samples; ++c) {
            const auto h = on_msts.height(10, 20, c * 2.0 - 1024.0, 1024.0 - r * 2.0);
            metres[r * assets::terrain_samples + c] = h.value_or(0.0f);
        }
    }
    assets::set_terrain_heights(own, metres);
    const assets::HeightField on_own([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        if (x != 10 || z != 20) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(own));
    });
    worst = 0.0f;
    std::uniform_real_distribution<double> inside(-1023.9, 1023.9);
    for (int i = 0; i < 100000; ++i) {
        const double x = inside(random), z = inside(random);
        const auto a = on_own.height(10, 20, x, z);
        const auto b = on_msts.height(10, 20, x, z);
        if (a && b) worst = std::max(worst, std::abs(*a - *b));
        else ++missing;
    }
    check(missing == 0 && worst <= static_cast<float>(own.step) * 0.5f + 1e-4f,
          "an MSTS tile turned into openRTS's own: the same ground to half a step (" + std::to_string(worst) + " m)");
    std::cout << "MSTS tile as openRTS's own: " << worst * 1000.0f << " mm at most" << std::endl;

    // Two own tiles side by side: their shared edge the same from either.
    assets::TerrainTile west = own, east = own;
    east.tile_x = 11;
    for (std::uint32_t r = 0; r < assets::terrain_samples; ++r) {
        for (std::uint32_t c = 0; c < assets::terrain_samples; ++c) east.heights[r * assets::terrain_samples + c] = static_cast<std::uint16_t>(random() % 5000);
        east.heights[r * assets::terrain_samples] = west.heights[r * assets::terrain_samples + assets::terrain_cells];
    }
    assets::update_terrain_min_max(east);
    const assets::HeightField pair([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        if (z != 20 || (x != 10 && x != 11)) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(x == 10 ? west : east));
    });
    worst = 0.0f;
    for (int i = 0; i < 2000; ++i) {
        const double z = inside(random);
        const auto a = pair.height(10, 20, 1023.9999, z);
        const auto b = pair.height(11, 20, -1024.0, z);
        if (a && b) worst = std::max(worst, std::abs(*a - *b));
        else ++missing;
    }
    check(missing == 0 && worst < 0.002f, "a shared edge the same from either tile (" + std::to_string(worst) + " m)");
    check(pair.corner(10, 20, 5, assets::terrain_cells) == pair.corner(11, 20, 5, 0) && pair.corner(10, 20, 5, assets::terrain_cells + 3) == pair.corner(11, 20, 5, 3),
          "samples past the east edge the neighbour's");

    // Normals and rays on a slope: 1 m up a 2 m cell east.
    assets::TerrainTile slope;
    std::vector<float> ramp(assets::terrain_samples * assets::terrain_samples);
    for (std::uint32_t r = 0; r < assets::terrain_samples; ++r) {
        for (std::uint32_t c = 0; c < assets::terrain_samples; ++c) ramp[r * assets::terrain_samples + c] = 100.0f + 0.1f * static_cast<float>(c);
    }
    assets::set_terrain_heights(slope, ramp);
    assets::set_cell_bit(slope.holes, 512, 512, true);
    const assets::HeightField on_slope([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        if (x != 0 || z != 0) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(slope));
    });
    const auto n = on_slope.normal(0, 0, 100.3, -50.7);
    const float expect = 1.0f / std::sqrt(1.0f + 0.05f * 0.05f);
    check(n && std::abs((*n)[1] - expect) < 1e-4f && (*n)[0] < -0.04f && std::abs((*n)[2]) < 1e-4f, "a slope's normal leans west");
    const auto hit = on_slope.ray(0, 0, {0.0, 200.0, 300.0}, {0.0, -1.0, 0.0}, 500.0);
    const auto ground = on_slope.height(0, 0, 0.0, 300.0);
    check(hit && ground && std::abs(*hit - (200.0 - *ground)) < 1e-3, "a ray straight down meets the ground");
    const auto miss = on_slope.ray(0, 0, {0.0, 200.0, 300.0}, {0.0, 1.0, 0.0}, 500.0);
    check(!miss, "a ray up meets nothing");
    const auto slanted = on_slope.ray(0, 0, {-500.0, 160.0, 0.0}, {1.0, -0.2, 0.0}, 2000.0);
    if (slanted) {
        const double x = -500.0 + *slanted / std::sqrt(1.04);
        const double y = 160.0 - 0.2 * *slanted / std::sqrt(1.04);
        const auto h = on_slope.height(0, 0, x, 0.0);
        check(h && std::abs(y - *h) < 1e-3, "a slanted ray stops on the ground");
    } else {
        check(false, "a slanted ray meets the slope");
    }
    check(!on_slope.height(0, 0, 0.5 * 2.0 + 0.3, 1024.0 - 512.0 * 2.0 - 0.3), "no ground over a hole");
}

} // namespace

int main() {
    floor_step_checks();
    tile_checks();
    sampler_checks();
    std::cout << (failures ? "FAILED" : "terrain tiles: all checks passed") << '\n';
    return failures ? 1 : 0;
}
