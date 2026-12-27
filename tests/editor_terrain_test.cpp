// The map editor's terrain tools (docs/editor.md 3.3, editor/terrain_edit.hpp,
// editor/src/terrain_tools.hpp): the brushes on tiles made by the test (each
// over a corner four tiles share, their edges kept equal), a stroke's undo
// and redo, the floor moved by a deep stroke, smoothing, flattening, a set
// height, the noise by its seed, a ramp, a painted layer, holes, the dabs'
// spacing, the tiles saved and read back, the editor's heights as the game's
// HeightField has them, the heightmaps (PNG16, RAW16 by byte order, placed by
// the route and by latitude and longitude, the blends, the feather, the
// mask, tiles made and dropped by a preview), MSTS's map both ways, tiles
// added (stitched to the ground beside them, a lone one flat) and removed
// (their files and their MSTS tile's deleted when saved), and the tools in
// a project: a stroke, an import, a tile added and removed as steps of the
// World's undo with an object kept on the ground, a tile with objects or
// track kept, the MCP tools.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <imgui.h>

#include <openrts/assets/height_field.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/text.hpp>

#include "terrain_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

bool near(const double a, const double b, const double tolerance = 0.006) {
    return std::abs(a - b) <= tolerance;
}

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

// Tiles (x, z) for x, z in 0..1, flat at `height`; others none.
TerrainTiles flat_tiles(const double height = 100.0) {
    return TerrainTiles([height](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<assets::TerrainTile> {
        if (x < 0 || x > 1 || z < 0 || z > 1) return nullptr;
        return std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, height));
    });
}

// A tile's sample (row from the north, column from the west).
double at(TerrainTiles& tiles, const std::int32_t x, const std::int32_t z, const std::uint32_t row, const std::uint32_t column) {
    const auto* tile = tiles.get(x, z);
    return tile ? tile->height(row, column) : -1e9;
}

BrushSettings brush(const BrushKind kind, const double radius = 20.0, const double strength = 1.0) {
    BrushSettings b;
    b.kind = kind;
    b.radius = radius;
    b.strength = strength;
    return b;
}

std::optional<double> ground(TerrainTiles& tiles, const RoutePoint& p) {
    return grid_height([&](const std::int64_t c, const std::int64_t r) { return tiles.sample(c, r); }, p);
}

std::optional<std::string> slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Tiles read from a folder of sources (as the project's Terrain).
TerrainTiles folder_tiles(const fs::path& folder) {
    return TerrainTiles([folder](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<assets::TerrainTile> {
        const auto name = std::to_string(x) + "_" + std::to_string(z) + ".terrain.json5";
        const auto text = slurp(folder / name);
        if (!text) return nullptr;
        auto imported = assets::import_terrain_tile(*text, name, [&](const std::string_view file) { return slurp(folder / std::string(file)); });
        return imported.ok() ? std::make_shared<assets::TerrainTile>(std::move(imported.tile)) : nullptr;
    });
}

std::string call_tool(mcp::Endpoint& endpoint, const std::string& name, const std::string& arguments, bool* error = nullptr) {
    mcp::HttpRequest request{.method = "POST", .target = "/mcp",
                             .body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + name + R"(","arguments":)" + arguments + "}}"};
    request.headers.emplace_back("Content-Type", "application/json");
    request.headers.emplace_back("Authorization", "Bearer t");
    const auto response = endpoint.handle(request);
    const auto parsed = core::json5::parse(response.body);
    if (!parsed.ok()) return {};
    const auto* result = parsed.value->find("result");
    if (error) *error = result && result->find("isError") && result->find("isError")->boolean;
    const auto* content = result ? result->find("content") : nullptr;
    if (!content || !content->is_array() || content->items.empty()) return {};
    const auto* text = content->items[0].find("text");
    return text && text->is_string() ? text->string : std::string();
}

void brushes() {
    // The falloff: whole within the hardness, none at the radius, falling between.
    {
        auto b = brush(BrushKind::raise, 10.0);
        b.hardness = 0.5;
        for (std::size_t i = 0; i < brush_falloff_count; ++i) {
            b.falloff = static_cast<BrushFalloff>(i);
            check(brush_weight(b, 0.0) == 1.0 && brush_weight(b, 5.0) == 1.0 && brush_weight(b, 10.0) == 0.0, "falloff: whole inside, none at the rim");
            double last = 1.0;
            bool falls = true;
            for (double d = 5.0; d < 10.0; d += 0.25) {
                const double w = brush_weight(b, d);
                falls = falls && w <= last + 1e-12 && w >= 0.0;
                last = w;
            }
            check(falls, std::string("falloff falls: ") + falloff_key(b.falloff));
        }
        check(brush_of("set_height") == BrushKind::set_height && !brush_of("dig"), "brushes by their MCP names");
    }

    // A dab over the corner of four tiles: each tile's copy of the shared
    // samples the same, the centre raised by 2.5 % of the radius.
    {
        auto tiles = flat_tiles();
        TerrainEdit edit(tiles, brush(BrushKind::raise, 30.0));
        edit.to({1024.0, 1024.0});
        const auto changes = edit.take_changes();
        check(changes.size() == 4, "four tiles changed: " + std::to_string(changes.size()));
        const double a = at(tiles, 0, 0, 0, 1024), b = at(tiles, 1, 0, 0, 0), c = at(tiles, 0, 1, 1024, 1024), d = at(tiles, 1, 1, 1024, 0);
        check(near(a, 100.75) && a == b && a == c && a == d, "the corner shared and raised: " + std::to_string(a) + " " + std::to_string(b) + " "
                                                                  + std::to_string(c) + " " + std::to_string(d));
        check(at(tiles, 0, 0, 5, 1024) == at(tiles, 1, 0, 5, 0) && at(tiles, 0, 0, 5, 1024) > 100.0, "an edge sample the same in both tiles");
        check(at(tiles, 0, 0, 0, 1000) == 100.0, "outside the radius unchanged");
        auto step = edit.finish();
        check(step.before.size() == 4 && step.after.size() == 4, "the undo has each tile's before and after");
        (void)apply_terrain_patches(tiles, step.before);
        check(at(tiles, 0, 0, 0, 1024) == 100.0 && at(tiles, 1, 1, 1024, 0) == 100.0, "undone: flat again");
        (void)apply_terrain_patches(tiles, step.after);
        check(at(tiles, 1, 1, 1024, 0) == a, "redone");
        check(tiles.unsaved().size() == 4, "four tiles unsaved");
        // Back as the files have it: nothing unsaved, by the undo or by a
        // stroke cancelled.
        (void)apply_terrain_patches(tiles, step.before);
        check(tiles.unsaved().empty(), "undone: nothing unsaved: " + std::to_string(tiles.unsaved().size()));
        TerrainEdit dropped(tiles, brush(BrushKind::raise, 30.0));
        dropped.to({1024.0, 1024.0});
        (void)dropped.take_changes();
        check(tiles.unsaved().size() == 4, "a stroke under way: four tiles");
        dropped.cancel();
        check(tiles.unsaved().empty(), "a stroke cancelled: nothing unsaved");
    }

    // Lowered far below the tile's floor: the floor moves, the undo puts it back.
    {
        auto tiles = flat_tiles();
        const auto floor = tiles.get(0, 0)->floor;
        TerrainEdit edit(tiles, brush(BrushKind::lower, 10.0));
        edit.to({0.0, 0.0});
        for (int i = 0; i < 60; ++i) edit.dab();
        (void)edit.take_changes();
        check(tiles.get(0, 0)->floor < floor - 10.0, "the floor went down");
        check(near(at(tiles, 0, 0, 512, 512), 100.0 - 61 * 0.25, 0.02), "the centre 61 dabs down: " + std::to_string(at(tiles, 0, 0, 512, 512)));
        check(near(at(tiles, 0, 0, 0, 0), 100.0), "the rest where it was");
        auto step = edit.finish();
        (void)apply_terrain_patches(tiles, step.before);
        check(tiles.get(0, 0)->floor == floor && at(tiles, 0, 0, 512, 512) == 100.0, "undone: the floor and the heights back");
    }

    // Smooth a spike; flatten to the first point; set a height; a ramp.
    {
        auto tiles = flat_tiles();
        {
            TerrainEdit spike(tiles, brush(BrushKind::raise, 3.0));
            spike.to({0.0, 0.0});
            for (int i = 0; i < 40; ++i) spike.dab();
            (void)spike.finish();
        }
        const double peak = at(tiles, 0, 0, 512, 512);
        check(peak > 102.0, "a spike: " + std::to_string(peak));
        {
            TerrainEdit smooth(tiles, brush(BrushKind::smooth, 20.0));
            smooth.to({0.0, 0.0});
            smooth.dab();
            (void)smooth.finish();
        }
        check(at(tiles, 0, 0, 512, 512) < peak - 1.0, "smoothed down: " + std::to_string(at(tiles, 0, 0, 512, 512)));

        // A slope (1 m every 10 m east).
        std::vector<float> slope(static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples);
        for (std::uint32_t r = 0; r < assets::terrain_samples; ++r)
            for (std::uint32_t c = 0; c < assets::terrain_samples; ++c) slope[r * assets::terrain_samples + c] = 100.0f + 0.2f * (static_cast<float>(c) - 512.0f);
        auto sloped = TerrainTiles([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<assets::TerrainTile> {
            if (x != 0 || z != 0) return nullptr;
            auto tile = std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(0, 0, 0.0));
            assets::set_terrain_heights(*tile, slope);
            return tile;
        });
        auto b = brush(BrushKind::flatten, 10.0);
        b.hardness = 1.0;
        TerrainEdit flatten(sloped, b);
        flatten.to({0.0, 0.0});
        flatten.to({40.0, 0.0});
        (void)flatten.finish();
        check(near(at(sloped, 0, 0, 512, 532), 100.0), "flattened to the first point's height: " + std::to_string(at(sloped, 0, 0, 512, 532)));
        b.kind = BrushKind::set_height;
        b.height = 150.0;
        TerrainEdit set(sloped, b);
        set.to({-200.0, 0.0});
        (void)set.finish();
        check(near(at(sloped, 0, 0, 512, 412), 150.0), "a height set: " + std::to_string(at(sloped, 0, 0, 512, 412)));

        // A ramp from x = 300 to x = 400 over a bump: its middle half way.
        const double h0 = *ground(sloped, {300.0, 0.0}), h1 = *ground(sloped, {400.0, 0.0});
        {
            TerrainEdit lift(sloped, brush(BrushKind::raise, 15.0));
            lift.to({350.0, 0.0});
            for (int i = 0; i < 20; ++i) lift.dab();
            (void)lift.finish();
        }
        auto r = brush(BrushKind::ramp, 6.0);
        r.ramp_width = 8.0;
        TerrainEdit ramp(sloped, r);
        ramp.to({300.0, 0.0});
        ramp.to({380.0, 0.0});
        ramp.to({400.0, 0.0}); // its end moved: worked out again
        (void)ramp.finish();
        check(near(*ground(sloped, {350.0, 0.0}), (h0 + h1) / 2.0, 0.02), "the ramp's middle half way: " + std::to_string(*ground(sloped, {350.0, 0.0})));
        check(near(*ground(sloped, {350.0, 3.0}), (h0 + h1) / 2.0, 0.02), "across its top too");
    }

    // The noise: the same by its seed, another by another seed, within its height.
    {
        auto one = flat_tiles(), two = flat_tiles(), three = flat_tiles();
        auto b = brush(BrushKind::noise, 40.0);
        b.seed = 7;
        b.noise_height = 3.0;
        for (auto* tiles : {&one, &two}) {
            TerrainEdit edit(*tiles, b);
            edit.to({-100.0, 50.0});
            edit.to({100.0, 50.0});
            (void)edit.finish();
        }
        b.seed = 8;
        {
            TerrainEdit edit(three, b);
            edit.to({-100.0, 50.0});
            edit.to({100.0, 50.0});
            (void)edit.finish();
        }
        bool same = true, other = false, within = true, moved = false;
        for (std::uint32_t c = 470; c < 560; c += 3) {
            const double a = at(one, 0, 0, 487, c), b2 = at(two, 0, 0, 487, c), c3 = at(three, 0, 0, 487, c);
            same = same && a == b2;
            other = other || a != c3;
            within = within && std::abs(a - 100.0) <= 3.01;
            moved = moved || std::abs(a - 100.0) > 0.05;
        }
        check(same && other && within && moved, "noise: by its seed, within its height");
    }

    // Paint a layer: added to the tile, whole at the centre, undone.
    {
        auto tiles = flat_tiles();
        auto b = brush(BrushKind::paint, 10.0);
        b.hardness = 1.0;
        b.layer.material = "TERRAIN/grass.material.json5";
        TerrainEdit edit(tiles, b);
        edit.to({0.0, 0.0});
        const auto changes = edit.take_changes();
        const auto* tile = tiles.get(0, 0);
        check(!changes.empty() && changes.front().whole, "a new layer: the whole tile for the game");
        check(tile->layers.size() == 1 && tile->layers[0].material == b.layer.material, "the layer added");
        const std::size_t cell = (511u * assets::terrain_cells + 511u) * 4u;
        check(tile->weights[0].size() == static_cast<std::size_t>(assets::terrain_cells) * assets::terrain_cells * 4u && tile->weights[0][cell] == 255,
              "whole at the centre");
        check(tile->weights[0][(100u * assets::terrain_cells + 100u) * 4u] == 0, "none far off (no layer before: the patches show)");
        auto step = edit.finish();
        (void)apply_terrain_patches(tiles, step.before);
        check(tiles.get(0, 0)->layers.empty() && tiles.get(0, 0)->weights[0].empty(), "undone: no layer, no weights");
        (void)apply_terrain_patches(tiles, step.after);
        check(tiles.get(0, 0)->layers.size() == 1 && tiles.get(0, 0)->weights[0][cell] == 255, "redone");

        // A second layer at half strength over the first.
        b.layer.material = "TERRAIN/rock.material.json5";
        b.strength = 0.5;
        TerrainEdit second(tiles, b);
        second.to({0.0, 0.0});
        (void)second.finish();
        tile = tiles.get(0, 0);
        check(tile->layers.size() == 2 && tile->weights[0][cell + 1] >= 127 && tile->weights[0][cell + 1] <= 128 && tile->weights[0][cell] <= 128,
              "half of the second layer over the first");

        // A tile with eight other layers: not painted, said.
        auto full = flat_tiles();
        for (int i = 0; i < 8; ++i) full.get(1, 1)->layers.push_back({.material = "m" + std::to_string(i)});
        auto p = brush(BrushKind::paint, 10.0);
        p.layer.material = "TERRAIN/new.material.json5";
        TerrainEdit none(full, p);
        none.to({2048.0, 2048.0});
        check(none.full_tiles() == 1 && full.get(1, 1)->layers.size() == 8, "eight layers: the tile not painted");
        none.cancel();
    }

    // Holes: cut, the ground gone there; filled with Ctrl; undone.
    {
        auto tiles = flat_tiles();
        TerrainEdit edit(tiles, brush(BrushKind::holes, 5.0));
        edit.to({10.0, 10.0});
        (void)edit.take_changes();
        check(tiles.hole({10.0, 10.0}) && !tiles.height({10.0, 10.0}) && !tiles.hole({30.0, 10.0}), "a hole cut there only");
        auto step = edit.finish();
        auto b = brush(BrushKind::holes, 2.0);
        b.invert = true;
        TerrainEdit fill(tiles, b);
        fill.to({10.0, 10.0});
        (void)fill.finish();
        check(!tiles.hole({10.0, 10.0}) && tiles.hole({13.0, 10.0}), "filled where the brush was");
        (void)apply_terrain_patches(tiles, step.before);
        check(!tiles.hole({13.0, 10.0}), "the cut undone");
    }

    // The dabs every spacing x radius along the path, however it comes.
    {
        auto tiles = flat_tiles();
        auto b = brush(BrushKind::raise, 10.0, 0.1);
        b.spacing = 0.25;
        TerrainEdit whole(tiles, b);
        whole.to({0.0, 0.0});
        whole.to({100.0, 0.0});
        const auto whole_dabs = whole.dabs();
        whole.cancel();
        TerrainEdit parts(tiles, b);
        parts.to({0.0, 0.0});
        for (int i = 1; i <= 20; ++i) parts.to({i * 5.0, 0.0});
        check(whole_dabs == 41 && parts.dabs() == 41, "41 dabs on 100 m at 2.5 m: " + std::to_string(whole_dabs) + ", " + std::to_string(parts.dabs()));
        parts.cancel();
    }

    // A cancelled edit leaves the tiles as they were.
    {
        auto tiles = flat_tiles();
        TerrainEdit edit(tiles, brush(BrushKind::raise, 50.0));
        edit.to({0.0, 0.0});
        (void)edit.take_changes();
        edit.cancel();
        check(at(tiles, 0, 0, 512, 512) == 100.0, "cancelled: as it was");
    }
}

// The editor's heights on the triangles the game's HeightField has.
void same_as_the_game() {
    auto tiles = flat_tiles();
    {
        auto b = brush(BrushKind::noise, 300.0);
        b.noise_height = 20.0;
        b.noise_size = 30.0;
        TerrainEdit edit(tiles, b);
        edit.to({0.0, 0.0});
        (void)edit.finish();
    }
    const auto grid = std::make_shared<const assets::HeightGrid>(assets::height_grid(*tiles.get(0, 0)));
    const assets::HeightField field([grid](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        return x == 0 && z == 0 ? grid : nullptr;
    });
    bool same = true;
    for (int i = 0; i < 400; ++i) {
        const double x = -150.0 + std::fmod(i * 37.17, 300.0), z = -150.0 + std::fmod(i * 53.91, 300.0);
        const auto mine = ground(tiles, {x, z});
        const auto theirs = field.height(0, 0, x, z);
        same = same && mine && theirs && std::abs(*mine - *theirs) < 0.002;
    }
    check(same, "the heights as the game's HeightField has them");
}

void saved_and_read() {
    const auto folder = fs::temp_directory_path() / "openrts-editor-terrain-save";
    std::error_code ec;
    fs::remove_all(folder, ec);
    auto tiles = flat_tiles();
    {
        TerrainEdit edit(tiles, brush(BrushKind::raise, 40.0));
        edit.to({500.0, -300.0});
        (void)edit.finish();
        TerrainEdit holes(tiles, brush(BrushKind::holes, 4.0));
        holes.to({-500.0, 300.0});
        (void)holes.finish();
    }
    std::string error;
    check(tiles.save(folder, error) && tiles.unsaved().empty(), "saved: " + error);
    check(fs::exists(folder / "0_0.terrain.json5") && fs::exists(folder / "0_0.height.png") && fs::exists(folder / "0_0.holes.png"), "its sources written");
    auto read = folder_tiles(folder);
    check(read.get(0, 0) && read.get(0, 0)->heights == tiles.get(0, 0)->heights && read.get(0, 0)->holes == tiles.get(0, 0)->holes,
          "read back the same");
    fs::remove_all(folder, ec);
}

void heightmaps() {
    const auto folder = fs::temp_directory_path() / "openrts-editor-terrain-maps";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder);
    // 4 x 4, a pixel 1000 x (column + 4 row).
    std::vector<std::uint16_t> grey(16);
    for (std::uint16_t i = 0; i < 16; ++i) grey[i] = static_cast<std::uint16_t>(1000 * i);
    write(folder / "map.png", formats::encode_png_grey16(4, 4, grey));
    HeightmapSettings s;
    s.file = folder / "map.png";
    s.corner = {100.0, 200.0};
    s.spacing = 2.0;
    s.multiplier = 0.01;
    s.offset = 50.0;
    std::string error;
    const auto image = read_heightmap(s, error);
    check(image && image->width == 4 && image->values[5] == 5000.0f, "PNG16 read: " + error);
    if (!image) return;
    check(near(sample_bicubic(*image, 1.5, 1.0), 5500.0, 1e-6), "bicubic exact on a slope");
    {
        auto tiles = flat_tiles();
        TerrainEdit edit(tiles, {});
        check(edit.heightmap(s, *image, nullptr, {}, error), "imported: " + error);
        (void)edit.take_changes();
        check(near(*ground(tiles, {100.0, 200.0}), 50.0) && near(*ground(tiles, {102.0, 200.0}), 60.0) && near(*ground(tiles, {100.0, 198.0}), 90.0)
                  && near(*ground(tiles, {106.0, 194.0}), 200.0),
              "replace: pixel by sample");
        check(near(*ground(tiles, {98.0, 200.0}), 100.0) && near(*ground(tiles, {108.0, 200.0}), 100.0), "beside it unchanged");
        // Again with another blend: from the ground before it.
        s.blend = HeightmapBlend::add;
        check(edit.heightmap(s, *image, nullptr, {}, error), "again: " + error);
        (void)edit.take_changes();
        check(near(*ground(tiles, {102.0, 200.0}), 160.0), "add: over the ground before");
        s.blend = HeightmapBlend::max;
        s.offset = 0.0;
        (void)edit.heightmap(s, *image, nullptr, {}, error);
        (void)edit.take_changes();
        check(near(*ground(tiles, {102.0, 200.0}), 100.0) && near(*ground(tiles, {106.0, 194.0}), 150.0), "max");
        s.blend = HeightmapBlend::min;
        (void)edit.heightmap(s, *image, nullptr, {}, error);
        (void)edit.take_changes();
        check(near(*ground(tiles, {102.0, 200.0}), 10.0) && near(*ground(tiles, {106.0, 194.0}), 100.0), "min");
        // The mask: its left half white.
        HeightmapImage mask{.width = 2, .height = 2, .values = {1.0f, 0.0f, 1.0f, 0.0f}};
        s.blend = HeightmapBlend::mask;
        (void)edit.heightmap(s, *image, &mask, {}, error);
        (void)edit.take_changes();
        check(near(*ground(tiles, {100.0, 200.0}), 0.0) && near(*ground(tiles, {106.0, 200.0}), 100.0), "mask: white taken, black kept");
        // The feather: nothing at the edge, all of it inside.
        s.blend = HeightmapBlend::replace;
        s.feather = 2.0;
        (void)edit.heightmap(s, *image, nullptr, {}, error);
        (void)edit.take_changes();
        check(near(*ground(tiles, {100.0, 200.0}), 100.0) && near(*ground(tiles, {102.0, 198.0}), 50.0), "feather: from the edge in");
        auto step = edit.finish();
        (void)apply_terrain_patches(tiles, step.before);
        check(near(*ground(tiles, {102.0, 198.0}), 100.0), "undone");
    }
    // Tiles made where there is none; another preview drops them; cancelled.
    {
        auto tiles = flat_tiles();
        s.feather = 0.0;
        s.blend = HeightmapBlend::replace;
        s.corner = {20.0 * 2048.0, 20.0 * 2048.0};
        s.offset = 10.0;
        TerrainEdit edit(tiles, {});
        const TerrainEdit::MakeTile make = [](const std::int32_t x, const std::int32_t z) {
            return std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 10.0));
        };
        check(edit.heightmap(s, *image, nullptr, make, error), "over no ground: " + error);
        (void)edit.take_changes();
        check(tiles.get(20, 20) != nullptr && near(*ground(tiles, {20.0 * 2048.0 + 2.0, 20.0 * 2048.0}), 20.0), "a tile made for it");
        s.corner = {30.0 * 2048.0, 30.0 * 2048.0};
        check(edit.heightmap(s, *image, nullptr, make, error), "moved: " + error);
        check(!tiles.get(20, 20) && tiles.get(30, 30), "the first tile dropped, another made");
        auto step = edit.finish();
        (void)apply_terrain_patches(tiles, step.before);
        check(!tiles.get(30, 30), "undone: no tile");
        (void)apply_terrain_patches(tiles, step.after);
        check(tiles.get(30, 30) != nullptr, "redone: the tile back");
        TerrainEdit cancelled(tiles, {});
        s.corner = {40.0 * 2048.0, 40.0 * 2048.0};
        (void)cancelled.heightmap(s, *image, nullptr, make, error);
        cancelled.cancel();
        check(!tiles.get(40, 40), "cancelled: no tile");
    }
    // A heightmap laid exactly on a tile's edges (its last row and column the
    // next tiles' first samples): that tile made, none round it (they would
    // be tiles of its edge repeated); a tile of ground beside it takes the
    // shared edge.
    {
        auto tiles = flat_tiles();
        HeightmapImage whole{.width = 3, .height = 3, .values = std::vector<float>(9, 1000.0f)};
        HeightmapSettings m = s;
        m.feather = 0.0;
        m.blend = HeightmapBlend::replace;
        m.spacing = 1024.0;
        m.multiplier = 0.01;
        m.offset = 0.0;
        m.corner = {50.0 * 2048.0 - 1024.0, 50.0 * 2048.0 + 1024.0};
        TerrainEdit edit(tiles, {});
        const TerrainEdit::MakeTile make = [](const std::int32_t x, const std::int32_t z) {
            return std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 0.0));
        };
        check(edit.heightmap(m, whole, nullptr, make, error), "on a tile's edges: " + error);
        (void)edit.take_changes();
        int made = 0;
        for (int z = 49; z <= 51; ++z)
            for (int x = 49; x <= 51; ++x) made += tiles.get(x, z) != nullptr;
        check(tiles.get(50, 50) != nullptr && made == 1, "its tile made, none round it (" + std::to_string(made) + " tiles)");
        check(near(*ground(tiles, {50.0 * 2048.0, 50.0 * 2048.0}), 10.0) && near(*ground(tiles, {50.0 * 2048.0 + 1020.0, 50.0 * 2048.0 - 1020.0}), 10.0),
              "the heightmap's heights to its edges");
        edit.cancel();
        // Only an edge of it over no ground: nothing to make.
        m.corner = {60.0 * 2048.0 + 1024.0, 60.0 * 2048.0 + 1024.0};
        HeightmapImage line{.width = 1, .height = 3, .values = std::vector<float>(3, 1000.0f)};
        TerrainEdit edge(tiles, {});
        check(!edge.heightmap(m, line, nullptr, make, error) && !tiles.get(60, 60) && !tiles.get(61, 60), "an edge alone makes no tile");
        edge.cancel();
    }
    // A made tile has the heightmap's heights as they are whatever the blend
    // (no ground before to add to, keep or mask); past the image its edge
    // pixels'; counted before Apply.
    {
        HeightmapImage black{.width = 2, .height = 2, .values = {0.0f, 0.0f, 0.0f, 0.0f}};
        for (const auto blend : {HeightmapBlend::replace, HeightmapBlend::add, HeightmapBlend::max, HeightmapBlend::min, HeightmapBlend::mask}) {
            auto tiles = flat_tiles();
            HeightmapSettings m = s;
            m.blend = blend;
            m.corner = {20.0 * 2048.0, 20.0 * 2048.0};
            m.offset = 10.0;
            m.feather = 2.0;
            TerrainEdit edit(tiles, {});
            const TerrainEdit::MakeTile make = [](const std::int32_t x, const std::int32_t z) {
                return std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 10.0));
            };
            check(edit.heightmap(m, *image, blend == HeightmapBlend::mask ? &black : nullptr, make, error), "over no ground: " + error);
            const auto count = edit.import_count();
            (void)edit.take_changes();
            const double x0 = 20.0 * 2048.0, z0 = 20.0 * 2048.0;
            const bool as_is = near(*ground(tiles, {x0, z0}), 10.0) && near(*ground(tiles, {x0 + 2.0, z0}), 20.0)
                               && near(*ground(tiles, {x0 + 6.0, z0 - 6.0}), 160.0);
            const bool beyond = near(*ground(tiles, {x0 + 500.0, z0 - 6.0}), 160.0) && near(*ground(tiles, {x0 - 900.0, z0 + 700.0}), 10.0);
            check(as_is && beyond, std::string("a made tile of the heightmap's heights: ") + heightmap_blend_key(blend));
            check(count.made == 1 && count.changed == 0 && count.tile_bytes > 2'000'000 && count.video_bytes > 2'000'000,
                  "counted: a tile made, its memory (" + std::to_string(count.tile_bytes) + " bytes)");
        }
        // Half over tile 1, 0 (its east edge at x 3072), half past it: one
        // made, one changed, their edge the image's.
        auto tiles = flat_tiles();
        HeightmapSettings m = s;
        m.blend = HeightmapBlend::replace;
        m.corner = {3068.0, 0.0};
        m.offset = 10.0;
        m.feather = 0.0;
        TerrainEdit edit(tiles, {});
        const TerrainEdit::MakeTile make = [](const std::int32_t x, const std::int32_t z) {
            return std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 10.0));
        };
        check(edit.heightmap(m, *image, nullptr, make, error), "over the edge: " + error);
        const auto count = edit.import_count();
        (void)edit.take_changes();
        check(count.made == 1 && count.changed == 1, "one tile made, one changed: " + std::to_string(count.made) + ", " + std::to_string(count.changed));
        check(near(*ground(tiles, {3070.0, 0.0}), 20.0) && near(*ground(tiles, {3074.0, -2.0}), 80.0) && near(*ground(tiles, {3060.0, 0.0}), 100.0),
              "the image on both, the old ground beside it");
        const auto* west = tiles.loaded(1, 0);
        const auto* east = tiles.loaded(2, 0);
        check(west && east && std::abs(west->height(513, assets::terrain_cells) - east->height(513, 0)) <= 0.0100001 && near(east->height(513, 0), 70.0),
              "their edge the same in both, the image's");
        check(east && near(east->height(100, 0), 100.0, 0.011), "the made tile's edge past the image on the ground beside it");
    }
    // RAW16: both byte orders, a square found by its size.
    {
        const std::string little{"\x01\x00\x02\x00\x03\x00\x04\x00", 8}, big{"\x00\x01\x00\x02\x00\x03\x00\x04", 8};
        write(folder / "l.raw", little);
        write(folder / "b.r16", big);
        HeightmapSettings r;
        r.format = HeightmapFormat::raw16;
        r.file = folder / "l.raw";
        const auto l = read_heightmap(r, error);
        r.file = folder / "b.r16";
        r.big_endian = true;
        const auto b = read_heightmap(r, error);
        check(l && b && l->width == 2 && l->values == b->values && l->values[3] == 4.0f, "RAW16 by byte order");
        r.width = 3;
        r.height = 2;
        check(!read_heightmap(r, error), "the wrong size refused: " + error);
    }
    // By latitude and longitude: its corners where MSTS's map has them.
    {
        HeightmapSettings g;
        g.geographic = true;
        g.north = 48.01;
        g.south = 48.0;
        g.west = 35.0;
        g.east = 35.01;
        HeightmapImage flat{.width = 2, .height = 2, .values = {0.0f, 0.0f, 0.0f, 0.0f}};
        const auto area = heightmap_area(g, flat);
        const auto nw = formats::msts_route_position(48.01, 35.0);
        check(area && nw, "an area on the map");
        if (area && nw) {
            const auto p = route_point(*nw);
            check(std::abs(area->west - p.x) < 200.0 && std::abs(area->north - p.z) < 1.0, "its north-west corner");
            const auto pixel = heightmap_pixel(g, flat, p);
            check(pixel && std::abs(pixel->first) < 1e-3 && std::abs(pixel->second) < 1e-3, "the corner pixel there");
            check(area->east - area->west > 600.0 && area->east - area->west < 900.0 && area->north - area->south > 1000.0 && area->north - area->south < 1200.0,
                  "about 0.01 degree's size");
        }
    }
    fs::remove_all(folder, ec);
}

// The same stroke at 30 and at 240 frames a second: the same dabs, the
// same ground; held still a second, raise at full strength 5 m at 20 m.
void frame_rate() {
    // Held at (100, 100) a second, dragged east 200 m in 2 s, on 10 m in a
    // second (slowly: dabs by time), held half a second.
    const auto path = [](const double t) -> RoutePoint {
        if (t < 1.0) return {100.0, 100.0};
        if (t < 3.0) return {100.0 + (t - 1.0) * 100.0, 100.0};
        if (t < 4.0) return {300.0 + (t - 3.0) * 10.0, 100.0};
        return {310.0, 100.0};
    };
    // 133 frames at 30 a second (4.43 s: the end not on a dab's time).
    const auto run = [&](const int fps, const BrushKind kind) {
        auto tiles = flat_tiles();
        TerrainEdit edit(tiles, brush(kind, 20.0, 1.0));
        const double dt = 1.0 / fps;
        const int frames = 133 * fps / 30;
        edit.step(path(0.0), 0.0);
        for (int f = 1; f <= frames; ++f) edit.step(path(f * dt), dt);
        (void)edit.take_changes();
        std::vector<double> ground_at;
        for (double x = 60.0; x <= 350.0; x += 2.0)
            for (double z = 70.0; z <= 130.0; z += 2.0) ground_at.push_back(*ground(tiles, {x, z}));
        return std::pair(edit.dabs(), ground_at);
    };
    for (const auto kind : {BrushKind::raise, BrushKind::lower, BrushKind::noise}) {
        const auto [dabs30, ground30] = run(30, kind);
        const auto [dabs240, ground240] = run(240, kind);
        double worst = 0.0;
        for (std::size_t i = 0; i < ground30.size(); ++i) worst = (std::max)(worst, std::abs(ground30[i] - ground240[i]));
        std::cout << brush_key(kind) << " at 30 and 240 frames a second: " << dabs30 << " and " << dabs240 << " dabs, " << worst * 1000.0
                  << " mm apart at most" << std::endl;
        check(dabs30 == dabs240 && worst <= 0.011, std::string("at 30 and 240 frames a second the same: ") + brush_key(kind) + " dabs "
                                                      + std::to_string(dabs30) + ", " + std::to_string(dabs240) + ", worst " + std::to_string(worst) + " m");
    }
    {
        auto tiles = flat_tiles();
        TerrainEdit edit(tiles, brush(BrushKind::raise, 20.0, 1.0));
        edit.step({100.0, 100.0}, 0.0);
        for (int f = 1; f <= 240; ++f) edit.step({100.0, 100.0}, 1.0 / 240.0);
        (void)edit.take_changes();
        check(edit.dabs() == 11 && near(*ground(tiles, {100.0, 100.0}), 105.5, 0.02),
              "held a second: a dab and ten more, 5 m a second (" + std::to_string(*ground(tiles, {100.0, 100.0})) + " m)");
        // A stall (the game paused a while): half a second's dabs at most.
        edit.step({100.0, 100.0}, 3.0);
        check(edit.dabs() == 16, "a stall counts as half a second: " + std::to_string(edit.dabs()));
    }
}

// An edit beside the route's MSTS ground: the MSTS tile the stroke's edge
// touches made own with it (their shared edge the same); the MSTS tiles it
// does not touch left, and the own tiles' edges on their ground.
void msts_neighbours() {
    std::map<std::pair<int, int>, formats::TerrainTile> msts;
    for (int x = -1; x <= 3; ++x) {
        for (int z = -1; z <= 1; ++z) {
            formats::TerrainTile t;
            t.tile_x = x;
            t.tile_z = z;
            t.sample_count = 256;
            t.sample_size = 8.0f;
            t.sample_floor = 0.0f;
            t.sample_scale = 0.01f;
            t.patches_per_side = 16;
            t.patches.resize(256);
            t.heights.resize(256 * 256);
            for (int r = 0; r < 256; ++r) {
                for (int c = 0; c < 256; ++c) {
                    const double gx = x * 2048.0 - 1024.0 + c * 8.0, gz = z * 2048.0 + 1024.0 - r * 8.0;
                    const double h = 100.0 + 20.0 * std::sin(gx / 300.0) * std::cos(gz / 400.0);
                    t.heights[static_cast<std::size_t>(r) * 256 + c] = static_cast<std::uint16_t>(std::lround(h / 0.01));
                }
            }
            msts.emplace(std::pair{x, z}, std::move(t));
        }
    }
    const auto msts_grid = [&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        const auto found = msts.find({x, z});
        if (found == msts.end()) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(found->second));
    };
    const assets::HeightField field(msts_grid);
    // As the editor reads a route's ground: an MSTS tile made own when an edit comes to it.
    TerrainTiles tiles([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<assets::TerrainTile> {
        const auto found = msts.find({x, z});
        if (found == msts.end()) return nullptr;
        auto own = std::make_shared<assets::TerrainTile>(assets::terrain_tile_from_msts(field, found->second));
        return own->heights.empty() ? nullptr : own;
    });
    TerrainEdit edit(tiles, brush(BrushKind::raise, 30.0));
    edit.to({1010.0, 0.0}); // tile 0, 0 by its east edge (x 1024)
    for (int i = 0; i < 5; ++i) edit.dab();
    (void)edit.take_changes();
    (void)edit.finish();
    check(tiles.is_changed(0, 0) && tiles.is_changed(1, 0), "the MSTS tile beside the stroke made own with it");
    check(!tiles.is_changed(0, 1) && !tiles.is_changed(0, -1) && !tiles.is_changed(2, 0), "the MSTS tiles it does not touch left");
    const auto* a = tiles.loaded(0, 0);
    const auto* b = tiles.loaded(1, 0);
    if (!a || !b) return;
    double edge = 0.0;
    for (std::uint32_t r = 0; r < assets::terrain_samples; ++r) edge = (std::max)(edge, static_cast<double>(std::abs(a->height(r, assets::terrain_cells) - b->height(r, 0))));
    check(edge <= (std::max)(a->step, b->step) + 1e-9, "their shared edge the same from both (" + std::to_string(edge) + " m)");
    check(a->height(512, assets::terrain_cells) > *field.height(1, 0, -1024.0 + 1e-6, 0.0) + 1.0, "the stroke raised the edge in both");
    // The own tiles' other edges against MSTS's ground beside them (the
    // game draws and drives over both: no step).
    double worst = 0.0;
    for (std::uint32_t r = 1; r < assets::terrain_cells; ++r) {
        const double z = 1024.0 - r * 2.0;
        worst = (std::max)(worst, static_cast<double>(std::abs(b->height(r, assets::terrain_cells) - *field.height(2, 0, -1024.0 + 1e-6, z))));
        worst = (std::max)(worst, static_cast<double>(std::abs(a->height(r, 0) - *field.height(-1, 0, 1024.0 - 1e-6, z))));
    }
    for (std::uint32_t c = 1; c < assets::terrain_cells; ++c) {
        const double x = c * 2.0 - 1024.0;
        worst = (std::max)(worst, static_cast<double>(std::abs(a->height(0, c) - *field.height(0, 1, x, -1024.0 + 1e-6))));
        worst = (std::max)(worst, static_cast<double>(std::abs(b->height(assets::terrain_cells, c) - *field.height(1, -1, x, 1024.0 - 1e-6))));
    }
    check(worst <= (std::max)(a->step, b->step) * 0.5 + 0.002, "the own tiles' edges on the MSTS ground beside them (" + std::to_string(worst) + " m)");
    // The game's ground: the saved own tiles among MSTS's, the same across each edge.
    const auto a_grid = std::make_shared<const assets::HeightGrid>(assets::height_grid(*a));
    const auto b_grid = std::make_shared<const assets::HeightGrid>(assets::height_grid(*b));
    const assets::HeightField game([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        if (z == 0 && x == 0) return a_grid;
        if (z == 0 && x == 1) return b_grid;
        return msts_grid(x, z);
    });
    double across = 0.0;
    for (double along = -1000.0; along <= 1000.0; along += 7.3) {
        for (const auto& [inside, outside] : std::vector<std::pair<std::array<double, 4>, std::array<double, 4>>>{
                 {{1, 0, 1023.999, along}, {2, 0, -1023.999, along}},  // b | MSTS east
                 {{0, 0, -1023.999, along}, {-1, 0, 1023.999, along}}, // MSTS west | a
                 {{0, 0, along, 1023.999}, {0, 1, along, -1023.999}},  // a | MSTS north
                 {{1, 0, along, -1023.999}, {1, -1, along, 1023.999}}, // b | MSTS south
                 {{0, 0, 1023.999, along}, {1, 0, -1023.999, along}}}) { // a | b
            const auto h0 = game.height(static_cast<std::int32_t>(inside[0]), static_cast<std::int32_t>(inside[1]), inside[2], inside[3]);
            const auto h1 = game.height(static_cast<std::int32_t>(outside[0]), static_cast<std::int32_t>(outside[1]), outside[2], outside[3]);
            across = h0 && h1 ? (std::max)(across, static_cast<double>(std::abs(*h0 - *h1))) : 1e9;
        }
    }
    std::cout << "own tiles among MSTS's: shared edge " << edge * 1000.0 << " mm, edges on MSTS's " << worst * 1000.0 << " mm, across "
              << across * 1000.0 << " mm" << std::endl;
    check(across <= 0.012, "no step across the edges of own and MSTS ground (" + std::to_string(across) + " m)");
}

// Adding ground and removing a tile (TerrainEdit::add_tiles, remove_tile).

// The ground beside the new tiles: a gentle relief.
double relief(const double gx, const double gz) {
    return 100.0 + 25.0 * std::sin(gx / 310.0) * std::cos(gz / 470.0) + 0.002 * gx;
}

std::shared_ptr<assets::TerrainTile> relief_tile(const std::int32_t x, const std::int32_t z) {
    const auto n = assets::terrain_samples;
    std::vector<float> metres(static_cast<std::size_t>(n) * n);
    for (std::uint32_t r = 0; r < n; ++r)
        for (std::uint32_t c = 0; c < n; ++c)
            metres[static_cast<std::size_t>(r) * n + c] = static_cast<float>(relief(x * 2048.0 - 1024.0 + c * 2.0, z * 2048.0 + 1024.0 - r * 2.0));
    auto tile = std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 0.0));
    assets::set_terrain_heights(*tile, metres);
    return tile;
}

// Tiles 0, 0 and 2, 0 of that relief; none elsewhere.
TerrainTiles two_apart() {
    return TerrainTiles([](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<assets::TerrainTile> {
        if ((x == 0 || x == 2) && z == 0) return relief_tile(x, z);
        return nullptr;
    });
}

void adding_and_removing() {
    const auto n = assets::terrain_cells;
    std::string error;
    // Between two tiles of ground: both edges theirs point for point, the
    // free edges at the height given, smooth inside.
    {
        auto tiles = two_apart();
        TerrainEdit edit(tiles, BrushSettings{});
        const std::vector<TerrainKey> keys{{1, 0}};
        const auto started = std::chrono::steady_clock::now();
        check(edit.add_tiles(keys, 50.0, error), "a tile added between two: " + error);
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        const auto* made = tiles.get(1, 0);
        const auto* west = tiles.get(0, 0);
        const auto* east = tiles.get(2, 0);
        check(made && west && east, "the tiles there");
        if (!made || !west || !east) return;
        double off = 0.0;
        for (std::uint32_t r = 0; r <= n; ++r) {
            off = (std::max)(off, static_cast<double>(std::abs(made->height(r, 0) - west->height(r, n))));
            off = (std::max)(off, static_cast<double>(std::abs(made->height(r, n) - east->height(r, 0))));
        }
        check(off == 0.0, "its edges the neighbours' point for point (" + std::to_string(off) + " m off)");
        check(made->step == 0.01, "1 cm steps");
        check(near(made->height(0, 512), 50.0) && near(made->height(n, 512), 50.0), "the free edges at the height given: " + std::to_string(made->height(0, 512)));
        double low = 1e9, high = -1e9, bump = 0.0, inside_low = 1e9, inside_high = -1e9;
        for (std::uint32_t r = 0; r <= n; ++r)
            for (std::uint32_t c = 0; c <= n; ++c) {
                const double h = made->height(r, c);
                if (r == 0 || c == 0 || r == n || c == n) {
                    low = (std::min)(low, h), high = (std::max)(high, h);
                    continue;
                }
                inside_low = (std::min)(inside_low, h), inside_high = (std::max)(inside_high, h);
                const double mean = 0.25 * (made->height(r - 1, c) + made->height(r + 1, c) + made->height(r, c - 1) + made->height(r, c + 1));
                bump = (std::max)(bump, std::abs(h - mean));
            }
        check(inside_low >= low - 5.0 && inside_high <= high + 5.0, "inside near its edges' heights");
        check(bump <= 0.02, "smooth inside (" + std::to_string(bump) + " m from its neighbours' mean)");
        // No crease at the edges it shares: it leaves each at the
        // neighbour's slope (over 8 m), away from the corners.
        double crease = 0.0;
        for (std::uint32_t r = 256; r <= n - 256; ++r) {
            crease = (std::max)(crease, std::abs((made->height(r, 4) - made->height(r, 0)) - (west->height(r, n) - west->height(r, n - 4))) / 8.0);
            crease = (std::max)(crease, std::abs((made->height(r, n - 4) - made->height(r, n)) - (east->height(r, 0) - east->height(r, 4))) / 8.0);
        }
        check(crease <= 0.004, "no crease at the shared edges (" + std::to_string(crease) + " of grade)");
        std::cout << "a tile between two: edges " << off * 1000.0 << " mm off, " << bump * 1000.0 << " mm from smooth, slopes across "
                  << crease * 100.0 << " % apart, inside " << inside_low << ".." << inside_high << " m (edges " << low << ".." << high
                  << "), made in " << ms << " ms" << std::endl;
        auto step = edit.finish();
        check(step.before.size() == 1 && step.after.size() == 1 && tiles.is_changed(1, 0) && tiles.unsaved().size() == 1, "one tile in the undo, unsaved");
        const double corner = tiles.get(0, 0)->height(0, n);
        (void)apply_terrain_patches(tiles, step.before);
        check(!tiles.get(1, 0), "undone: no ground there");
        (void)apply_terrain_patches(tiles, step.after);
        check(tiles.get(1, 0) && tiles.get(1, 0)->height(0, 0) == corner, "redone");
    }
    // Two made together beside the ground: the edge they share the same.
    {
        auto tiles = two_apart();
        TerrainEdit edit(tiles, BrushSettings{});
        const std::vector<TerrainKey> keys{{1, 0}, {1, 1}};
        const auto started = std::chrono::steady_clock::now();
        check(edit.add_tiles(keys, 80.0, error), "two tiles added: " + error);
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        const auto* south = tiles.get(1, 0);
        const auto* north = tiles.get(1, 1);
        const auto* west = tiles.get(0, 0);
        check(south && north && west, "both made");
        if (!south || !north || !west) return;
        double shared = 0.0, beside = 0.0;
        for (std::uint32_t c = 0; c <= n; ++c) shared = (std::max)(shared, static_cast<double>(std::abs(south->height(0, c) - north->height(n, c))));
        for (std::uint32_t r = 0; r <= n; ++r) beside = (std::max)(beside, static_cast<double>(std::abs(south->height(r, 0) - west->height(r, n))));
        check(shared == 0.0 && beside == 0.0, "the shared edge one (" + std::to_string(shared) + " m), the ground's taken (" + std::to_string(beside) + " m)");
        check(near(north->height(512, 0), 80.0) && near(north->height(0, 512), 80.0), "the north tile's free edges at the height");
        check(std::abs(south->height(512, 512) - north->height(n - 1, 512)) < 1.0, "no step across");
        std::cout << "two tiles made together in " << ms << " ms" << std::endl;
    }
    // A tile alone: flat at the height.
    {
        TerrainTiles tiles([](std::int32_t, std::int32_t) -> std::shared_ptr<assets::TerrainTile> { return nullptr; });
        TerrainEdit edit(tiles, BrushSettings{});
        const std::vector<TerrainKey> keys{{5, -3}};
        check(edit.add_tiles(keys, 42.5, error), "a lone tile: " + error);
        const auto* tile = tiles.get(5, -3);
        bool flat = tile != nullptr;
        if (tile)
            for (std::uint32_t r = 0; r <= n && flat; ++r)
                for (std::uint32_t c = 0; c <= n && flat; ++c) flat = std::abs(tile->height(r, c) - 42.5) < 1e-4;
        check(flat, "flat at 42.5 m");
    }
    // Refused: ground there already, too many at once.
    {
        auto tiles = two_apart();
        TerrainEdit edit(tiles, BrushSettings{});
        const std::vector<TerrainKey> there{{0, 0}};
        check(!edit.add_tiles(there, 50.0, error), "ground there already: refused");
        std::vector<TerrainKey> many;
        for (int i = 0; i < 65; ++i) many.emplace_back(10 + i % 8, 10 + i / 8);
        check(!edit.add_tiles(many, 50.0, error), "65 tiles at once refused");
        check(edit.made_tiles() == 0, "none made");
    }
    // The cover: the ground along the edges it shares, else the nearest
    // new tile's, else the fallback.
    {
        const auto layered = [](const std::int32_t x, const std::int32_t z) {
            auto tile = relief_tile(x, z);
            tile->layers = {assets::TerrainLayer{.material = "TERRTEX/grass.material.json5", .tiling = 4.0f}};
            return tile;
        };
        // MSTS's patches: road along its west column, field elsewhere.
        const auto patched = [](const std::int32_t x, const std::int32_t z) {
            auto tile = relief_tile(x, z);
            tile->patch_shaders = {formats::TerrainShader{.name = "DetailTerrain", .textures = {"field.ace", "microtex.ace"}},
                                   formats::TerrainShader{.name = "DetailTerrain", .textures = {"road.ace", "microtex.ace"}}};
            tile->patches_per_side = 16;
            tile->patches.resize(256);
            for (std::size_t i = 0; i < tile->patches.size(); ++i) {
                auto& p = tile->patches[i];
                p.du_dx = p.dv_dz = 0.0625f;
                p.flags = i % 16 == 0 ? 0xC0u : 0u;
                p.shader_index = i % 16 == 0 ? 1u : 0u;
            }
            return tile;
        };
        TerrainTiles tiles([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<assets::TerrainTile> {
            if (x == 0 && z == 0) return layered(x, z);
            if (x == 10 && z == 0) return patched(x, z);
            return nullptr;
        });
        TerrainEdit edit(tiles, BrushSettings{});
        const auto fallback = texture_cover("terrain.ace", "");
        // A row from the layered tile, one beside it on a corner only, one
        // each side of the patched tile, one alone.
        const std::vector<TerrainKey> keys{{1, 0}, {2, 0}, {3, 0}, {1, 1}, {9, 0}, {11, 0}, {20, 20}};
        check(edit.add_tiles(keys, 50.0, error, fallback), "covered tiles made: " + error);
        const auto layer_of = [&](const std::int32_t x, const std::int32_t z) {
            const auto* tile = tiles.get(x, z);
            return tile && tile->layers.size() == 1 && tile->patches.empty() && tile->weights[0].empty() ? tile->layers[0].material : std::string();
        };
        const auto texture_of = [&](const std::int32_t x, const std::int32_t z) {
            const auto* tile = tiles.get(x, z);
            if (!tile || !tile->layers.empty() || tile->patches.size() != 256 || tile->patch_shaders.size() != 1) return std::string();
            for (const auto& p : tile->patches)
                if (p.shader_index != 0 || p.flags != 0) return std::string("?");
            return tile->patch_shaders[0].textures.front();
        };
        check(layer_of(1, 0) == "TERRTEX/grass.material.json5" && layer_of(2, 0) == layer_of(1, 0) && layer_of(3, 0) == layer_of(1, 0),
              "a row from a layered tile: its layer all along (" + layer_of(3, 0) + ")");
        check(layer_of(1, 1) == layer_of(1, 0), "beside it: the new neighbour's (" + layer_of(1, 1) + ")");
        check(texture_of(9, 0) == "road.ace" && texture_of(11, 0) == "field.ace",
              "beside MSTS's patches: what their shared edge has (" + texture_of(9, 0) + ", " + texture_of(11, 0) + "), no water");
        check(texture_of(20, 20) == "terrain.ace", "alone: the fallback");
        const auto& covers = edit.made_covers();
        check(covers.size() == keys.size() && covers.at({20, 20}).name == "terrain.ace" && !covers.at({20, 20}).from_beside &&
                  covers.at({3, 0}).from_beside,
              "the covers told");
        const auto* corner = tiles.get(5, 5);
        check(!corner, "nothing made where not asked");
        TerrainTiles none([](std::int32_t, std::int32_t) -> std::shared_ptr<assets::TerrainTile> { return nullptr; });
        TerrainEdit grey(none, BrushSettings{});
        const std::vector<TerrainKey> one{{0, 0}};
        check(grey.add_tiles(one, 10.0, error) && none.get(0, 0) && none.get(0, 0)->layers.empty() && none.get(0, 0)->patches.empty(),
              "no ground beside, no fallback: grey");
        // A corner only.
        TerrainTiles diagonal([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<assets::TerrainTile> {
            return x == 0 && z == 0 ? layered(x, z) : nullptr;
        });
        TerrainEdit on_corner(diagonal, BrushSettings{});
        const std::vector<TerrainKey> ne{{1, 1}};
        check(on_corner.add_tiles(ne, 50.0, error, fallback) && diagonal.get(1, 1) && diagonal.get(1, 1)->layers.size() == 1,
              "a corner shared: its ground");
    }
    // Cancelled: the made tile gone, the removed one back.
    {
        auto tiles = two_apart();
        TerrainEdit edit(tiles, BrushSettings{});
        const std::vector<TerrainKey> keys{{1, 0}};
        check(edit.add_tiles(keys, 50.0, error) && edit.remove_tile(2, 0, error), "made one, removed one: " + error);
        check(edit.made_tiles() == 1 && edit.removed_tiles() == 1 && !tiles.get(2, 0), "both in the edit");
        edit.cancel();
        check(!tiles.get(1, 0) && tiles.get(2, 0) && tiles.unsaved().empty(), "cancelled: as before");
    }
    // Removed: undone, redone; saved, its source and its MSTS tile's files
    // moved to the trash, the neighbour's kept; undone after that, its
    // files back; put back from the trash, refused where taken again,
    // deleted for good.
    {
        const auto folder = fs::temp_directory_path() / "openrts-editor-terrain-remove";
        std::error_code ec;
        fs::remove_all(folder, ec);
        const auto terrain = folder / "Terrain", msts = folder / "TILES";
        auto sources = assets::terrain_tile_sources(assets::flat_terrain_tile(0, 0, 100.0));
        write(terrain / "0_0.terrain.json5", sources.description);
        for (const auto& [file, bytes] : sources.files) write(terrain / file, bytes);
        const auto name = formats::terrain_tile_name(0, 0), other = formats::terrain_tile_name(1, 0);
        for (const auto& file : {name + ".t", name + "_y.raw", name + "_f.raw", other + ".t", other + "_y.raw"}) write(msts / file, "x");
        auto tiles = folder_tiles(terrain);
        TerrainEdit edit(tiles, BrushSettings{});
        check(edit.remove_tile(0, 0, error) && !tiles.get(0, 0) && tiles.cleared(0, 0), "removed: " + error);
        check(!edit.remove_tile(3, 3, error), "no ground: nothing to remove");
        auto step = edit.finish();
        (void)apply_terrain_patches(tiles, step.before);
        check(tiles.get(0, 0) && tiles.get(0, 0)->height(512, 512) == 100.0f && !tiles.cleared(0, 0), "undone: back");
        (void)apply_terrain_patches(tiles, step.after);
        check(!tiles.get(0, 0) && tiles.cleared(0, 0), "redone: gone");
        check(tiles.save(terrain, error, msts, folder) && tiles.unsaved().empty(), "saved: " + error);
        check(!fs::exists(terrain / "0_0.terrain.json5") && !fs::exists(msts / (name + ".t")) && !fs::exists(msts / (name + "_y.raw"))
                  && !fs::exists(msts / (name + "_f.raw")),
              "its files out of the project, the MSTS tile's too");
        check(fs::exists(msts / (other + ".t")) && fs::exists(msts / (other + "_y.raw")), "the neighbour's MSTS tile kept");
        auto trashed = trashed_tiles(folder);
        const auto files = 4 + sources.files.size(); // its description and images, the MSTS tile's three
        check(trashed.size() == 1 && trashed[0].tile == TerrainKey{0, 0} && trashed[0].files.size() == files &&
                  fs::exists(trashed[0].folder / "Terrain" / "0_0.terrain.json5") && fs::exists(trashed[0].folder / "TILES" / (name + ".t")) &&
                  fs::exists(trashed[0].folder / trash_list_name) && trashed[0].folder.parent_path().filename() == "Trash",
              "in the trash with its files: " + std::to_string(trashed.size()));
        // Undone after the save: saved again, its files back from the trash.
        (void)apply_terrain_patches(tiles, step.before);
        check(tiles.get(0, 0) && !tiles.cleared(0, 0), "undone after the save: back");
        check(tiles.save(terrain, error, msts, folder) && fs::exists(terrain / "0_0.terrain.json5") && fs::exists(msts / (name + ".t")) &&
                  fs::exists(msts / (name + "_f.raw")) && trashed_tiles(folder).empty() && !fs::exists(trashed[0].folder),
              "saved: its files back from the trash, the trash empty: " + error);
        // Redone and saved: in the trash again; put back from there.
        (void)apply_terrain_patches(tiles, step.after);
        check(tiles.save(terrain, error, msts, folder) && !fs::exists(msts / (name + ".t")), "redone, saved: " + error);
        trashed = trashed_tiles(folder);
        check(trashed.size() == 1, "in the trash again");
        // Its place taken again (a file there): refused, nothing moved.
        write(msts / (name + "_y.raw"), "new");
        check(!restore_from_trash(folder, trashed[0], error) && fs::exists(trashed[0].folder / "Terrain" / "0_0.terrain.json5") &&
                  !fs::exists(terrain / "0_0.terrain.json5"),
              "put back where a file is again: refused (" + error + ")");
        fs::remove(msts / (name + "_y.raw"), ec);
        check(restore_from_trash(folder, trashed[0], error) && fs::exists(terrain / "0_0.terrain.json5") && fs::exists(msts / (name + "_y.raw")) &&
                  trashed_tiles(folder).empty() && !fs::exists(trashed[0].folder),
              "put back: " + error);
        auto read_back = folder_tiles(terrain);
        check(read_back.get(0, 0) && read_back.get(0, 0)->height(512, 512) == 100.0f, "the tile read back as it was");
        // Deleted for good.
        const std::vector<std::string> one{"TILES/" + other + "_y.raw"};
        const auto item = move_to_trash(folder, {1, 0}, one, error);
        check(item && !fs::exists(msts / (other + "_y.raw")) && trashed_tiles(folder).size() == 1, "moved to the trash: " + error);
        check(item && delete_from_trash(folder, *item, error) && trashed_tiles(folder).empty() && !fs::exists(item->folder), "deleted for good: " + error);
        const std::vector<std::string> outside{"../x.t"};
        check(!move_to_trash(folder, {1, 0}, outside, error), "nothing from outside the project");
        // A tile made where one was removed, undone: the place stays
        // cleared; saved, the removed tile's files go to the trash and the
        // new one's are written.
        auto again = folder_tiles(terrain);
        again.remove(0, 0, true);
        TerrainEdit make(again, BrushSettings{});
        const std::vector<TerrainKey> keys{{0, 0}};
        check(make.add_tiles(keys, 10.0, error) && !again.cleared(0, 0) && again.files_removed(0, 0), "made again: " + error);
        auto made = make.finish();
        (void)apply_terrain_patches(again, made.before);
        check(!again.get(0, 0) && again.cleared(0, 0), "undone: cleared again");
        (void)apply_terrain_patches(again, made.after);
        check(again.get(0, 0) && again.files_removed(0, 0), "redone: over the removed tile's files");
        check(again.save(terrain, error, msts, folder) && fs::exists(terrain / "0_0.terrain.json5") && !fs::exists(msts / (name + ".t")),
              "saved: " + error);
        trashed = trashed_tiles(folder);
        check(trashed.size() == 1 && fs::exists(trashed[0].folder / "TILES" / (name + ".t")), "the removed tile's files in the trash");
        auto newer = folder_tiles(terrain);
        check(newer.get(0, 0) && near(newer.get(0, 0)->height(512, 512), 10.0), "the new tile written");
        fs::remove_all(folder, ec);
    }
}

void msts_map() {
    bool round = true;
    for (const auto& [lat, lon] : std::vector<std::pair<double, double>>{{48.5, 35.0}, {55.75, 37.6}, {-33.9, 18.4}, {64.0, -21.9}, {10.0, -84.0}}) {
        const auto place = formats::msts_route_position(lat, lon);
        if (!place) {
            round = false;
            continue;
        }
        check(std::abs(place->x) <= 1024.0 + 1e-6 && std::abs(place->z) <= 1024.0 + 1e-6, "within its tile");
        const auto back = formats::msts_geo_point(place->tile_x, place->tile_z, place->x, place->z);
        round = round && back && std::abs(back->latitude - lat) < 1e-7 && std::abs(back->longitude - lon) < 1e-7;
    }
    check(round, "MSTS's map both ways");
}

// The tools in a project: a stroke and an import, steps of the World's undo.
void in_a_project() {
    const auto work = fs::temp_directory_path() / "openrts-editor-terrain-test";
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string error;
    auto made = project::create_project(work / "p", "Ground", "Ground_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    write(made->content() / "Ground_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Ground_test ) )\n");
    // Its own ground: tile 0, 0 flat at 100 m.
    {
        auto sources = assets::terrain_tile_sources(assets::flat_terrain_tile(0, 0, 100.0));
        write(made->terrain() / "0_0.terrain.json5", sources.description);
        for (const auto& [file, bytes] : sources.files) write(made->terrain() / file, bytes);
    }
    // Its track (no track scene: the route's database): a line over tile 2, 0.
    {
        formats::TrackDatabase database;
        database.serial = 1;
        database.nodes.resize(2);
        auto& node = database.nodes[1];
        node.index = 1;
        node.kind = formats::TrackNodeKind::vector;
        node.sections.push_back({.tile_x = 2, .tile_z = 0, .x = -300.0f, .y = 100.0f, .z = 10.0f});
        node.sections.push_back({.tile_x = 2, .tile_z = 0, .x = 300.0f, .y = 100.0f, .z = 10.0f});
        const auto text = formats::write_track_database(database);
        const auto back = formats::parse_track_database(text);
        check(back.ok() && back.nodes.size() == 2 && back.nodes[1].sections.size() == 2, "the test's track database reads back: " + back.error);
        write(made->content() / "Ground_test.tdb", text);
    }
    const auto out = work / "out" / "Ground_test";
    const auto built = project::build_project(*made, {.output = out, .jobs = 2, .version = "test"});
    check(built.ok(), "the project builds: " + built.error);
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Ground_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Ground_test"));

    ImGui::CreateContext();
    {
        World world;
        check(world.attach(*made, content, error) && world.active(), "the world attaches: " + error);
        FrameState frame;
        frame.route_content = content;
        const Bridge bridge;
        TerrainTools tools;
        const auto set_new_ground = [&](const project::NewGround& ground, std::string& e) {
            auto next = *made;
            next.new_ground = ground;
            if (!project::save_project(next, e)) return false;
            made->new_ground = ground;
            return true;
        };
        tools.update({.frame = &frame,
                      .bridge = &bridge,
                      .project = &*made,
                      .world = &world,
                      .tab = Tab::edit,
                      .tool = Tool::terrain,
                      .set_new_ground = set_new_ground});
        // An object on the ground, one far above it.
        const auto house = world.create_model("SHAPES/house.s", {.tile_x = 0, .tile_z = 0, .position = {10.0, 100.0, 20.0}}, "House", error);
        const auto high = world.create_model("SHAPES/lamp.s", {.tile_x = 0, .tile_z = 0, .position = {12.0, 130.0, 20.0}}, "High", error);
        check(house && high, "objects placed: " + error);
        if (house && high) {
            const auto steps = world.undo().size();
            const RoutePoint here{10.0, 20.0};
            const auto result = tools.stroke(brush(BrushKind::raise, 30.0), std::span(&here, 1), true, "Raise");
            check(result.changed && result.objects_moved == 1, "a stroke; the object on the ground followed it: " + std::to_string(result.objects_moved));
            check(world.undo().size() == steps + 1 && world.undo().undo_name() == "Raise", "one step of the undo");
            const double raised = *ground(tools.tiles(), here);
            check(near(world.route_pose(*house)->position.y, raised, 0.02) && raised > 100.5, "the house on the raised ground");
            check(world.route_pose(*high)->position.y == 130.0, "the one above the ground stayed");
            const auto updates = tools.take_updates();
            check(!updates.empty() && updates.back().whole && updates.back().tile, "the game gets the tile");
            world.undo().undo();
            check(near(*ground(tools.tiles(), here), 100.0) && world.route_pose(*house)->position.y == 100.0, "undone: the ground and the house back");
            world.undo().redo();
            check(near(*ground(tools.tiles(), here), raised), "redone");
            check(tools.unsaved() == 1, "a tile unsaved");
            check(tools.save(error) && tools.unsaved() == 0, "saved: " + error);
            // Undone past the save: not as the file any longer; redone: as it.
            world.undo().undo();
            check(tools.unsaved() == 1, "undone past the save: a tile unsaved");
            world.undo().redo();
            check(tools.unsaved() == 0, "redone to what was saved: none");
            auto again = folder_tiles(made->terrain());
            check(again.get(0, 0) && near(*ground(again, here), raised), "the project's Terrain source has it");

            // MCP: the tools as an AI client calls them.
            mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
            tools.add_tools(endpoint);
            bool failed = true;
            auto answer = call_tool(endpoint, "terrain_stroke",
                                    R"({"brush":"set_height","height":120,"radius":10,"strength":1,"hardness":1,"points":[{"tile_x":0,"tile_z":0,"x":-300,"z":-300}]})",
                                    &failed);
            {
                const auto parsed = core::json5::parse(answer);
                const auto* changed = parsed.ok() ? parsed.value->find("changed") : nullptr;
                check(!failed && changed && changed->is_boolean() && changed->boolean, "terrain_stroke: " + answer);
            }
            check(world.undo().undo_name() == std::string("MCP: ") + ui::tr("Set a height"), "its step: " + world.undo().undo_name());
            answer = call_tool(endpoint, "terrain_heights", R"({"points":[{"tile_x":0,"tile_z":0,"x":-300,"z":-300},{"tile_x":5,"tile_z":5,"x":0,"z":0}]})",
                               &failed);
            const auto heights = core::json5::parse(answer);
            check(!failed && heights.ok() && heights.value->is_array() && heights.value->items.size() == 2, "terrain_heights: " + answer);
            if (heights.ok() && heights.value->is_array() && heights.value->items.size() == 2) {
                const auto* h = heights.value->items[0].find("height");
                check(h && h->is_number() && near(h->number, 120.0), "the height set");
                const auto* own = heights.value->items[1].find("own");
                check(own && own->is_boolean() && !own->boolean, "no ground of its own far off");
            }
            call_tool(endpoint, "terrain_stroke", R"({"brush":"ramp","points":[{"tile_x":0,"tile_z":0,"x":0,"z":0}]})", &failed);
            check(failed, "a ramp with one point refused");
            // A heightmap: previewed, applied as one step, undone.
            check(tools.save(error) && tools.unsaved() == 0, "saved before the heightmap: " + error);
            std::vector<std::uint16_t> grey(9, 3000);
            write(made->root / "maps" / "hill.png", formats::encode_png_grey16(3, 3, grey));
            answer = call_tool(endpoint, "terrain_import",
                               R"({"action":"preview","file":"maps/hill.png","tile_x":0,"tile_z":0,"x":200,"z":200,"spacing":2,"multiplier":0.01,"offset":100})",
                               &failed);
            check(!failed && tools.previewing() && world.stepping(), "terrain_import preview: " + answer);
            check(near(*ground(tools.tiles(), {202.0, 198.0}), 130.0), "shown");
            answer = call_tool(endpoint, "terrain_import", R"({"action":"apply"})", &failed);
            check(!failed && !tools.previewing() && world.undo().undo_name() == std::string("MCP: ") + ui::tr("Import a heightmap"),
                  "applied as one step: " + answer + " " + world.undo().undo_name());
            const auto imported = tools.unsaved();
            world.undo().undo();
            check(near(*ground(tools.tiles(), {202.0, 198.0}), 100.0) && imported > 0 && tools.unsaved() == 0,
                  "the import undone, its tiles not unsaved any longer (" + std::to_string(imported) + " to " + std::to_string(tools.unsaved()) + ")");
            (void)call_tool(endpoint, "terrain_import", R"({"action":"preview","file":"maps/hill.png","x":200,"z":200,"tile_x":0,"tile_z":0})", &failed);
            answer = call_tool(endpoint, "terrain_import", R"({"action":"cancel"})", &failed);
            check(!failed && !world.stepping() && near(*ground(tools.tiles(), {202.0, 198.0}), 100.0), "a preview cancelled: " + answer);

            // One press of the button, held and dragged two seconds at 60
            // frames a second: one step of the undo, undone whole.
            const auto before_press = world.undo().size();
            const RoutePoint pressed{-600.0, -600.0};
            check(tools.press(brush(BrushKind::raise, 15.0), pressed), "pressed");
            check(!tools.press(brush(BrushKind::raise, 15.0), pressed), "a second press while held refused");
            for (int f = 1; f <= 120; ++f) tools.drag({-600.0 + f * 0.5, -600.0}, 1.0 / 60.0);
            check(world.stepping() && world.undo().size() == before_press, "held: the step open, nothing on the undo yet");
            tools.release();
            check(!world.stepping() && world.undo().size() == before_press + 1 && world.undo().undo_name() == ui::tr("Raise"),
                  "released: one step of the undo (" + std::to_string(world.undo().size() - before_press) + ")");
            check(*ground(tools.tiles(), {-570.0, -600.0}) > 101.0, "the held stroke raised the ground");
            world.undo().undo();
            check(near(*ground(tools.tiles(), {-570.0, -600.0}), 100.0) && near(*ground(tools.tiles(), pressed), 100.0), "undone whole");

            // Adding ground east of the project's tile, one step of the undo.
            check(tools.has_ground(0, 0) && !tools.has_ground(1, 0), "ground at 0, 0, none at 1, 0");
            (void)tools.take_updates();
            const std::vector<TerrainKey> east{{1, 0}};
            const auto added = tools.add_tiles(east, 90.0);
            check(added.error.empty() && added.changed && added.tiles == 1 && world.undo().undo_name() == ui::tr("Add ground"),
                  "a tile added: " + added.error + " " + world.undo().undo_name());
            {
                const auto* a = tools.tiles().get(0, 0);
                const auto* b = tools.tiles().get(1, 0);
                double off = a && b ? 0.0 : 1e9;
                for (std::uint32_t r = 0; a && b && r <= assets::terrain_cells; ++r)
                    off = (std::max)(off, static_cast<double>(std::abs(a->height(r, assets::terrain_cells) - b->height(r, 0))));
                check(off == 0.0, "its edge the project tile's (" + std::to_string(off) + " m)");
            }
            const auto shown = tools.take_updates();
            check(std::any_of(shown.begin(), shown.end(), [](const TerrainUpdate& u) { return u.tile_x == 1 && u.tile_z == 0 && u.tile && u.whole; }),
                  "the game gets the new tile");
            world.undo().undo();
            const auto gone = tools.take_updates();
            check(!tools.has_ground(1, 0) && std::any_of(gone.begin(), gone.end(), [](const TerrainUpdate& u) { return u.tile_x == 1 && u.tile_z == 0 && !u.tile; }),
                  "undone: none there, the game told");
            check(!tools.tiles().is_changed(1, 0), "undone: nothing to save there");
            world.undo().redo();
            check(tools.has_ground(1, 0), "redone");
            check(tools.save(error) && fs::exists(made->terrain() / "1_0.terrain.json5"), "saved as the project's own: " + error);
            // A tile with objects stays; one with track stays; the new one goes.
            const auto kept = tools.tile_contents(0, 0);
            check(kept.ground && kept.objects == 2 && !kept.track, "two objects on 0, 0: " + std::to_string(kept.objects));
            const auto refused = tools.remove_tile(0, 0);
            check(!refused.error.empty() && tools.has_ground(0, 0) && !refused.changed, "a tile with objects stays: " + refused.error);
            const std::vector<TerrainKey> further{{2, 0}};
            check(tools.add_tiles(further, 90.0).changed, "a tile at 2, 0");
            const auto tracked = tools.tile_contents(2, 0);
            check(tracked.ground && tracked.track && tracked.objects == 0, "track over 2, 0");
            check(!tools.remove_tile(2, 0).error.empty() && tools.has_ground(2, 0), "a tile with track stays");
            const auto removed = tools.remove_tile(1, 0);
            check(removed.error.empty() && removed.changed && !tools.has_ground(1, 0) && world.undo().undo_name() == ui::tr("Remove a tile"),
                  "a tile with nothing on it removed: " + removed.error);
            check(tools.has_ground(0, 0) && tools.has_ground(2, 0), "its neighbours stay");
            const auto edited = tools.edited_updates();
            check(std::any_of(edited.begin(), edited.end(), [](const TerrainUpdate& u) { return u.tile_x == 1 && u.tile_z == 0 && !u.tile; }),
                  "the game is given none there again after a build");
            world.undo().undo();
            check(tools.has_ground(1, 0), "the removal undone");
            world.undo().redo();
            check(tools.save(error) && !fs::exists(made->terrain() / "1_0.terrain.json5") && tools.trash().size() == 1 &&
                      tools.trash()[0].tile == TerrainKey{1, 0},
                  "saved: its source in the trash: " + error);

            // Put back from the trash: refused while ground is there again,
            // in memory or in the files (undone past the save).
            const auto item = core::path_text(tools.trash()[0].folder.filename());
            std::string message;
            const std::vector<TerrainKey> refill{{1, 0}};
            check(tools.add_tiles(refill, 70.0).changed, "ground there again");
            check(!tools.restore_trashed(item, message) && message.find("1, 0") != std::string::npos, "put back: refused, ground there (" + message + ")");
            world.undo().undo();
            check(!tools.has_ground(1, 0) && !tools.tiles().is_changed(1, 0), "undone: nothing to save there");
            world.undo().redo();
            check(tools.save(error), "saved: " + error);
            world.undo().undo();
            check(!tools.has_ground(1, 0) && tools.tiles().is_changed(1, 0) && !tools.restore_trashed(item, message), "refused while not saved");
            check(tools.save(error), "saved: " + error);
            (void)tools.take_updates();
            check(tools.restore_trashed(item, message) && tools.has_ground(1, 0) && fs::exists(made->terrain() / "1_0.terrain.json5") &&
                      tools.trash().empty(),
                  "put back: " + message);
            {
                const auto back = tools.take_updates();
                const auto* tile = tools.tiles().get(1, 0);
                check(tile && near(tile->height(512, 1024), 90.0, 0.02) &&
                          std::any_of(back.begin(), back.end(), [](const TerrainUpdate& u) { return u.tile_x == 1 && u.tile_z == 0 && u.tile && u.whole; }),
                      "the tile as it was, the game told");
            }
            check(tools.remove_tile(1, 0).changed && tools.save(error) && tools.trash().size() == 1, "removed and saved again: " + error);

            // The new tile's height and ground kept in the project.
            check(tools.usual_ground().empty(), "no ground on the project's tiles to take");
            answer = call_tool(endpoint, "terrain_new_ground", R"({"height":77.5,"texture":"terrain.ace"})", &failed);
            {
                std::string read_error;
                const auto reread = project::load_project(made->root, read_error);
                check(!failed && reread && reread->new_ground.height == 77.5 && reread->new_ground.texture == "terrain.ace" &&
                          tools.new_tile_height == 77.5,
                      "terrain_new_ground kept in project.json5: " + answer + read_error);
            }
            answer = call_tool(endpoint, "terrain_add_tiles", R"({"tiles":[{"tile_x":30,"tile_z":30}]})", &failed);
            {
                const auto* tile = tools.tiles().get(30, 30);
                check(!failed && answer.find("\"from_beside\": false") != std::string::npos && tile && tile->patch_shaders.size() == 1 &&
                          tile->patch_shaders[0].textures.front() == "terrain.ace" && near(tile->height(512, 512), 77.5),
                      "a lone tile: the project's ground and height: " + answer);
            }
            world.undo().undo();
            answer = call_tool(endpoint, "terrain_new_ground", R"({"clear":true})", &failed);
            check(!failed && made->new_ground.empty(), "unset: " + answer);

            // MCP: add and remove.
            answer = call_tool(endpoint, "terrain_add_tiles", R"({"tiles":[{"tile_x":-1,"tile_z":0},{"tile_x":0,"tile_z":0}],"height":95})", &failed);
            {
                const auto parsed = core::json5::parse(answer);
                const auto* count = parsed.ok() ? parsed.value->find("made") : nullptr;
                const auto* had = parsed.ok() ? parsed.value->find("had_ground") : nullptr;
                check(!failed && count && count->number == 1.0 && had && had->number == 1.0, "terrain_add_tiles: " + answer);
            }
            check(world.undo().undo_name() == std::string("MCP: ") + ui::tr("Add ground") && tools.has_ground(-1, 0), "its step: " + world.undo().undo_name());
            check(tools.save(error), "saved: " + error);
            answer = call_tool(endpoint, "terrain_remove_tile", R"({"tile_x":0,"tile_z":0})", &failed);
            {
                const auto parsed = core::json5::parse(answer);
                const auto* gone_flag = parsed.ok() ? parsed.value->find("removed") : nullptr;
                const auto* objects = parsed.ok() ? parsed.value->find("objects") : nullptr;
                check(!failed && gone_flag && !gone_flag->boolean && objects && objects->number == 2.0, "terrain_remove_tile refused: " + answer);
            }
            const auto removed_flag = [](const std::string& text) {
                const auto parsed = core::json5::parse(text);
                const auto* flag = parsed.ok() ? parsed.value->find("removed") : nullptr;
                return flag && flag->is_boolean() ? std::optional<bool>(flag->boolean) : std::nullopt;
            };
            answer = call_tool(endpoint, "terrain_remove_tile", R"({"tile_x":-1,"tile_z":0,"check":true})", &failed);
            check(!failed && tools.has_ground(-1, 0) && removed_flag(answer) == false, "check only: " + answer);
            answer = call_tool(endpoint, "terrain_remove_tile", R"({"tile_x":-1,"tile_z":0})", &failed);
            check(!failed && !tools.has_ground(-1, 0) && removed_flag(answer) == true
                      && world.undo().undo_name() == std::string("MCP: ") + ui::tr("Remove a tile"),
                  "terrain_remove_tile: " + answer);

            // MCP: the trash.
            check(tools.save(error), "saved: " + error);
            answer = call_tool(endpoint, "terrain_trash", "{}", &failed);
            // items[0]: the tile -1, 0 (put back below), items[1]: the other
            // (deleted for good). Chosen by the tile, not by the list's
            // order: two tiles removed in the same second are listed by
            // their folders' names.
            std::vector<std::string> items;
            {
                const auto parsed = core::json5::parse(answer);
                const auto* list = parsed.ok() ? parsed.value->find("items") : nullptr;
                std::string west, other;
                if (list && list->is_array())
                    for (const auto& entry : list->items) {
                        const auto* name = entry.find("item");
                        const auto* x = entry.find("tile_x");
                        if (!name || !name->is_string()) continue;
                        (x && x->is_number() && x->number == -1.0 ? west : other) = name->string;
                        items.push_back(name->string);
                    }
                check(!failed && items.size() == 2 && !west.empty() && !other.empty(), "terrain_trash: " + answer);
                if (items.size() == 2 && !west.empty() && !other.empty()) items = {west, other};
            }
            if (items.size() == 2) {
                answer = call_tool(endpoint, "terrain_trash_delete", R"({"item":")" + items[1] + R"("})", &failed);
                check(failed && tools.trash().size() == 2, "delete without confirm: refused: " + answer);
                answer = call_tool(endpoint, "terrain_trash_delete", R"({"item":")" + items[1] + R"(","confirm":true})", &failed);
                check(!failed && tools.trash().size() == 1, "terrain_trash_delete: " + answer);
                answer = call_tool(endpoint, "terrain_trash_restore", R"({"item":")" + items[0] + R"("})", &failed);
                check(!failed && tools.trash().empty() && tools.has_ground(-1, 0), "terrain_trash_restore: " + answer);
            }
        }
        tools.update({.frame = nullptr, .bridge = &bridge, .project = nullptr, .world = &world});
        world.detach();
    }
    ImGui::DestroyContext();
    fs::remove_all(work, ec);
}

} // namespace

int main() {
    brushes();
    same_as_the_game();
    saved_and_read();
    heightmaps();
    msts_map();
    frame_rate();
    msts_neighbours();
    adding_and_removing();
    in_a_project();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "editor terrain: ok\n";
    return 0;
}
