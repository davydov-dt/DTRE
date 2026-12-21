// openRTS's own terrain tile and the height sampler (docs/editor.md, 3.2):
// the floor and step, the container and the sources there and back, the
// min/max tree, the sampler's rule against MSTS's, an MSTS tile turned into
// openRTS's own giving the same ground, shared edges, rays; its hidden quads
// (_f.raw) holes. Given an installation (openrts.content.terrain_tile): the
// converter's terrain (docs/editor.md 3.5) on every installed route, the
// ground under every object within 1 cm, the flags' only bit the hole one,
// the Lviv tunnel's mouth open.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <openrts/assets/container.hpp>
#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_holes.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/renderer/terrain_renderer.hpp>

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

    // An own tile south of MSTS ones (the map editor's edited tile among
    // the route's): the MSTS tile's south edge asks the own one's samples,
    // its north edge the MSTS one's; no endless back and forth, the same
    // ground from either side.
    const assets::HeightField mixed([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        if (x == 10 && z == 20) return std::make_shared<const assets::HeightGrid>(assets::height_grid(own));
        const auto found = msts.find({x, z});
        if (found == msts.end()) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(found->second));
    });
    worst = 0.0f;
    for (int i = 0; i < 2000; ++i) {
        const double x = inside(random);
        const auto north = mixed.height(10, 21, x, -1024.0);
        const auto south = mixed.height(10, 20, x, 1023.9999);
        const auto west = mixed.height(9, 20, 1023.9999, inside(random));
        if (north && south && west) worst = std::max(worst, std::abs(*north - *south));
        else ++missing;
    }
    check(missing == 0 && worst <= static_cast<float>(own.step) + 0.002f,
          "an own tile beside MSTS ones: their edges meet (" + std::to_string(worst) + " m)");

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

// Hidden quads: _f.raw's bit 0x04 at a quad's north-west sample makes its
// 4 x 4 cells holes; other bits do not.
void hole_checks() {
    std::mt19937 random(145);
    std::map<std::pair<int, int>, formats::TerrainTile> msts;
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dz = -1; dz <= 1; ++dz) {
            auto t = msts_tile(3 + dx, 4 + dz, random);
            t.patches_per_side = 16;
            t.patches.resize(256);
            msts[{3 + dx, 4 + dz}] = std::move(t);
        }
    }
    auto& middle = msts.at({3, 4});
    middle.flags.assign(256 * 256, 0);
    middle.flags[5 * 256 + 7] = formats::TerrainTile::hidden_flag;
    middle.flags[6 * 256 + 7] = 0x01;
    middle.flags[255 * 256 + 255] = formats::TerrainTile::hidden_flag | 0x01;
    check(middle.hidden(5, 7) && !middle.hidden(6, 7) && middle.hidden(255, 255) && !middle.hidden(0, 0), "hidden quads by bit 0x04");
    const assets::HeightField field([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        const auto found = msts.find({x, z});
        if (found == msts.end()) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(found->second));
    });
    const auto own = assets::terrain_tile_from_msts(field, middle);
    std::size_t holes = 0;
    for (std::uint32_t r = 0; r < assets::terrain_cells; ++r)
        for (std::uint32_t c = 0; c < assets::terrain_cells; ++c) holes += !own.holes.empty() && assets::cell_bit(own.holes, r, c);
    check(holes == 32, "two hidden quads, 32 cells: " + std::to_string(holes));
    check(assets::cell_bit(own.holes, 20, 28) && assets::cell_bit(own.holes, 23, 31) && !assets::cell_bit(own.holes, 24, 28)
              && !assets::cell_bit(own.holes, 19, 28) && !assets::cell_bit(own.holes, 20, 32) && assets::cell_bit(own.holes, 1023, 1023),
          "the quads' cells, the south-east corner's too");
    const assets::HeightField own_field([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        if (x != 3 || z != 4) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(own));
    });
    // Quad (5, 7): x from 7 * 8 - 1024, z from 1024 - 5 * 8.
    check(!own_field.height(3, 4, 7 * 8 - 1024 + 4.0, 1024 - 5 * 8 - 4.0), "no ground over the hidden quad");
    check(own_field.height(3, 4, 7 * 8 - 1024 + 4.0, 1024 - 6 * 8 - 4.0).has_value(), "ground beside it");
    middle.flags.clear();
    check(assets::terrain_tile_from_msts(field, middle).holes.empty(), "no flags, no holes");
}

// CDLOD's hole rule (renderer/shaders/terrain/cdlod_heights.wgsl,
// cdlod_hole): a fragment's place in its tile, whatever level drew it.
[[nodiscard]] bool cdlod_hole(const assets::TerrainTile& own, const double x, const double z) {
    if (own.holes.empty()) return false;
    const auto column = std::clamp(static_cast<int>(std::floor((x + 1024.0) * 0.5)), 0, 1023);
    const auto row = std::clamp(static_cast<int>(std::floor((1024.0 - z) * 0.5)), 0, 1023);
    return assets::cell_bit(own.holes, static_cast<std::uint32_t>(row), static_cast<std::uint32_t>(column));
}

// MSTS's mesh as the game draws it (renderer::build_terrain_tile_mesh): the
// quads whose two triangles are drawn.
[[nodiscard]] std::vector<std::uint8_t> drawn_quads(const renderer::TerrainTileMesh& mesh) {
    std::vector<std::uint8_t> triangles(256 * 256, 0);
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        if (a == b && b == c) continue;
        const double x = (mesh.vertices[a].position[0] + mesh.vertices[b].position[0] + mesh.vertices[c].position[0]) / 3.0;
        const double z = (mesh.vertices[a].position[2] + mesh.vertices[b].position[2] + mesh.vertices[c].position[2]) / 3.0;
        const auto column = static_cast<int>(std::floor((x + 1024.0) / 8.0));
        const auto row = static_cast<int>(std::floor((1024.0 - z) / 8.0));
        if (row >= 0 && row < 256 && column >= 0 && column < 256) ++triangles[static_cast<std::size_t>(row) * 256 + column];
    }
    for (auto& t : triangles) t = t == 2 ? 1 : 0;
    return triangles;
}

struct HoleComparison {
    std::size_t quads = 0, hidden = 0, points = 0, mesh_off = 0, own_off = 0, cells_off = 0, msts_sampler_off = 0, own_sampler_off = 0;
    [[nodiscard]] bool same() const { return mesh_off + own_off + cells_off + msts_sampler_off + own_sampler_off == 0; }
};

// An MSTS tile's holes as the game cuts them (its mesh, its sampler) against
// its own tile's (its cells, CDLOD's rule, its sampler): each quad, and
// next to a hidden one points a centimetre inside each edge and corner.
HoleComparison compare_holes(const formats::TerrainTile& msts, const formats::TerrainTile* east, const formats::TerrainTile* south,
                             const formats::TerrainTile* south_east, const assets::HeightField& msts_field, const assets::TerrainTile& own,
                             const std::int32_t tile_x, const std::int32_t tile_z) {
    HoleComparison result;
    const auto mesh = renderer::build_terrain_tile_mesh(msts, east, south, south_east, tile_x, tile_z);
    const auto drawn = drawn_quads(mesh);
    const assets::HeightField own_field([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        if (x != tile_x || z != tile_z) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(own));
    });
    const auto near_hole = [&](const std::uint32_t r, const std::uint32_t c) {
        for (int dr = -1; dr <= 1; ++dr)
            for (int dc = -1; dc <= 1; ++dc) {
                const auto rr = static_cast<int>(r) + dr, cc = static_cast<int>(c) + dc;
                if (rr >= 0 && cc >= 0 && rr < 256 && cc < 256 && msts.hidden(static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc)))
                    return true;
            }
        return false;
    };
    for (std::uint32_t r = 0; r < 256; ++r) {
        for (std::uint32_t c = 0; c < 256; ++c) {
            ++result.quads;
            const bool hidden = msts.hidden(r, c);
            result.hidden += hidden;
            result.mesh_off += (drawn[static_cast<std::size_t>(r) * 256 + c] != 0) == hidden;
            for (std::uint32_t cr = r * 4; cr < r * 4 + 4; ++cr)
                for (std::uint32_t cc = c * 4; cc < c * 4 + 4; ++cc)
                    result.cells_off += (!own.holes.empty() && assets::cell_bit(own.holes, cr, cc)) != hidden;
            const double west = c * 8.0 - 1024.0, north = 1024.0 - r * 8.0;
            std::vector<std::pair<double, double>> points{{west + 4.0, north - 4.0}};
            if (near_hole(r, c)) {
                for (const double fx : {0.01, 4.0, 7.99})
                    for (const double fz : {0.01, 4.0, 7.99}) points.emplace_back(west + fx, north - fz);
            }
            for (const auto& [x, z] : points) {
                ++result.points;
                result.own_off += cdlod_hole(own, x, z) != hidden;
                // MSTS's sampler has no ground past a missing neighbour's
                // samples (a route's edge): no hole to compare there.
                if (msts_field.surface(tile_x, tile_z, x, z).has_value())
                    result.msts_sampler_off += msts_field.height(tile_x, tile_z, x, z).has_value() == hidden;
                result.own_sampler_off += own_field.height(tile_x, tile_z, x, z).has_value() == hidden;
            }
        }
    }
    return result;
}

// Holes inside a tile, on its edges and its corners, in a cluster.
void hole_geometry_checks() {
    std::mt19937 random(911);
    std::map<std::pair<int, int>, formats::TerrainTile> msts;
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dz = -1; dz <= 1; ++dz) {
            auto t = msts_tile(3 + dx, 4 + dz, random);
            t.patches_per_side = 16;
            t.patches.resize(256);
            msts[{3 + dx, 4 + dz}] = std::move(t);
        }
    }
    auto& middle = msts.at({3, 4});
    middle.flags.assign(256 * 256, 0);
    const std::vector<std::pair<int, int>> quads{{0, 0},   {0, 255},  {255, 0},  {255, 255}, {128, 0},  {0, 128},  {255, 128},
                                                 {128, 255}, {5, 7},   {100, 50}, {100, 51},  {101, 50}, {101, 51}, {102, 52}};
    for (const auto& [r, c] : quads) middle.flags[static_cast<std::size_t>(r) * 256 + c] = formats::TerrainTile::hidden_flag;
    const assets::HeightField field([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        const auto found = msts.find({x, z});
        if (found == msts.end()) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(found->second));
    });
    const auto own = assets::terrain_tile_from_msts(field, middle);
    const auto compared = compare_holes(middle, &msts.at({4, 4}), &msts.at({3, 3}), &msts.at({4, 3}), field, own, 3, 4);
    check(compared.hidden == quads.size(), "the hidden quads set");
    check(compared.mesh_off == 0, "MSTS's mesh cuts exactly the hidden quads (" + std::to_string(compared.mesh_off) + " off)");
    check(compared.cells_off == 0, "the own tile's cells: the hidden quads' (" + std::to_string(compared.cells_off) + " off)");
    check(compared.own_off == 0, "CDLOD's rule cuts the same places at any level (" + std::to_string(compared.own_off) + " off)");
    check(compared.msts_sampler_off == 0 && compared.own_sampler_off == 0,
          "both samplers: no ground in the holes, ground beside them (" + std::to_string(compared.msts_sampler_off) + ", "
              + std::to_string(compared.own_sampler_off) + " off)");
    // A hole's edge is the ground beside it: the own tile's samples there
    // the MSTS triangles' (no step where the hole meets the ground).
    double worst = 0.0;
    for (const auto& [r, c] : quads) {
        for (const double f : {0.0, 2.0, 4.0, 6.0, 8.0}) {
            const double west = c * 8.0 - 1024.0, north = 1024.0 - r * 8.0;
            for (const auto& [x, z] : {std::pair{west + f, north}, std::pair{west + f, north - 8.0}, std::pair{west, north - f},
                                       std::pair{west + 8.0, north - f}}) {
                const auto a = field.surface(3, 4, x, z);
                const auto column = static_cast<std::uint32_t>(std::lround((x + 1024.0) / 2.0));
                const auto row = static_cast<std::uint32_t>(std::lround((1024.0 - z) / 2.0));
                if (!a || row > 1024 || column > 1024) continue;
                const double b = own.floor + own.step * own.heights[static_cast<std::size_t>(row) * assets::terrain_samples + column];
                worst = (std::max)(worst, std::abs(*a - b));
            }
        }
    }
    check(worst <= 0.01, "the own samples round a hole are MSTS's ground (" + std::to_string(worst) + " m)");

    // What covers a hole: a model near it the game has; one it has not named.
    const auto holes = assets::terrain_holes(middle, 3, 4);
    check(holes.size() == 10, "the hidden quads in 10 holes (" + std::to_string(holes.size()) + ")");
    const auto cluster = std::find_if(holes.begin(), holes.end(), [](const assets::TerrainHole& h) { return h.quads == 5; });
    check(cluster != holes.end() && std::abs(cluster->west - (50 * 8.0 - 1024.0)) < 1e-9 && std::abs(cluster->north - (1024.0 - 100 * 8.0)) < 1e-9,
          "a cluster of five quads, its corner");
    if (cluster != holes.end()) {
        formats::WorldTile world;
        world.tile_x = 3;
        world.tile_z = 4;
        formats::WorldObjectPlacement portal;
        portal.shape_file = "portal.s";
        portal.position = {3, 4, cluster->centre_x() + 10.0, 100.0, cluster->centre_z()};
        formats::WorldObjectPlacement tree = portal;
        tree.kind = formats::WorldObjectKind::forest;
        tree.shape_file = "tree.s";
        world.objects = {portal, tree};
        const formats::WorldTile* around[] = {&world};
        const auto none = assets::hole_cover(*cluster, around, [](const formats::WorldObjectPlacement&) { return false; });
        check(!none.covered() && none.missing == std::vector<std::string>{"portal.s"}, "a hole whose portal is missing: named");
        const auto some = assets::hole_cover(*cluster, around, [](const formats::WorldObjectPlacement&) { return true; });
        check(some.covered(), "a hole a model covers");
        formats::WorldObjectPlacement tube = portal;
        tube.kind = formats::WorldObjectKind::track;
        tube.shape_file = "tube.s";
        world.objects.push_back(tube);
        const auto tube_missing = assets::hole_cover(*cluster, around, [](const formats::WorldObjectPlacement& o) { return o.shape_file != "tube.s"; });
        check(!tube_missing.covered() && tube_missing.missing == std::vector<std::string>{"tube.s"},
              "a portal there and the tunnel's tube missing: told, the tube named");
        world.objects.pop_back();
        world.objects[0].position.x += 200.0;
        const auto far = assets::hole_cover(*cluster, around, [](const formats::WorldObjectPlacement&) { return true; });
        check(!far.covered() && far.missing.empty(), "a hole nothing near covers");
    }
}

// The installed routes (OPENRTS_TEST_ROOT): each MSTS tile under a world
// tile made openRTS's own as the converter does; the ground under each
// object compared.
void installed_checks(const std::filesystem::path& root) {
    namespace fs = std::filesystem;
    const auto started = std::chrono::steady_clock::now();
    std::error_code ec;
    std::size_t routes = 0, tiles = 0, objects = 0, over_holes = 0, flagged_tiles = 0, other_bits = 0, steep = 0;
    double worst = 0.0;
    std::string worst_where;
    for (const auto& entry : fs::directory_iterator(root / "ROUTES", ec)) {
        const auto route = entry.path();
        if (!fs::is_directory(route / "TILES", ec) || !fs::is_directory(route / "WORLD", ec)) continue;
        ++routes;
        core::Vfs vfs;
        vfs.mount_directory(route);
        vfs.build_index();
        const auto tiles_path = *core::VirtualPath::parse("TILES");
        std::vector<fs::path> worlds;
        for (const auto& w : fs::directory_iterator(route / "WORLD", ec))
            if (formats::parse_world_file_name(w.path().filename().string())) worlds.push_back(w.path());
        std::atomic<std::size_t> next{0};
        std::mutex mutex;
        const auto work = [&] {
            // A sampler each: they share no lock.
            const assets::HeightField field(assets::HeightField::msts_tiles(vfs, tiles_path));
            for (;;) {
                const auto i = next.fetch_add(1);
                if (i >= worlds.size()) return;
                const auto world = formats::load_world_tile(worlds[i]);
                if (!world.ok() || world.objects.empty()) continue;
                const auto msts = formats::load_terrain_tile(vfs, tiles_path, world.tile_x, world.tile_z);
                if (!msts.ok()) continue;
                const auto own = assets::terrain_tile_from_msts(field, msts);
                if (own.heights.empty()) continue;
                const assets::HeightField own_field([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
                    if (x != world.tile_x || z != world.tile_z) return nullptr;
                    return std::make_shared<const assets::HeightGrid>(assets::height_grid(own));
                });
                std::size_t checked = 0, holes = 0, bits = 0;
                double tile_worst = 0.0;
                for (const auto f : msts.flags) bits += (f & ~formats::TerrainTile::hidden_flag) != 0;
                for (const auto& o : world.objects) {
                    const auto& p = o.position;
                    if (std::abs(p.x) > 1023.99 || std::abs(p.z) > 1023.99) continue;
                    const auto a = field.height(world.tile_x, world.tile_z, p.x, p.z);
                    if (!a) continue;
                    const auto b = own_field.height(world.tile_x, world.tile_z, p.x, p.z);
                    if (!b) {
                        ++holes;
                        continue;
                    }
                    ++checked;
                    if (std::abs(*a - *b) > 0.01f) {
                        const std::lock_guard lock(mutex);
                        std::cout << "  off: " << route.filename().string() << " " << world.tile_x << " " << world.tile_z << " at " << p.x << " "
                                  << p.z << ": MSTS " << *a << ", own " << *b << " (step " << own.step << ", floor " << own.floor << ")\n";
                    }
                    tile_worst = std::max(tile_worst, static_cast<double>(std::abs(*a - *b)));
                }
                const std::lock_guard lock(mutex);
                ++tiles;
                objects += checked;
                over_holes += holes;
                other_bits += bits;
                flagged_tiles += !msts.flags.empty();
                steep += own.step > 0.01f + 1e-6f;
                if (tile_worst > worst) {
                    worst = tile_worst;
                    worst_where = route.filename().string() + " " + std::to_string(world.tile_x) + " " + std::to_string(world.tile_z);
                }
            }
        };
        std::vector<std::jthread> pool;
        const auto threads = std::max(1u, std::thread::hardware_concurrency());
        for (unsigned t = 1; t < threads; ++t) pool.emplace_back(work);
        work();
    }
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::cout << "installed routes: " << routes << ", tiles under objects made own " << tiles << ", objects " << objects << " (over holes "
              << over_holes << "), ground under them within " << worst * 1000.0 << " mm (worst " << worst_where << "); tiles naming flags "
              << flagged_tiles << ", flag bytes with other bits " << other_bits << ", tiles stepped coarser than 1 cm " << steep << "; " << seconds
              << " s\n";
    check(routes > 0 && tiles > 0 && objects > 0, "the installed routes read");
    check(worst <= 0.01, "the ground under objects within 1 cm");
    check(other_bits == 0, "_f.raw: no bit but the hole's");

    // Every tile with hidden quads: its holes as the game cuts them, MSTS's
    // and made own; the holes no model covers, as the game's log tells them.
    std::size_t hole_tiles = 0, hidden_quads = 0, uncovered = 0;
    for (const auto& entry : fs::directory_iterator(root / "ROUTES", ec)) {
        const auto route = entry.path();
        if (!fs::is_directory(route / "TILES", ec)) continue;
        const auto name = route.filename().string();
        auto vfs = std::make_shared<core::Vfs>();
        vfs->mount_directory(root / "GLOBAL", {.mount_point = *core::VirtualPath::parse("GLOBAL")});
        vfs->mount_directory(route, {.mount_point = *core::VirtualPath::parse("ROUTES/" + name)});
        vfs->build_index();
        const auto tiles_path = *core::VirtualPath::parse("ROUTES/" + name + "/TILES");
        const assets::HeightField field(assets::HeightField::msts_tiles(*vfs, tiles_path));
        const assets::ContentResolver resolver(vfs);
        const auto uncovered_before = uncovered;
        for (const auto& f : fs::directory_iterator(route / "TILES", ec)) {
            auto file = f.path().filename().string();
            for (auto& ch : file) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (!file.ends_with("_f.raw")) continue;
            const auto key = formats::terrain_tile_of_name(file.substr(0, file.size() - 6) + ".t");
            if (!key) continue;
            const auto msts = formats::load_terrain_tile(*vfs, tiles_path, key->first, key->second);
            if (!msts.ok()) continue;
            std::size_t hidden = 0;
            for (std::uint32_t r = 0; r < msts.sample_count; ++r)
                for (std::uint32_t c = 0; c < msts.sample_count; ++c) hidden += msts.hidden(r, c);
            if (hidden == 0 || msts.sample_count != 256) continue;
            ++hole_tiles;
            hidden_quads += hidden;
            const auto east = formats::load_terrain_tile(*vfs, tiles_path, key->first + 1, key->second);
            const auto south = formats::load_terrain_tile(*vfs, tiles_path, key->first, key->second - 1);
            const auto south_east = formats::load_terrain_tile(*vfs, tiles_path, key->first + 1, key->second - 1);
            const auto ok = [](const formats::TerrainTile& t) { return t.ok() ? &t : nullptr; };
            const auto own = assets::terrain_tile_from_msts(field, msts);
            const auto compared = compare_holes(msts, ok(east), ok(south), ok(south_east), field, own, key->first, key->second);
            check(compared.same(), name + " " + std::to_string(key->first) + " " + std::to_string(key->second)
                                       + ": the holes the same, MSTS's and made own (mesh " + std::to_string(compared.mesh_off) + ", cells "
                                       + std::to_string(compared.cells_off) + ", CDLOD " + std::to_string(compared.own_off) + ", samplers "
                                       + std::to_string(compared.msts_sampler_off) + "/" + std::to_string(compared.own_sampler_off) + ")");
            // What covers them.
            std::vector<formats::WorldTile> worlds;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    auto w = formats::load_world_tile(route / "WORLD" / assets::world_file_name(key->first + dx, key->second + dz));
                    if (w.ok()) worlds.push_back(std::move(w));
                }
            std::vector<const formats::WorldTile*> around;
            for (const auto& w : worlds) around.push_back(&w);
            const assets::AssetContext context{.route_name = name};
            for (const auto& hole : assets::terrain_holes(msts, key->first, key->second)) {
                const auto cover = assets::hole_cover(hole, around, [&](const formats::WorldObjectPlacement& o) {
                    return resolver.resolve(assets::AssetKind::shape, o.shape_file.generic_string(), context).found();
                });
                if (cover.covered()) continue;
                ++uncovered;
                std::string missing;
                for (const auto& m : cover.missing) missing += " " + m;
                std::cout << "  uncovered hole: " << name << " " << key->first << " " << key->second << ": " << hole.quads << " quads at x "
                          << hole.centre_x() << ", z " << hole.centre_z() << (missing.empty() ? "" : "; missing:" + missing) << "\n";
            }
        }
        // The editor's Problems list finds the same (its route's own
        // tiles first, then MSTS's).
        const auto listed = assets::uncovered_holes(vfs, *core::VirtualPath::parse("ROUTES/" + name));
        check(listed.size() == uncovered - uncovered_before, name + ": the Problems list's holes the same: " + std::to_string(listed.size()) + " of "
                                                                 + std::to_string(uncovered - uncovered_before));
        for (const auto& h : listed)
            check(h.height > 0.0 || h.height < 0.0, name + ": a hole's ground height found round it");
    }
    std::cout << "holes: " << hole_tiles << " tiles with " << hidden_quads << " hidden quads, the same as made own; " << uncovered
              << " holes no model covers\n";
    check(hole_tiles > 0, "the installed routes' holes found");

    // Lviv's tunnel: its mouth's quads hidden, the hill over the track
    // there (rails at 797.2 m) cut away.
    const auto lviv = root / "ROUTES" / "Lviv";
    if (fs::is_directory(lviv / "TILES", ec)) {
        core::Vfs vfs;
        vfs.mount_directory(lviv);
        vfs.build_index();
        const auto tiles_path = *core::VirtualPath::parse("TILES");
        const assets::HeightField field(assets::HeightField::msts_tiles(vfs, tiles_path));
        const auto msts = formats::load_terrain_tile(vfs, tiles_path, -5234, 14785);
        std::size_t hidden = 0;
        for (std::uint32_t r = 0; r < 256; ++r)
            for (std::uint32_t c = 0; c < 256; ++c) hidden += msts.hidden(r, c);
        const auto own = assets::terrain_tile_from_msts(field, msts);
        const assets::HeightField own_field([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
            if (x != -5234 || z != 14785) return nullptr;
            return std::make_shared<const assets::HeightGrid>(assets::height_grid(own));
        });
        const auto hill = field.surface(-5234, 14785, -700.0, 968.3);
        check(msts.ok() && hidden == 7, "Lviv's tunnel tile: 7 hidden quads (" + std::to_string(hidden) + ")");
        check(hill && *hill > 797.2f + 5.0f, "the hill over the tunnel's track");
        check(!field.height(-5234, 14785, -700.0, 968.3), "the tunnel's mouth open in MSTS's tile as the game samples it");
        check(!own_field.height(-5234, 14785, -700.0, 968.3) && own_field.height(-5234, 14785, -700.0, 990.0).has_value(),
              "the tunnel's mouth open in the own tile, the ground before it there");
    }
}

} // namespace

int main(const int argc, char* argv[]) {
    floor_step_checks();
    tile_checks();
    sampler_checks();
    hole_checks();
    hole_geometry_checks();
    if (argc > 1) installed_checks(argv[1]);
    std::cout << (failures ? "FAILED" : "terrain tiles: all checks passed") << '\n';
    return failures ? 1 : 0;
}
