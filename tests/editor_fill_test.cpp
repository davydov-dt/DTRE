// The map editor's Fill tool (docs/editor.md, stage 8; assets/scatter.hpp,
// editor/src/scatter.hpp, editor/src/fill_tools.hpp): the scattered
// instances' files (a source read and written, the built file, the
// placements), the brush without a window (the same seed the same forest
// whatever the strokes' order, painting over adds nothing, the density and
// the shares, the track's clearance and a platform's, the slope and the
// heights, no ground, the eraser by its mix, tiles' borders), a stroke as
// one step of the World's undo, the instances saved, read back and built
// into the route the game reads, the ground changed under them, the MCP
// tools, and 20 000 trees: how long a stroke, a save, a read and the
// placements take; and its rows of objects: along a line (its corners
// mitred, both sides, the turn), along the track across a joint, through
// MCP, one step of the undo.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/scatter.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/files.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/text.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef near
#undef far
#endif

#include "fill_row.hpp"
#include "fill_tools.hpp"
#include "scatter.hpp"
#include "terrain_tools.hpp"
#include "track_tools.hpp"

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

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

std::optional<std::string> slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

double seconds_since(const std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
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

// A number of an answer's JSON (-1: none).
double number_in(const std::string& answer, const char* key) {
    const auto parsed = core::json5::parse(answer);
    const auto* value = parsed.ok() ? parsed.value->find(key) : nullptr;
    return value && value->is_number() ? value->number : -1.0;
}

// An instance without its number: what a forest is, whatever the order it
// was planted in.
using Tree = std::tuple<std::int32_t, std::int32_t, float, float, float, std::string, std::uint16_t, float>;

std::set<Tree> forest(ScatterField& field) {
    std::set<Tree> out;
    for (const auto& [x, z] : field.tiles())
        if (const auto* tile = field.tile(x, z))
            for (const auto& i : tile->instances) out.emplace(x, z, i.x, i.y, i.z, tile->models[i.model], i.turn, i.size);
    return out;
}

ScatterBrush brush_of(std::vector<ScatterModel> models, const double radius = 40.0, const double density = 4.0) {
    ScatterBrush brush;
    brush.models = std::move(models);
    brush.radius = radius;
    brush.density = density;
    brush.clearings = 0.0;
    brush.track_clearance = 6.0;
    return brush;
}

void files() {
    assets::ScatterTile tile;
    tile.tile_x = -3;
    tile.tile_z = 12;
    tile.models = {"pine.s", "never used.s", "ROUTES/x/Models/rock.glb"};
    tile.instances.push_back({.id = 7, .model = 2, .turn = 359, .x = -1023.99f, .y = 101.25f, .z = 0.5f, .size = 0.8f, .lean_x = 0.125f, .lean_z = -0.25f});
    tile.instances.push_back({.id = 1, .model = 0, .turn = 90, .x = 12.5f, .y = 100.0f, .z = -40.75f});
    tile.instances.push_back({.id = 3, .model = 0, .turn = 0, .x = 0.0f, .y = -2.5f, .z = 1023.0f, .size = 1.25f});
    for (auto& i : tile.instances) assets::round_scatter(i);

    const auto text = assets::scatter_tile_text(tile);
    check(text.find("[1,0,12.5,100,-40.75,90],") != std::string::npos, "a plain instance is a short row: " + text);
    check(text.find("[3,0,0,-2.5,1023,0,1.25],") != std::string::npos, "a size is written when it is not 1");
    check(text.find("[7,1,-1023.99,101.25,0.5,359,0.8,0.125,-0.25],") != std::string::npos, "a lean after the size; the unused model left out");
    check(text.find("never used") == std::string::npos, "a model no instance uses is not written");
    const auto back = assets::parse_scatter_tile(text, "-3_12.scatter.json5");
    check(back.ok() && back.tile_x == -3 && back.tile_z == 12 && back.models.size() == 2 && back.instances.size() == 3, "the source reads back: " + back.error);
    if (back.ok() && back.instances.size() == 3) {
        // By their numbers: 1, 3, 7.
        check(back.instances[0].id == 1 && back.instances[2].id == 7, "written in the order of their numbers");
        auto first = tile.instances[1], last = tile.instances[0];
        last.model = 1;
        check(back.instances[0] == first && back.instances[2] == last, "an instance reads back the same, bit for bit");
        check(back.models[back.instances[2].model] == "ROUTES/x/Models/rock.glb", "its model by the written list");
    }
    check(assets::parse_scatter_tile_name("-3_12.scatter.json5") == std::pair{-3, 12}
              && assets::parse_scatter_tile_name("4_-5.scatter.json5.orc") == std::pair{4, -5} && !assets::parse_scatter_tile_name("4_5.scene.json5")
              && assets::scatter_tile_name(-3, 12) == "-3_12.scatter.json5",
          "a tile's file name both ways");
    check(!assets::parse_scatter_tile_name("05_3.scatter.json5") && !assets::parse_scatter_tile_name("-0_3.scatter.json5"),
          "a name no tile is looked for by is none");
    const auto copied = assets::parse_scatter_tile(text, "4_12.scatter.json5");
    check(!copied.ok() && copied.instances.empty() && copied.error.find("its name says 4, 12") != std::string::npos,
          "a file copied under another tile's name is refused: " + copied.error);

    // What does not read says why.
    check(!assets::parse_scatter_tile("{format: \"other\", version: 1}", "0_0.scatter.json5").ok(), "another format is refused");
    check(!assets::parse_scatter_tile("{format: \"openrts-scatter\", version: 99}", "0_0.scatter.json5").ok(), "another version is refused");
    const auto twice = assets::parse_scatter_tile("{format: \"openrts-scatter\", version: 1, models: [\"a.s\"], instances: [[1,0,0,0,0,0],[1,0,5,0,5,0]]}",
                                                  "0_0.scatter.json5");
    check(!twice.ok() && twice.error.find("two instances") != std::string::npos, "a number twice is refused: " + twice.error);
    const auto no_model = assets::parse_scatter_tile("{format: \"openrts-scatter\", version: 1, models: [\"a.s\"], instances: [[1,3,0,0,0,0]]}",
                                                     "0_0.scatter.json5");
    check(!no_model.ok() && no_model.error.find("line 1") != std::string::npos, "a model not in the list is refused, with its place: " + no_model.error);

    // The built file.
    const auto bytes = assets::write_container(assets::scatter_tile_container(back));
    const auto built = assets::read_built_scatter_tile(bytes);
    check(built.ok() && built.tile_x == -3 && built.tile_z == 12 && built.models == back.models && built.instances == back.instances,
          "the built file holds the same: " + built.error);
    check(!assets::read_built_scatter_tile(bytes.substr(0, bytes.size() / 2)).ok(), "a built file cut short is refused");

    // As the game places them.
    std::vector<formats::WorldObjectPlacement> placed;
    assets::add_scatter_placements(back, placed);
    check(placed.size() == 3, "a placement an instance");
    if (placed.size() == 3) {
        const auto& p = placed[0];
        check(p.kind == formats::WorldObjectKind::static_object && p.uid == assets::scatter_uid_base + 1 && p.shape_file == "pine.s", "a static object of its model");
        check(p.position.tile_x == -3 && p.position.tile_z == 12 && p.position.x == 12.5 && p.position.y == 100.0 && p.position.z == -40.75, "in its tile's metres");
        // Turned 90 degrees about the vertical: (0, sin 45, 0, cos 45), conjugated.
        check(std::abs(p.rotation[1] + std::sqrt(0.5f)) < 1e-5f && std::abs(p.rotation[3] - std::sqrt(0.5f)) < 1e-5f && p.rotation[0] == 0.0f, "turned about the vertical");
        check(placed[1].scale == std::array<float, 3>{1.25f, 1.25f, 1.25f} && p.scale == std::array<float, 3>{1.0f, 1.0f, 1.0f}, "its size its scale");
        // Leaning: its up along the ground's normal.
        const auto& q = placed[2].rotation;
        const glm::vec3 up = glm::quat(q[3], -q[0], -q[1], -q[2]) * glm::vec3(0.0f, 1.0f, 0.0f);
        check(std::abs(up.x - 0.125f) < 1e-4f && std::abs(up.z + 0.25f) < 1e-4f, "a leaning instance's up is the ground's normal");
    }
}

void mask() {
    TrackMask track;
    check(track.empty() && !track.covers({0.0, 0.0}, 100.0), "no track: nothing covered");
    // A track along x at z = 0 from -100 to 100 by 8 m pieces, a platform from 20 to 60.
    for (int x = -100; x < 100; x += 8) track.add({static_cast<double>(x), 0.0}, {static_cast<double>(x + 8), 0.0}, x >= 20 && x < 60);
    check(track.covers({0.0, 5.9}, 6.0) && !track.covers({0.0, 6.1}, 6.0), "within the clearance of the axis");
    check(track.covers({-104.0, 0.0}, 6.0) && !track.covers({-120.0, 0.0}, 6.0), "round its end");
    check(track.covers({40.0, 11.5}, 6.0) && !track.covers({40.0, 12.5}, 6.0), "wider along a platform");
    check(track.covers({40.0, -11.5}, 0.0) && !track.covers({0.0, 1.0}, 0.0), "a platform is kept clear with no clearance at all");
    check(track.covers({0.0, 29.0}, 30.0), "a clearance wider than a square of the mask");
}

// A project with flat ground on tiles (0, 0) and (1, 0), built, and its route's content.
struct Fixture {
    fs::path work;
    std::optional<project::Project> project;
    fs::path out;
    std::shared_ptr<core::Vfs> vfs;
    std::shared_ptr<assets::RouteContent> content;
    std::vector<std::shared_ptr<core::Vfs>> earlier; // kept while a world may still hold their content

    explicit Fixture(const std::string& name) {
        work = fs::temp_directory_path() / ("openrts-editor-fill-test-" + name);
        std::error_code ec;
        fs::remove_all(work, ec);
        std::string error;
        project = project::create_project(work / "p", "Fill", "Fill_test", error);
        check(project.has_value(), "a project is made: " + error);
        if (!project) return;
        write(project->content() / "Fill_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Fill_test ) )\n");
        for (const int x : {0, 1}) {
            auto sources = assets::terrain_tile_sources(assets::flat_terrain_tile(x, 0, 100.0));
            write(project->terrain() / (std::to_string(x) + "_0.terrain.json5"), sources.description);
            for (const auto& [file, bytes] : sources.files) write(project->terrain() / file, bytes);
        }
        out = work / "out" / "Fill_test";
        check(build(), "the project builds");
        open();
    }
    bool build() {
        const auto built = project::build_project(*project, {.output = out, .jobs = 2, .version = "test"});
        if (!built.ok()) std::cerr << "build: " << built.error << "\n";
        for (const auto& s : built.sources)
            if (s.state == project::SourceState::State::failed) std::cerr << "build: " << project::shown_name(s.source) << ": " << s.message << "\n";
        return built.ok();
    }
    // The built route read afresh (a new index of its files).
    void open() {
        content.reset();
        if (vfs) earlier.push_back(vfs);
        vfs = std::make_shared<core::Vfs>();
        vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Fill_test")});
        vfs->build_index();
        content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Fill_test"));
    }
};

// Flat ground at 100 m everywhere.
std::optional<double> flat(const RoutePoint&) {
    return 100.0;
}

std::size_t scattered(const assets::RouteContent& content, const std::int32_t x, const std::int32_t z) {
    std::size_t n = 0;
    if (const auto tile = content.world_tile(x, z))
        for (const auto& p : tile->objects) n += p.uid >= assets::scatter_uid_base ? 1 : 0;
    return n;
}

void brush() {
    Fixture f("brush");
    if (!f.project || !f.content) return;
    std::string error;
    World world;
    check(world.attach(*f.project, f.content, error) && world.active(), "the world attaches: " + error);
    {
        ScatterField field;
        field.set_ground(flat);
        field.keep_mask();
        field.attach(&world, f.content);
        world.set_tile_extras([&](const std::int32_t x, const std::int32_t z, std::vector<formats::WorldObjectPlacement>& out) { field.placements(x, z, out); });

        // A stroke: one step, its instances inside its circles, on the ground.
        const auto pines = brush_of({{"pine.s", 1.0}});
        const std::vector<RoutePoint> path{{-100.0, 0.0}, {100.0, 0.0}};
        const auto steps = world.undo().size();
        const auto first = field.stroke(pines, path, "Scatter brush");
        check(first.error.empty() && first.planted > 300 && first.removed == 0 && first.tiles == 1, "a stroke plants: " + std::to_string(first.planted) + " " + first.error);
        check(world.undo().size() == steps + 1 && world.undo().undo_name() == "Scatter brush", "one step of the undo");
        check(field.count() == first.planted && field.unsaved() == 1, "counted, its tile not saved");
        bool inside = true, seated = true;
        if (const auto* tile = field.tile(0, 0))
            for (const auto& i : tile->instances) {
                const double along = std::clamp(static_cast<double>(i.x), -100.0, 100.0);
                inside = inside && std::hypot(i.x - along, static_cast<double>(i.z)) <= 40.01;
                seated = seated && i.y == 100.0f && i.size >= 0.85f && i.size <= 1.2f && i.turn < 360 && i.lean_x == 0.0f;
            }
        check(inside, "every instance inside the stroke's circles");
        check(seated, "on the ground, its size within the brush's, upright");
        // The game is told of each: a change an instance.
        auto changes = world.take_changes();
        std::size_t added = 0;
        for (const auto& c : changes) added += c.placement && c.uid >= assets::scatter_uid_base && c.tile_x == 0 && c.tile_z == 0 ? 1 : 0;
        check(added == first.planted, "the game is told of every instance: " + std::to_string(added));
        check(scattered(*f.content, 0, 0) == first.planted, "the tile the game reads has them");

        // Painting over it again adds nothing, and no step.
        const auto planted = forest(field);
        const auto again = field.stroke(pines, path, "Scatter brush");
        check(again.planted == 0 && world.undo().size() == steps + 1, "painting over it adds nothing: " + std::to_string(again.planted));
        // The density: 4 on 100 square metres, the rim thinner. The stroke's
        // whole part: 200 x 60 m and two half circles of 30 m.
        std::size_t whole = 0;
        for (const auto& tree : planted) {
            const double x = std::get<2>(tree), z = std::get<4>(tree);
            const double along = std::clamp(x, -100.0, 100.0);
            whole += std::hypot(x - along, z) <= 30.0 ? 1 : 0;
        }
        const double expected = (200.0 * 60.0 + 3.14159265 * 30.0 * 30.0) * 4.0 / 100.0;
        check(std::abs(static_cast<double>(whole) - expected) < expected * 0.08, "the density inside: " + std::to_string(whole) + " of about " + std::to_string(expected));
        // No two nearer than the gap (0.4 of the square's 5 m).
        bool apart = true;
        std::vector<std::pair<double, double>> places;
        for (const auto& tree : planted) places.emplace_back(std::get<2>(tree), std::get<4>(tree));
        std::sort(places.begin(), places.end());
        for (std::size_t a = 0; a < places.size(); ++a)
            for (std::size_t b = a + 1; b < places.size() && places[b].first - places[a].first < 2.0; ++b)
                apart = apart && std::hypot(places[b].first - places[a].first, places[b].second - places[a].second) >= 1.99;
        check(apart, "no two instances nearer than the gap");

        // Undo and redo.
        world.undo().undo();
        check(field.count() == 0 && forest(field).empty(), "undone: none left");
        changes = world.take_changes();
        std::size_t gone = 0;
        for (const auto& c : changes) gone += !c.placement && c.uid >= assets::scatter_uid_base ? 1 : 0;
        check(gone == first.planted && scattered(*f.content, 0, 0) == 0, "the game is told they went");
        world.undo().redo();
        check(forest(field) == planted, "redone: the same forest");
        world.undo().undo();

        // The same seed, the same forest, whatever the strokes.
        const std::vector<RoutePoint> there{{-100.0, 0.0}, {0.0, 0.0}}, back{{100.0, 0.0}, {0.0, 0.0}};
        field.stroke(pines, back, "b");
        field.stroke(pines, there, "a");
        check(forest(field) == planted, "two strokes the other way round plant the same forest");
        world.undo().undo();
        world.undo().undo();
        check(field.count() == 0, "both undone");
        auto other = pines;
        other.seed = 2;
        field.stroke(other, path, "seed 2");
        const auto second = forest(field);
        check(second != planted && !second.empty(), "another seed, another forest");
        world.undo().undo();

        // The mix by its shares; the eraser takes its own models only.
        auto mix = brush_of({{"pine.s", 3.0}, {"birch.s", 1.0}, {"none.s", 0.0}}, 60.0, 4.0);
        const RoutePoint centre{300.0, 300.0};
        const auto mixed = field.stroke(mix, std::span(&centre, 1), "mix");
        std::map<std::string, std::size_t> each;
        for (const auto& tree : forest(field)) ++each[std::get<5>(tree)];
        check(mixed.planted > 300 && each["none.s"] == 0 && each["birch.s"] > 0, "a model with no share is not planted");
        const double ratio = static_cast<double>(each["pine.s"]) / static_cast<double>((std::max)(each["birch.s"], std::size_t{1}));
        check(ratio > 2.0 && ratio < 4.2, "three pines to a birch: " + std::to_string(ratio));
        auto eraser = brush_of({{"BIRCH.S", 1.0}}, 30.0);
        eraser.erase = true;
        const auto before_erase = world.undo().size();
        const auto erased = field.stroke(eraser, std::span(&centre, 1), "Scatter eraser");
        check(erased.removed > 0 && erased.planted == 0 && world.undo().size() == before_erase + 1, "the eraser takes instances away, one step");
        std::size_t birches_inside = 0, pines_inside = 0;
        for (const auto& tree : forest(field)) {
            if (std::hypot(std::get<2>(tree) - 300.0, std::get<4>(tree) - 300.0) > 30.0) continue;
            (std::get<5>(tree) == "birch.s" ? birches_inside : pines_inside) += 1;
        }
        check(birches_inside == 0 && pines_inside > 50, "its own models only (their names' case aside): " + std::to_string(pines_inside));
        world.undo().undo();
        each.clear();
        for (const auto& tree : forest(field)) ++each[std::get<5>(tree)];
        check(each["birch.s"] + each["pine.s"] == mixed.planted, "the erasing undone");
        auto all = eraser;
        all.models.clear();
        all.radius = 100.0;
        field.stroke(all, std::span(&centre, 1), "all");
        check(field.count() == 0, "an eraser with no models takes every model");
        world.undo().undo();
        world.undo().undo();

        // The track: none within the clearance, wider along a platform.
        for (int x = -200; x < 200; x += 8) field.mask().add({static_cast<double>(x), -500.0}, {static_cast<double>(x + 8), -500.0}, x >= 0);
        const RoutePoint by_track{0.0, -500.0};
        field.stroke(brush_of({{"pine.s", 1.0}}, 50.0, 8.0), std::span(&by_track, 1), "track");
        double nearest_plain = 1e9, nearest_platform = 1e9;
        std::size_t by = 0;
        for (const auto& tree : forest(field)) {
            ++by;
            auto& nearest = std::get<2>(tree) < 0.0 ? nearest_plain : nearest_platform;
            nearest = (std::min)(nearest, std::abs(std::get<4>(tree) + 500.0));
        }
        check(by > 100 && nearest_plain >= 6.0 && nearest_plain < 9.0, "none within the clearance of a track: " + std::to_string(nearest_plain));
        check(nearest_platform >= 12.0 && nearest_platform < 15.0, "none beside a platform: " + std::to_string(nearest_platform));
        world.undo().undo();
        field.mask().clear();

        // The ground: steep slopes, the heights, no ground.
        field.set_ground([](const RoutePoint& p) -> std::optional<double> {
            if (p.x > 60.0) return std::nullopt;                // no ground east of 60
            if (p.x > 20.0) return 100.0 + (p.x - 20.0) * 1.0;  // 45 degrees up
            if (p.x < -20.0) return 100.0 + (-20.0 - p.x) * 0.1; // a gentle slope up to the west
            return 100.0;
        });
        auto careful = brush_of({{"stone.s", 1.0}}, 80.0, 6.0);
        careful.max_slope = 20.0;
        careful.lean = true;
        const RoutePoint origin{0.0, 0.0};
        field.stroke(careful, std::span(&origin, 1), "slopes");
        bool none_steep = true, leaning = false, upright = false;
        if (const auto* tile = field.tile(0, 0))
            for (const auto& i : tile->instances) {
                none_steep = none_steep && i.x <= 21.0f;
                if (i.x < -22.0f) leaning = leaning || (std::abs(i.lean_x - 0.1f) < 0.005f && i.lean_z == 0.0f && std::abs(i.y - (100.0f + (-20.0f - i.x) * 0.1f)) < 0.011f);
                if (std::abs(i.x) < 18.0f) upright = upright || (i.lean_x == 0.0f && i.lean_z == 0.0f);
            }
        check(none_steep, "none on ground steeper than the limit, none off the ground");
        check(leaning && upright, "leaning with the slope where it is told to");
        world.undo().undo();
        auto high = brush_of({{"pine.s", 1.0}}, 80.0, 6.0);
        high.limit_heights = true;
        high.height_min = 102.0;
        high.height_max = 104.0;
        field.stroke(high, std::span(&origin, 1), "heights");
        bool between = field.count() > 20;
        if (const auto* tile = field.tile(0, 0))
            for (const auto& i : tile->instances) between = between && i.y >= 102.0f && i.y <= 104.0f;
        check(between, "only between the heights: " + std::to_string(field.count()));
        world.undo().undo();
        field.set_ground(flat);

        // Across a border of tiles: each instance in its own tile's metres.
        const RoutePoint border{1024.0, 0.0};
        const auto across = field.stroke(brush_of({{"pine.s", 1.0}}, 50.0), std::span(&border, 1), "border");
        const auto* west = field.tile(0, 0);
        const auto* east = field.tile(1, 0);
        check(across.tiles == 2 && west && east && !west->instances.empty() && !east->instances.empty(), "a stroke over a border plants both tiles");
        bool own = true;
        if (west && east) {
            for (const auto& i : west->instances) own = own && i.x > 970.0f && i.x <= 1024.0f;
            for (const auto& i : east->instances) own = own && i.x < -970.0f && i.x >= -1024.0f;
        }
        check(own, "each in its own tile's metres");
        world.undo().undo();
        check(field.count() == 0 && field.tiles().empty(), "all undone");

        // The preview: what a press would plant, nothing changed.
        const auto spots = field.preview(pines, {0.0, 0.0});
        const auto press = field.stroke(pines, std::span(&origin, 1), "press");
        check(spots.size() == press.planted && !spots.empty(), "the preview shows what a press plants: " + std::to_string(spots.size()) + " and " + std::to_string(press.planted));
        check(field.preview(pines, {0.0, 0.0}).empty(), "nothing more to plant there");
        const auto few = field.preview(brush_of({{"pine.s", 1.0}}, 400.0, 50.0), {5000.0, 5000.0}, 500);
        check(!few.empty() && few.size() <= 700, "a big circle's preview is a share of it: " + std::to_string(few.size()));
        world.undo().undo();

        // A stroke by hand, cancelled: nothing left, no step.
        const auto before_cancel = world.undo().size();
        check(field.begin(pines), "a stroke begins");
        field.to({0.0, 0.0});
        field.to({30.0, 0.0});
        check(field.stroking() && field.progress().planted > 0 && world.stepping(), "it plants as it goes, the step open");
        check(!field.begin(pines), "no second stroke meanwhile");
        field.cancel();
        check(!field.stroking() && field.count() == 0 && world.undo().size() == before_cancel && !world.stepping() && field.unsaved() == 0,
              "cancelled: nothing planted, no step, nothing to save");
        field.attach(nullptr, nullptr);
    }
    world.set_tile_extras({});
}

void saved_and_built() {
    Fixture f("saved");
    if (!f.project || !f.content) return;
    std::string error;
    ImGui::CreateContext();
    {
        World world;
        check(world.attach(*f.project, f.content, error) && world.active(), "the world attaches: " + error);
        FrameState frame;
        frame.route_content = f.content;
        const Bridge bridge;
        TerrainTools terrain;
        FillTools fill;
        terrain.update({.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::fill,
                        .planted = [&fill](const std::int32_t x, const std::int32_t z) { return fill.field().standing(x, z); }});
        const auto update = [&] {
            fill.update({.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::fill, .terrain = &terrain});
        };
        update();
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        fill.add_tools(endpoint);

        // MCP: a stroke on the project's own ground (the editor's tiles).
        bool failed = false;
        auto answer = call_tool(endpoint, "scatter_stroke",
                                R"({"points":[{"tile_x":0,"tile_z":0,"x":-50,"z":10},{"tile_x":0,"tile_z":0,"x":50,"z":10}],)"
                                R"("models":[{"model":"pine.s","share":2},{"model":"birch.s","share":1}],"radius":30,"density":5,"seed":7,"clearings":0})",
                                &failed);
        check(!failed && number_in(answer, "planted") > 0.0, "scatter_stroke plants: " + answer);
        check(world.undo().undo_name() == std::string("MCP: ") + ui::tr("Scatter brush"), "its step is MCP's: " + world.undo().undo_name());
        const auto planted = fill.field().count();
        check(planted > 200, "on the editor's ground: " + std::to_string(planted));
        bool on_ground = true;
        if (const auto* tile = fill.field().tile(0, 0))
            for (const auto& i : tile->instances) on_ground = on_ground && std::abs(i.y - 100.0f) < 0.011f;
        check(on_ground, "at the ground's height");
        answer = call_tool(endpoint, "scatter_state", R"({"tile_x":0,"tile_z":0})", &failed);
        check(!failed && number_in(answer, "count") == static_cast<double>(planted) && answer.find("pine.s") != std::string::npos
                  && number_in(answer, "unsaved") == 1.0,
              "scatter_state tells of it: " + answer);
        call_tool(endpoint, "scatter_stroke", R"({"points":[{"tile_x":0,"tile_z":0,"x":0,"z":0}],"models":[]})", &failed);
        check(failed, "an empty mix is refused");
        call_tool(endpoint, "scatter_stroke", R"({"points":[]})", &failed);
        check(failed, "no points are refused");
        // Numbers that are none, a place off the map, a path across it.
        const auto here = fill.field().count();
        for (const char* bad : {R"({"points":[{"tile_x":0,"tile_z":0,"x":NaN,"z":0}],"models":["pine.s"]})",
                                R"({"points":[{"tile_x":0,"tile_z":0,"x":0,"z":0}],"models":["pine.s"],"radius":Infinity})",
                                R"({"points":[{"tile_x":-2147483648,"tile_z":0,"x":0,"z":0}],"models":["pine.s"]})",
                                R"({"points":[{"tile_x":0,"tile_z":0,"x":0,"z":0},{"tile_x":5000,"tile_z":0,"x":0,"z":0}],"models":["pine.s"]})"}) {
            answer = call_tool(endpoint, "scatter_stroke", bad, &failed);
            check(failed && fill.field().count() == here && !world.stepping(), std::string("refused: ") + bad + ": " + answer);
        }
        // What a tool throws is its answer.
        endpoint.add_tool({.name = "test_throws", .title = "", .description = "", .input_schema = mcp::object_schema({}), .changes = false,
                           .call = [](const core::json5::Value&, const mcp::Reply&) { throw std::runtime_error("no room"); }});
        answer = call_tool(endpoint, "test_throws", "{}", &failed);
        check(failed && answer.find("no room") != std::string::npos, "an exception is an answer: " + answer);
        // One that throws with something begun: that is cancelled, no step of it;
        // what was begun before it stays.
        endpoint.set_guard([&] { return cancel_what_begins(world, terrain, fill); });
        const auto throws_in = [&](const std::string& name, const std::function<void()>& begins) {
            endpoint.add_tool({.name = name, .title = "", .description = "", .input_schema = mcp::object_schema({}), .changes = true,
                               .call = [begins](const core::json5::Value&, const mcp::Reply&) {
                                   begins();
                                   throw std::runtime_error("no room");
                               }});
        };
        const auto pines_here = brush_of({{"pine.s", 1.0}}, 20.0);
        const auto trees = forest(fill.field());
        const auto steps_before = world.undo().size();
        const auto ground_before = terrain.tiles().loaded(0, 0)->heights;
        BrushSettings mound;
        mound.radius = 30.0;
        throws_in("test_throws_planting", [&] {
            check(fill.field().begin(pines_here), "a stroke begins");
            fill.field().to({-300.0, 300.0});
            check(fill.field().count() > here, "and plants");
        });
        throws_in("test_throws_ground", [&] {
            check(terrain.press(mound, {300.0, 300.0}), "a stroke of the ground begins");
            terrain.drag({330.0, 300.0}, 0.2);
        });
        throws_in("test_throws_step", [&] {
            world.set_step_prefix("MCP: ");
            world.add_to_step({}, {}, 0);
        });
        const auto free = [&] { return !world.stepping() && !fill.field().stroking() && !terrain.stroking() && world.undo().size() == steps_before; };
        for (const char* tool : {"test_throws_planting", "test_throws_ground", "test_throws_step"}) {
            answer = call_tool(endpoint, tool, "{}", &failed);
            check(failed && answer.find("no room") != std::string::npos && free(), std::string(tool) + ": what it began is cancelled: " + answer);
        }
        check(forest(fill.field()) == trees, "the trees as they were");
        check(terrain.tiles().loaded(0, 0) && terrain.tiles().loaded(0, 0)->heights == ground_before, "the ground too");
        check(fill.field().begin(pines_here), "the person's stroke");
        fill.field().to({-300.0, 300.0});
        call_tool(endpoint, "test_throws", "{}", &failed);
        check(failed && fill.field().stroking() && world.stepping() && fill.field().count() > here, "stays when a tool throws");
        fill.field().cancel();
        check(free() && forest(fill.field()) == trees, "till it is cancelled");
        // The next step is nobody's but its own.
        check(fill.field().stroke(pines_here, std::vector<RoutePoint>{{-300.0, 300.0}}, "mine").planted > 0 && world.undo().undo_name() == "mine", "its name: " + world.undo().undo_name());
        world.undo().undo();
        // A tile with trees keeps its ground.
        check(fill.field().standing(0, 0) == here && fill.field().standing(9, 9) == 0, "standing on 0, 0");
        const auto contents = terrain.tile_contents(0, 0);
        check(contents.planted == here && contents.objects == 0 && !TerrainTools::why_kept(0, 0, contents).empty() && !terrain.remove_tile(0, 0).error.empty()
                  && terrain.has_ground(0, 0),
              "its ground is not taken from under them: " + TerrainTools::why_kept(0, 0, contents));
        // Off the ground (no tile there): nothing, no step.
        const auto steps = world.undo().size();
        answer = call_tool(endpoint, "scatter_stroke", R"({"points":[{"tile_x":40,"tile_z":40,"x":0,"z":0}],"models":["pine.s"]})", &failed);
        check(!failed && number_in(answer, "planted") == 0.0 && world.undo().size() == steps, "off the ground nothing is planted: " + answer);

        // The ground raised under them (the Ground tool's stroke): they follow, and back with its undo.
        BrushSettings raise;
        raise.kind = BrushKind::set_height;
        raise.height = 103.0;
        raise.radius = 40.0;
        raise.strength = 1.0;
        raise.hardness = 1.0;
        const RoutePoint hill{0.0, 10.0};
        const auto raised = terrain.stroke(raise, std::span(&hill, 1), true, "Raise");
        check(raised.changed, "the ground raised");
        {
            const auto updates = terrain.take_updates();
            fill.ground_changed(updates);
        }
        bool followed = true, some_up = false;
        if (const auto* tile = fill.field().tile(0, 0))
            for (const auto& i : tile->instances) {
                const auto height = terrain.tiles().height({static_cast<double>(i.x), static_cast<double>(i.z)});
                followed = followed && height && std::abs(i.y - *height) < 0.0061;
                some_up = some_up || i.y > 102.5f;
            }
        check(followed && some_up, "the instances follow the ground");
        world.undo().undo();
        {
            const auto updates = terrain.take_updates();
            fill.ground_changed(updates);
        }
        bool back_down = true;
        if (const auto* tile = fill.field().tile(0, 0))
            for (const auto& i : tile->instances) back_down = back_down && std::abs(i.y - 100.0f) < 0.011f;
        check(back_down, "and come back with the ground's undo");
        (void)world.take_changes();

        // Saved: the source in the project's Scatter folder, read back the same.
        const auto before = forest(fill.field());
        check(fill.unsaved() == 1 && fill.save(error) && fill.unsaved() == 0, "saved: " + error);
        const auto source = f.project->scatter() / "0_0.scatter.json5";
        const auto text = slurp(source);
        check(text.has_value(), "the tile's source is in the project's Scatter folder");
        if (text) {
            const auto read = assets::parse_scatter_tile(*text, "0_0.scatter.json5");
            check(read.ok() && read.instances.size() == planted && read.models.size() == 2, "it reads: " + read.error);
            // A row an instance: small beside a scene's object.
            check(text->size() < planted * 48 + 400, "a short row an instance: " + std::to_string(text->size() / (std::max)(planted, std::size_t{1})) + " bytes each");
        }
        {
            ScatterField again;
            again.set_ground(flat);
            World other;
            check(other.attach(*f.project, f.content, error), "a second world: " + error);
            again.attach(&other, f.content);
            check(again.count() == planted, "the sources' rows counted without reading them: " + std::to_string(again.count()));
            check(forest(again) == before, "read back: the same forest");
            again.attach(nullptr, nullptr);
        }

        // Built: the route the game reads has them, as the editor shows them.
        check(f.build(), "the project builds with what was planted");
        check(fs::exists(f.out / "Scatter" / "0_0.scatter.json5.orc"), "the built tile is in the route's Scatter folder");
        std::vector<formats::WorldObjectPlacement> shown;
        fill.field().placements(0, 0, shown);
        f.open();
        const auto tile = f.content->world_tile(0, 0);
        check(tile != nullptr, "the built route has the tile (nothing else is in it)");
        if (tile) {
            std::map<std::uint32_t, const formats::WorldObjectPlacement*> built;
            for (const auto& p : tile->objects)
                if (p.uid >= assets::scatter_uid_base) built[p.uid] = &p;
            bool same = built.size() == shown.size();
            for (const auto& p : shown) {
                const auto it = built.find(p.uid);
                same = same && it != built.end() && assets::same_placement(*it->second, p);
            }
            check(same && !shown.empty(), "the built route places them as the editor shows them: " + std::to_string(built.size()) + " and " + std::to_string(shown.size()));
        }
        check(f.content->world_tiles().contains({0, 0}), "the tile is listed");

        // The editor on the route built: nothing to tell the game, the tile as it is.
        (void)world.take_changes();
        frame.route_content = f.content;
        check(world.attach(*f.project, f.content, error), "the world on the route built again: " + error);
        terrain.update({.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::fill});
        update();
        std::size_t told = 0;
        for (const auto& c : world.take_changes()) told += c.uid >= assets::scatter_uid_base ? 1 : 0;
        check(told == 0 && forest(fill.field()) == before, "the built route shows what the editor has: nothing to tell it");

        // Everything erased and saved: no source, and the build drops its tile.
        answer = call_tool(endpoint, "scatter_stroke", R"({"points":[{"tile_x":0,"tile_z":0,"x":0,"z":10}],"erase":true,"models":[],"radius":200})", &failed);
        check(!failed && fill.field().count() == 0, "everything erased: " + answer);
        check(fill.save(error) && !fs::exists(source), "an emptied tile's source is deleted: " + error);
        check(f.build() && !fs::exists(f.out / "Scatter" / "0_0.scatter.json5.orc"), "the build drops its tile");
        fill.update({.frame = &frame, .bridge = &bridge, .project = nullptr, .world = &world, .tab = Tab::edit, .tool = Tool::fill, .terrain = &terrain});
        world.set_tile_extras({});
    }
    ImGui::DestroyContext();
}

// A row along a line: no world needed.
void row_lines() {
    constexpr double pi = 3.14159265358979323846;
    RowSettings row;
    row.along = RowAlong::line;
    row.step = 10.0;
    row.offset_line = 0.0;
    row.side = RowSide::right;
    // 100 m north, rising 2 m.
    const std::vector<glm::dvec3> north{{0.0, 50.0, 0.0}, {0.0, 52.0, 100.0}};
    auto plan = row_along_line(north, row, {});
    check(plan.error.empty() && plan.spots.size() == 11 && std::abs(plan.length - 100.0) < 1e-9, "a row every 10 m of 100: " + std::to_string(plan.spots.size()));
    if (plan.spots.size() == 11) {
        check(std::abs(plan.spots[0].at.z) < 1e-9 && std::abs(plan.spots[10].at.z - 100.0) < 1e-6 && std::abs(plan.spots[4].at.z - 40.0) < 1e-9, "from its start to its end");
        check(plan.spots[0].y == 50.0 && std::abs(plan.spots[5].y - 51.0) < 1e-9 && std::abs(plan.spots[10].y - 52.0) < 1e-6, "between the points' heights with no ground");
        check(std::abs(plan.spots[3].yaw) < 1e-9, "looking along the run: north");
    }
    const RowGround flat7 = [](const RoutePoint&) { return std::optional<double>(7.0); };
    plan = row_along_line(north, row, flat7);
    check(!plan.spots.empty() && std::all_of(plan.spots.begin(), plan.spots.end(), [](const RowSpot& s) { return s.y == 7.0; }), "on the ground where there is some");
    // Aside: the right of a run north is the east; the left's turned round.
    row.offset_line = 4.0;
    row.side = RowSide::both;
    plan = row_along_line(north, row, flat7);
    check(plan.spots.size() == 22, "both sides: " + std::to_string(plan.spots.size()));
    if (plan.spots.size() == 22) {
        bool right = true, left = true;
        for (std::size_t i = 0; i < 11; ++i) right = right && std::abs(plan.spots[i].at.x - 4.0) < 1e-9 && std::abs(plan.spots[i].yaw) < 1e-9;
        for (std::size_t i = 11; i < 22; ++i) left = left && std::abs(plan.spots[i].at.x + 4.0) < 1e-9 && std::abs(std::abs(plan.spots[i].yaw) - pi) < 1e-9;
        check(right, "the right side east of a run north, looking along it");
        check(left, "the left side west of it, turned round");
    }
    // A corner: the row aside keeps its distance from both legs.
    const std::vector<glm::dvec3> corner{{0.0, 0.0, 0.0}, {0.0, 0.0, 100.0}, {100.0, 0.0, 100.0}};
    row.side = RowSide::right;
    plan = row_along_line(corner, row, {});
    // Inside the turn: 96 m and 96 m.
    check(plan.spots.size() == 20 && std::abs(plan.length - 200.0) < 1e-9, "inside a corner the row is shorter: " + std::to_string(plan.spots.size()));
    bool apart = true;
    for (const auto& spot : plan.spots) {
        const double to_first = spot.at.z <= 100.0 ? std::abs(spot.at.x) : std::hypot(spot.at.x, spot.at.z - 100.0);
        const double to_second = spot.at.x >= 0.0 ? std::abs(spot.at.z - 100.0) : std::hypot(spot.at.x, spot.at.z - 100.0);
        apart = apart && std::abs((std::min)(to_first, to_second) - 4.0) < 1e-6;
    }
    check(apart, "4 m from the line all along, round the corner too");
    row.side = RowSide::left;
    plan = row_along_line(corner, row, {});
    check(plan.spots.size() == 21, "outside the corner it is longer: " + std::to_string(plan.spots.size()));
    // All one way.
    row.follow = false;
    row.turn = 90.0;
    plan = row_along_line(corner, row, {});
    check(!plan.spots.empty() && std::all_of(plan.spots.begin(), plan.spots.end(), [&](const RowSpot& s) { return std::abs(s.yaw - pi / 2.0) < 1e-9; }),
          "without the turn along the run all look one way");
    // Not more than its most; one point is no line.
    row.step = 0.25;
    const std::vector<glm::dvec3> far{{0.0, 0.0, 0.0}, {0.0, 0.0, 2000.0}};
    plan = row_along_line(far, row, {});
    check(plan.full && plan.spots.size() == row_most_objects, "a row stops at its most");
    check(!row_along_line(std::span(far.data(), 1), row, {}).error.empty(), "one point is no line");
}

// Rows in the world: along the track across a joint, along a line, by MCP.
void rows_in_world() {
    constexpr double pi = 3.14159265358979323846;
    Fixture f("rows");
    if (!f.project || !f.content) return;
    std::string error;
    ImGui::CreateContext();
    {
        World world;
        check(world.attach(*f.project, f.content, error) && world.active(), "the world attaches: " + error);
        FrameState frame;
        frame.route_content = f.content;
        const Bridge bridge;
        TerrainTools terrain;
        terrain.update({.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::fill});
        TrackTools rails;
        rails.update({.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::track});
        // A track north along x = 100 from z = -200 to 200, then on from its
        // end: straight on to a corner at z = 600 and round to the north-east.
        const auto first = rails.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{100.0, 100.0, -200.0}, {100.0, 100.0, 200.0}}, std::nullopt, "Draw");
        check(first.object.has_value(), "a straight drawn: " + first.error);
        std::optional<track::MagnetTarget> end;
        for (const auto& target : rails.free_targets())
            if (glm::length(target.connector.position - glm::dvec3(100.0, 100.0, 200.0)) < 0.01) end = target;
        check(end.has_value(), "its north end is free");
        const auto second = rails.draw_alignment(end, std::vector<glm::dvec3>{{100.0, 100.0, 600.0}, {300.0, 100.0, 800.0}}, std::nullopt, "Draw on");
        check(second.object && second.joints == 1, "the track goes on from it, joined: " + second.error);
        const auto steps = world.undo().size();

        FillTools fill;
        fill.update({.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::fill, .terrain = &terrain});
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        fill.add_tools(endpoint);

        // The track's run from a place on the first piece: both ways, over the joint.
        const auto* track_scene = world.scene(SceneKey::track_scene());
        check(track_scene != nullptr, "the track scene");
        if (track_scene && first.object) {
            const auto run = track_run(*track_scene, world.track_pieces(), {first.object->id, 0, 50.0});
            check(!run.empty() && std::abs(run.first() + 50.0) < 1.01 && run.last() > 600.0, "the run: 50 m back to the track's end, on over the joint: "
                                                                                                    + std::to_string(run.first()) + " " + std::to_string(run.last()));
            const auto at = run.at(450.0); // 100 m past the joint
            check(std::abs(at.position.x - 100.0) < 0.01 && std::abs(at.position.z - 300.0) < 0.05 && std::abs(at.heading) < 1e-3, "450 m on: across the joint, still north");
            const auto back = run.at(-30.0);
            check(std::abs(back.position.z + 180.0) < 0.02 && std::abs(back.heading) < 1e-3, "30 m back, heading the way the metres grow");
            const auto near = run.nearest({103.0, 120.5});
            check(near && std::abs(near->first - 270.5) < 0.05 && std::abs(near->second - 3.0) < 0.01, "the run's place nearest a point");
        }

        // What it would place: nothing changes, the row waits in the picture.
        bool failed = false;
        const std::string along_track = R"("along":"track","points":[{"tile_x":0,"tile_z":0,"x":101,"z":-150},{"tile_x":0,"tile_z":0,"x":99,"z":350}],)"
                                        R"("model":"pole.s","step":50,"offset":3.5,"side":"both")";
        auto answer = call_tool(endpoint, "row_place", "{" + along_track + R"(,"preview":true})", &failed);
        check(!failed && number_in(answer, "would_place") == 22.0 && std::abs(number_in(answer, "length") - 500.0) < 0.5, "a row's preview: " + answer);
        check(world.undo().size() == steps && !world.stepping(), "a preview places nothing");
        check(fill.row().model == "pole.s" && fill.row().step == 50.0 && fill.row().side == RowSide::both, "the Fill window has its settings");

        // Placed: 11 places 50 m apart, both sides, one step, chosen.
        answer = call_tool(endpoint, "row_place", "{" + along_track + "}", &failed);
        check(!failed && number_in(answer, "placed") == 22.0, "a row along the track: " + answer);
        check(world.undo().size() == steps + 1 && world.undo().undo_name() == std::string("MCP: ") + ui::tr("Row of objects"), "one step: " + world.undo().undo_name());
        check(world.choice().size() == 22, "the row's objects are chosen: " + std::to_string(world.choice().size()));
        std::size_t right = 0, left = 0;
        bool standing = true;
        for (const auto& key : world.choice()) {
            const auto* object = world.find(key);
            const auto* model = object ? object->get<scene::Model>() : nullptr;
            if (!object || !model || model->file.path != "pole.s" || key.scene != SceneKey::tile(0, 0)) {
                standing = false;
                continue;
            }
            const auto& t = object->transform();
            const auto ahead = t.rotation * glm::vec3(0.0f, 0.0f, 1.0f);
            const double yaw = std::atan2(ahead.x, ahead.z);
            // On the ground (100 m), every 50 m from z = -150, 3.5 m aside.
            const double along = (t.position.z + 150.0) / 50.0;
            standing = standing && std::abs(t.position.y - 100.0) < 0.01 && std::abs(along - std::round(along)) < 0.01 && t.position.z > -150.5 && t.position.z < 350.5;
            if (std::abs(t.position.x - 103.5) < 0.01 && std::abs(yaw) < 1e-3) ++right;
            if (std::abs(t.position.x - 96.5) < 0.01 && std::abs(std::abs(yaw) - pi) < 1e-3) ++left;
        }
        check(standing, "each of its model, on the ground, a step apart");
        check(right == 11 && left == 11, "east of the track looking north, west of it turned round: " + std::to_string(right) + " and " + std::to_string(left));
        world.undo().undo();
        std::size_t poles = 0;
        if (auto* tile = world.scene(SceneKey::tile(0, 0)))
            for (const auto* object : tile->ordered()) poles += object->get<scene::Model>() ? 1 : 0;
        check(poles == 0, "undone: none left");
        world.undo().redo();
        poles = 0;
        if (auto* tile = world.scene(SceneKey::tile(0, 0)))
            for (const auto* object : tile->ordered()) poles += object->get<scene::Model>() ? 1 : 0;
        check(poles == 22, "redone: all back");

        // Round the curve: aside of the track all the way.
        answer = call_tool(endpoint, "row_place",
                           R"({"along":"track","points":[{"tile_x":0,"tile_z":0,"x":100,"z":450},{"tile_x":0,"tile_z":0,"x":300,"z":800}],"model":"mast.s","step":20,"offset":5,"side":"right"})",
                           &failed);
        check(!failed && number_in(answer, "placed") > 10.0, "a row round the curve: " + answer);
        if (track_scene) {
            const auto index = track::index_track_paths(*track_scene, world.track_pieces());
            bool aside = true;
            for (const auto& key : world.choice()) {
                const auto* object = world.find(key);
                if (!object) continue;
                const auto place = track::nearest_track_place(index, object->transform().position, 30.0);
                aside = aside && place && std::abs(place->aside - 5.0) < 0.05;
            }
            check(aside, "5 m from the track's axis all along the curve");
        }

        // Along a line, on the ground.
        answer = call_tool(endpoint, "row_place",
                           R"({"along":"line","points":[{"tile_x":0,"tile_z":0,"x":-300,"z":-300},{"tile_x":0,"tile_z":0,"x":-300,"z":-200},{"tile_x":0,"tile_z":0,"x":-200,"z":-200}],)"
                           R"("model":"fence.s","step":4,"offset":0,"side":"right"})",
                           &failed);
        check(!failed && number_in(answer, "placed") == 51.0 && std::abs(number_in(answer, "length") - 200.0) < 1e-6, "a row along a line: " + answer);
        bool on_ground = true;
        for (const auto& key : world.choice())
            if (const auto* object = world.find(key)) on_ground = on_ground && std::abs(object->transform().position.y - 100.0) < 0.01;
        check(on_ground, "on the ground");

        // What cannot be: said.
        call_tool(endpoint, "row_place", R"({"along":"track","points":[{"tile_x":0,"tile_z":0,"x":-500,"z":0},{"tile_x":0,"tile_z":0,"x":-500,"z":100}],"model":"pole.s"})", &failed);
        check(failed, "no track near the first place: refused");
        call_tool(endpoint, "row_place", R"({"along":"track","points":[{"tile_x":0,"tile_z":0,"x":100,"z":0},{"tile_x":0,"tile_z":0,"x":-400,"z":100}],"model":"pole.s"})", &failed);
        check(failed, "the second place off the track: refused");
        call_tool(endpoint, "row_place", R"({"along":"line","points":[{"tile_x":0,"tile_z":0,"x":0,"z":0}],"model":"pole.s"})", &failed);
        check(failed, "one point: refused");
        call_tool(endpoint, "row_place", R"({"along":"line","points":[{"tile_x":0,"tile_z":0,"x":0,"z":0},{"tile_x":0,"tile_z":0,"x":0,"z":50}],"model":""})", &failed);
        check(failed, "no model: refused");
        fill.update({.frame = &frame, .bridge = &bridge, .project = nullptr, .world = &world, .tab = Tab::edit, .tool = Tool::fill, .terrain = &terrain});
        world.set_tile_extras({});
    }
    ImGui::DestroyContext();
}

// 20 000 trees: what they cost.
void many() {
    Fixture f("many");
    if (!f.project || !f.content) return;
    std::string error;
    World world;
    check(world.attach(*f.project, f.content, error), "the world attaches: " + error);
    {
        ScatterField field;
        field.set_ground(flat);
        field.keep_mask();
        field.attach(&world, f.content);
        world.set_tile_extras([&](const std::int32_t x, const std::int32_t z, std::vector<formats::WorldObjectPlacement>& out) { field.placements(x, z, out); });
        // A forest of 6.5 on 100 square metres, 880 x 560 m of tile (0, 0).
        auto brush = brush_of({{"pine.s", 2.0}, {"birch.s", 1.0}, {"fir.s", 1.0}}, 280.0, 6.5);
        const std::vector<RoutePoint> path{{-160.0, 0.0}, {160.0, 0.0}};
        auto start = std::chrono::steady_clock::now();
        const auto result = field.stroke(brush, path, "Forest");
        const double stroke_s = seconds_since(start);
        check(result.planted >= 20000 && result.planted < 30000, "a forest of over 20 000: " + std::to_string(result.planted));
        start = std::chrono::steady_clock::now();
        const auto changes = world.take_changes();
        const double flush_s = seconds_since(start);
        check(changes.size() == result.planted, "a change an instance");
        start = std::chrono::steady_clock::now();
        world.undo().undo();
        const double undo_s = seconds_since(start);
        check(field.count() == 0, "undone");
        start = std::chrono::steady_clock::now();
        world.undo().redo();
        const double redo_s = seconds_since(start);
        (void)world.take_changes();
        start = std::chrono::steady_clock::now();
        check(field.save(error), "saved: " + error);
        const double save_s = seconds_since(start);
        const auto source = f.project->scatter() / "0_0.scatter.json5";
        const auto bytes = fs::file_size(source);
        start = std::chrono::steady_clock::now();
        ScatterField again;
        World other;
        check(other.attach(*f.project, f.content, error), "a second world: " + error);
        again.attach(&other, f.content);
        const auto* read = again.tile(0, 0);
        const double read_s = seconds_since(start);
        check(read && read->instances.size() == result.planted, "read back");
        start = std::chrono::steady_clock::now();
        check(f.build(), "built");
        const double build_s = seconds_since(start);
        const auto built_bytes = fs::file_size(f.out / "Scatter" / "0_0.scatter.json5.orc");
        f.open();
        start = std::chrono::steady_clock::now();
        const auto tile = f.content->world_tile(0, 0);
        const double tile_s = seconds_since(start);
        check(tile && tile->objects.size() == result.planted, "the built tile has them");
        std::cout << "editor fill: " << result.planted << " trees: stroke " << stroke_s * 1000.0 << " ms, to the game " << flush_s * 1000.0 << " ms, undo "
                  << undo_s * 1000.0 << " ms, redo " << redo_s * 1000.0 << " ms, save " << save_s * 1000.0 << " ms (" << bytes / 1024 << " KiB, "
                  << bytes / result.planted << " bytes each), read " << read_s * 1000.0 << " ms, build " << build_s * 1000.0 << " ms (" << built_bytes / 1024
                  << " KiB), the game's tile " << tile_s * 1000.0 << " ms\n";
        // Not to hang the editor: generous limits for a loaded machine.
        check(stroke_s < 5.0 && undo_s < 5.0 && save_s < 5.0 && read_s < 5.0, "20 000 trees within seconds");
        again.attach(nullptr, nullptr);
        // A slip of the density: a stroke stops at its most.
        const RoutePoint far{4096.0, 0.0};
        start = std::chrono::steady_clock::now();
        const auto capped = field.stroke(brush_of({{"grass.s", 1.0}}, 500.0, 60.0), std::span(&far, 1), "Too many");
        const double capped_s = seconds_since(start);
        check(capped.full && capped.planted == scatter_most_stroke, "a stroke stops at its most: " + std::to_string(capped.planted));
        (void)world.take_changes();
        start = std::chrono::steady_clock::now();
        world.undo().undo();
        (void)world.take_changes();
        std::cout << "editor fill: " << capped.planted << " at once: stroke " << capped_s * 1000.0 << " ms, undo " << seconds_since(start) * 1000.0 << " ms\n";
        field.attach(nullptr, nullptr);
    }
    world.set_tile_extras({});
}

} // namespace

// Leaning at a cliff: every tile written reads again.
void cliffs() {
    std::size_t refused = 0;
    for (const double drop : {5.0, 40.0, 80.0, 1000.0})
        for (int degree = 0; degree < 360; ++degree) {
            const double gx = drop * std::cos(degree * 0.0174532925), gz = drop * std::sin(degree * 0.0174532925), length = std::sqrt(gx * gx + 1.0 + gz * gz);
            assets::ScatterTile tile;
            tile.models = {"pine.s"};
            assets::ScatterInstance instance;
            instance.id = 1;
            instance.lean_x = static_cast<float>(-gx / length);
            instance.lean_z = static_cast<float>(-gz / length);
            assets::round_scatter(instance);
            tile.instances = {instance};
            const auto read = assets::parse_scatter_tile(assets::scatter_tile_text(tile), "0_0.scatter.json5");
            if (!read.ok() || read.instances.size() != 1 || read.instances[0].lean_x != instance.lean_x || read.instances[0].lean_z != instance.lean_z) ++refused;
        }
    check(refused == 0, "leaning at a cliff, written and read again: " + std::to_string(refused) + " refused");
}

// Ctrl+S while the button is held, then Esc: what the file then holds is not
// what the memory does, so the tile is still to be saved.
void saved_in_a_stroke() {
    Fixture f("mid-stroke");
    if (!f.project || !f.content) return;
    std::string error;
    World world;
    check(world.attach(*f.project, f.content, error), "the world attaches: " + error);
    ScatterField field;
    field.set_ground(flat);
    field.keep_mask();
    field.attach(&world, f.content);
    const auto file = f.project->scatter() / "0_0.scatter.json5";
    const auto in_file = [&] {
        const auto read = project::read_file_text(file);
        return read.text ? assets::parse_scatter_tile(*read.text, "0_0.scatter.json5").instances.size() : std::size_t{0};
    };
    const auto pines = brush_of({{"pine.s", 1.0}});
    const std::vector<RoutePoint> path{{-100.0, 0.0}, {100.0, 0.0}};
    const auto planted = field.stroke(pines, path, "Scatter brush").planted;
    check(planted > 300 && field.unsaved() == 1, "planted, not saved yet");
    // An eraser's stroke saved half done.
    auto eraser = pines;
    eraser.erase = true;
    check(field.begin(eraser), "the eraser begins");
    field.to({0.0, 0.0});
    check(field.save(error) && in_file() < planted, "saved while it goes on");
    field.cancel();
    check(field.count() == planted && field.unsaved() == 1, "cancelled: all there again, and to be saved: " + std::to_string(field.unsaved()));
    check(field.save(error) && in_file() == planted && field.unsaved() == 0, "saved whole: " + std::to_string(in_file()) + " of " + std::to_string(planted));
    // A planting stroke in a saved tile: its half in the file goes too.
    check(field.begin(brush_of({{"birch.s", 1.0}}, 60.0, 8.0)), "a stroke begins");
    field.to({200.0, 200.0});
    const auto more = field.progress().planted;
    check(more > 0 && field.save(error), "saved while it goes on");
    field.cancel();
    check(field.save(error) && in_file() == planted && field.count() == planted, "cancelled and saved: the file as before: " + std::to_string(in_file()));
    // With no save meanwhile a cancelled stroke leaves nothing to save.
    check(field.begin(eraser), "the eraser begins again");
    field.to({0.0, 0.0});
    field.cancel();
    check(field.unsaved() == 0, "cancelled with no save: nothing to save");
    // A stroke undone holds what the file holds: nothing to save; past a
    // save there is.
    check(field.stroke(eraser, path, "Eraser").removed > 0 && field.unsaved() == 1, "a stroke: a tile unsaved");
    world.undo().undo();
    check(field.unsaved() == 0, "undone: nothing to save");
    world.undo().redo();
    check(field.unsaved() == 1, "done again: unsaved");
    check(field.save(error) && field.unsaved() == 0, "saved");
    world.undo().undo();
    check(field.unsaved() == 1, "undone past the save: unsaved");
    check(field.save(error) && in_file() == planted, "saved as it was: " + std::to_string(in_file()));
    // Cleared under a road in a tile an autosave's copy has already: another
    // version of it, so the next copy takes it.
    const auto version = [&] {
        std::vector<openrts::editor::UnsavedPart> parts;
        field.unsaved_parts(parts);
        return parts.size() == 1 ? parts.front().version : std::uint64_t{0};
    };
    const std::vector<RoutePoint> west{{-100.0, 0.0}, {-90.0, 0.0}}, road{{95.0, 0.0}, {100.0, 0.0}};
    check(field.stroke(eraser, west, "Eraser").removed > 0, "a stroke at one end");
    const auto copied = version();
    const auto before_road = field.count();
    const auto cleared = field.clear_along(road, 8.0);
    check(copied != 0 && cleared > 0 && version() != 0 && version() != copied, "cleared under a road: another version, " + std::to_string(cleared) + " taken");
    check(world.commit("Road") && world.undo().undo() && field.count() == before_road, "undone: all there again");
    field.attach(nullptr, nullptr);
}

#ifdef _WIN32
// A file held by another program: never taken for a missing one, so never
// written over with what is made in its place.
void held_files() {
    Fixture f("held");
    if (!f.project || !f.content) return;
    std::string error;
    const auto scatter = f.project->scatter() / "0_0.scatter.json5";
    const auto scene_file = f.project->scenes() / "tiles" / assets::tile_scene_name(0, 0);
    ObjectKey made;
    {
        World world;
        check(world.attach(*f.project, f.content, error), "the world attaches: " + error);
        ScatterField field;
        field.set_ground(flat);
        field.keep_mask();
        field.attach(&world, f.content);
        const RoutePoint here{0.0, 0.0};
        check(field.stroke(brush_of({{"pine.s", 1.0}}), std::span(&here, 1), "Scatter brush").planted > 50 && field.save(error), "a tile planted and saved");
        if (const auto key = world.make_object(SceneKey::tile(0, 0), "house")) made = *key;
        world.commit("A house");
        check(made.valid() && world.save(error), "a scene saved: " + error);
        field.attach(nullptr, nullptr);
    }
    check(fs::exists(scatter) && fs::exists(scene_file), "both files are there");
    const auto trees = project::read_file_text(scatter).text, scene_text = project::read_file_text(scene_file).text;
    check(trees && scene_text, "both read");
    const auto hold = [](const fs::path& file) { return CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); };
    {
        World world;
        ScatterField field;
        field.set_ground(flat);
        field.keep_mask();
        const HANDLE one = hold(scatter), other = hold(scene_file);
        check(one != INVALID_HANDLE_VALUE && other != INVALID_HANDLE_VALUE, "both held");
        check(project::read_file_text(scatter).unreadable(), "held: there, not read");
        check(!project::read_file_text(f.project->scatter() / "7_7.scatter.json5").there, "a missing one: not there");
        check(world.attach(*f.project, f.content, error), "the world attaches: " + error);
        field.attach(&world, f.content);
        (void)field.tile(0, 0);
        check(world.scene(SceneKey::tile(0, 0)) == nullptr && !world.load_error(SceneKey::tile(0, 0)).empty(),
              "a held scene is an error, not an empty one: " + world.load_error(SceneKey::tile(0, 0)));
        CloseHandle(one);
        CloseHandle(other);
        const RoutePoint here{100.0, 100.0};
        const auto stroke = field.stroke(brush_of({{"pine.s", 1.0}}), std::span(&here, 1), "Scatter brush");
        check(stroke.planted == 0 && !stroke.error.empty(), "nothing is planted in a tile not read, and it is told: " + stroke.error);
        check(field.save(error) && world.save(error), "saved");
        field.attach(nullptr, nullptr);
    }
    // A ground tile held, or broken: no tile made in its place, by hand or
    // by a heightmap; its files as they were after a save and after an undo.
    const auto ground_file = f.project->terrain() / "1_0.terrain.json5", image_file = f.project->terrain() / "1_0.height.png";
    const auto whole = [](const fs::path& file) { return project::read_file_text(file).text; };
    {
        World world;
        check(world.attach(*f.project, f.content, error), "the world attaches: " + error);
        FrameState frame;
        frame.route_content = f.content;
        const Bridge bridge;
        const TerrainFrame at{.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::terrain};
        const auto written = whole(ground_file), image = whole(image_file);
        check(written && image, "the ground tile's two files are there");
        for (const int how : {0, 1, 2}) { // the description held, its image held, the description broken
            if (how == 2) check(project::write_file_atomically(ground_file, "{ broken"), "broken");
            const HANDLE held = how == 2 ? INVALID_HANDLE_VALUE : hold(how == 0 ? ground_file : image_file);
            TerrainTools terrain;
            terrain.update(at);
            check(!terrain.tiles().get(1, 0) && terrain.has_ground(1, 0), "not read, yet there: " + std::to_string(how));
            if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
            const std::array<TerrainKey, 2> two{TerrainKey{1, 0}, TerrainKey{2, 0}};
            const auto alone = terrain.add_tiles(std::span(two).first(1), 10.0);
            check(alone.tiles == 0 && !alone.error.empty(), "no ground over it: " + alone.error);
            const auto both = terrain.add_tiles(two, 10.0);
            check(both.tiles == 1 && !terrain.tiles().get(1, 0) && terrain.tiles().get(2, 0), "the one beside it alone: " + both.error);
            check(!terrain.remove_tile(1, 0).error.empty(), "not removed either");
            TerrainEdit edit(terrain.tiles(), BrushSettings{});
            HeightmapImage flat_image{.width = 2, .height = 2};
            flat_image.values.assign(4, 0.5f);
            HeightmapSettings settings; // over the middle of 1, 0
            settings.corner = {2048.0 - 200.0, 200.0};
            settings.spacing = 400.0;
            (void)edit.heightmap(settings, flat_image, nullptr,
                                 [](const std::int32_t x, const std::int32_t z) { return std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 5.0)); }, error);
            check(!terrain.tiles().get(1, 0), "nor by a heightmap");
            edit.cancel();
            check(terrain.save(error), "saved: " + error);
            check(world.undo().undo(), "undone");
            terrain.update(at);
            (void)terrain.save(error);
            check(whole(ground_file) == (how == 2 ? std::optional<std::string>("{ broken") : written) && whole(image_file) == image,
                  "its files as they were: " + std::to_string(how));
        }
    }
    check(project::read_file_text(scatter).text == trees, "the trees in the file as they were");
    check(project::read_file_text(scene_file).text == scene_text, "the scene in the file as it was");
}
#endif

int main() {
    files();
    mask();
    brush();
    saved_and_built();
    row_lines();
    rows_in_world();
    many();
    cliffs();
    saved_in_a_stroke();
#ifdef _WIN32
    held_files();
#endif
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "editor fill: ok\n";
    return 0;
}
