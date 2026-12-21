// The map editor's terrain tools (docs/editor.md 3.3, editor/terrain_edit.hpp,
// editor/src/terrain_tools.hpp): the brushes on tiles made by the test (each
// over a corner four tiles share, their edges kept equal), a stroke's undo
// and redo, the floor moved by a deep stroke, smoothing, flattening, a set
// height, the noise by its seed, a ramp, a painted layer, holes, the dabs'
// spacing, the tiles saved and read back, the editor's heights as the game's
// HeightField has them, the heightmaps (PNG16, RAW16 by byte order, placed by
// the route and by latitude and longitude, the blends, the feather, the
// mask, tiles made and dropped by a preview), MSTS's map both ways, and the
// tools in a project: a stroke and an import as steps of the World's undo
// with an object kept on the ground, the MCP tools.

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
    const auto made = project::create_project(work / "p", "Ground", "Ground_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    write(made->content() / "Ground_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Ground_test ) )\n");
    // Its own ground: tile 0, 0 flat at 100 m.
    {
        auto sources = assets::terrain_tile_sources(assets::flat_terrain_tile(0, 0, 100.0));
        write(made->terrain() / "0_0.terrain.json5", sources.description);
        for (const auto& [file, bytes] : sources.files) write(made->terrain() / file, bytes);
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
        tools.update({.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::terrain});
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
            world.undo().undo();
            check(near(*ground(tools.tiles(), {202.0, 198.0}), 100.0), "the import undone");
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
    in_a_project();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "editor terrain: ok\n";
    return 0;
}
