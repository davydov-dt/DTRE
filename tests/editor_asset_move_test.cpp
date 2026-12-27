// The editor's moves of files (docs/editor.md, "Moving assets"): the
// change shown first, done over the scenes, the ground and the planting it
// holds, saved and not, one step of the undo that returns every file byte for byte and
// every name in memory to the letter; refused when the files changed since
// it was shown.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/scatter.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/car_data.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/ui/text.hpp>

#include "asset_move.hpp"
#include "assets_window.hpp"
#include "fill_tools.hpp"
#include "project_work.hpp"
#include "terrain_tools.hpp"
#include "track_tools.hpp"

#include "test_temp.hpp"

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

fs::path path(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string utf8(const fs::path& p) {
    const auto text = p.generic_u8string();
    return std::string(text.begin(), text.end());
}

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return std::move(text).str();
}

// The project's own files (Library is the build's).
std::map<std::string, std::string> picture_of(const fs::path& root) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const auto name = utf8(entry.path().lexically_relative(root));
        if (!name.starts_with("Library") && entry.is_regular_file()) out[name] = read(entry.path());
    }
    return out;
}

void expect_same(const std::map<std::string, std::string>& was, const std::map<std::string, std::string>& now, const std::string& when) {
    for (const auto& [name, bytes] : was) {
        const auto it = now.find(name);
        check(it != now.end(), when + ": " + name + " is gone");
        if (it != now.end()) check(it->second == bytes, when + ": " + name + " is not as it was:\n" + it->second + "\nwas\n" + bytes);
    }
    for (const auto& [name, _] : now) check(was.contains(name), when + ": " + name + " is new");
}

struct Editor {
    ProjectWork work;
    World world;
    TerrainTools terrain;
    TrackTools track;
    FillTools fill;
    AssetLinks links;
    AssetMoves moves;
    std::shared_ptr<const core::Vfs> vfs;
    CarDataModel* cars = nullptr;

    void frame() {
        work.update();
        links.update({.work = &work, .world = &world, .ground = &terrain.tiles(), .scatter = &fill.field(), .vfs = vfs});
        moves.update({.work = &work, .world = &world, .terrain = &terrain, .fill = &fill, .track = &track, .cars = cars, .links = &links, .vfs = vfs});
    }
    void settle() {
        for (int i = 0; i < 4000 && work.building(); ++i) {
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        frame();
        check(!work.building(), "the build ends");
    }
    AssetMoves::Preview plan(const AssetMoves::Request& request) {
        std::optional<AssetMoves::Preview> out;
        moves.plan(request, [&](AssetMoves::Preview p) { out = std::move(p); });
        for (int i = 0; i < 4000 && !out; ++i) {
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(out.has_value(), "worked out");
        return out ? std::move(*out) : AssetMoves::Preview{};
    }
    // A build, then what it found moved outside the editor.
    void build() {
        work.build();
        settle();
        frame();
        bool read = false; // by a worker; the offers asked for them before
        links.when_ready([&](const AssetLinks::Links&) { read = true; });
        for (int i = 0; i < 4000 && !read; ++i) {
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(read, "the references are read after the build");
    }
    std::string model(const ObjectKey& key) {
        const auto* object = world.find(key);
        const auto* m = object ? object->get<scene::Model>() : nullptr;
        return m ? m->file.path : "(none)";
    }
};

// The old name and the new one both in the scenes and the ground already (the
// project's own file, the game's, one that is lost): what the editor holds
// and what is on the disk say the same after the move, taken back and done
// again, whenever a scene was read; and what was not saved keeps its own.
void both_names_checks(const fs::path& work) {
    std::string error;
    const auto made = project::create_project(work / "both", "Both", "Both_names", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    const auto c = made->content();
    write(c / "Both_names.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Both_names ) )\n");
    write(c / "SHAPES" / "house.s", "a shape that does not read");
    write(c / "TEXTURES" / "old.ace", "digits");
    write(c / "TERRTEX" / "ground.material.json5", "{ format: \"openrts-material/1\" }\n");
    write(work / "inst" / "GLOBAL" / "SHAPES" / "pole.s", "the game's");
    const auto out = work / "inst" / "ROUTES_OPENRTS" / "Both_names";
    check(project::build_project(*made, {.output = out, .jobs = 2, .version = "test"}).error.empty(), "the project builds");
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Both_names")});
    vfs->mount_directory(work / "inst" / "GLOBAL", {.mount_point = *core::VirtualPath::parse("GLOBAL")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Both_names"));
    check(content != nullptr, "the built route opens");
    Editor e;
    e.vfs = vfs;
    e.work.set_installation(work / "inst");
    e.work.auto_build = false;
    check(e.work.open(made->root, error) && e.world.attach(*made, content, error), "the project opens: " + error);

    // Tiles 0 and 1 are held from the start, 1 with changes; two more are
    // read during each of the moves.
    const auto key = [](const int x) { return SceneKey::tile(x, 0); };
    constexpr int tiles = 18;
    for (int x = 0; x < tiles; ++x) {
        scene::Scene s;
        const auto model = [&](const std::string& name, const std::string& file) { s.create(name).add<scene::Model>().file.path = file; };
        model("own", "house.s"), model("the game's", "pole.s"), model("own again", "HOUSE.s"), model("lost", "nowhere.s");
        s.create("post").add<assets::MstsSpeedPost>().digit_texture = "old.ace";
        s.create("post of a lost one").add<assets::MstsSpeedPost>().digit_texture = "new.ace";
        s.create("wood").add<assets::Forest>().tree_texture = "old.ace";
        s.create("wood of a lost one").add<assets::Forest>().tree_texture = "new.ace";
        write(e.world.file_of(key(x)), scene::save_scene(s));
    }
    {
        scene::Scene s;
        auto& chainage = s.create("km").add<track::TrackChainage>();
        chainage.post_model = "house.s", chainage.picket_model = "pole.s", chainage.digit_texture = "old.ace", chainage.picket_digit_texture = "new.ace";
        s.create("limit").add<track::TrackSpeedPost>().digit_texture = "old.ace";
        write(e.world.file_of(SceneKey::track_scene()), scene::save_scene(s));
    }
    const auto ground = [](const int x, const std::vector<std::string>& materials) {
        auto tile = std::make_shared<assets::TerrainTile>();
        tile->tile_x = x;
        for (const auto& m : materials) tile->layers.push_back({.material = m});
        return tile;
    };
    const std::string own = "TERRTEX/ground.material.json5", lost = "TERRTEX/meadow.material.json5";
    const auto ground_file = [&](const int x) { return made->terrain() / (std::to_string(x) + "_0.terrain.json5"); };
    for (int x = 0; x < tiles; ++x)
        write(ground_file(x), "{ format: \"openrts.terrain\", layers: [ { material: \"" + own + "\" }, { material: \"" + lost + "\" }, { material: \"" + own + "\" } ] }\n");
    e.terrain.tiles().put(ground(0, {own, lost, own}));
    e.terrain.tiles().put(ground(1, {lost, own, lost, own}));
    e.terrain.tiles().mark_changed(0, 0, false);
    check(e.world.scene(key(0)) && e.world.scene(key(1)) && e.world.scene(SceneKey::track_scene()), "the scenes are read");
    for (const char* file : {"house.s", "pole.s"}) check(e.world.create_model(file, {.tile_x = 1, .tile_z = 0}, std::string("not saved, ") + file, error).has_value(), "placed: " + error);
    check(e.world.unsaved() == std::vector<SceneKey>{key(1)}, "one scene is not saved");

    using Held = std::map<std::string, std::string>;
    const auto held = [&] { // what the editor holds, as it would save it
        Held all;
        for (int x = -1; x < tiles; ++x)
            if (const auto k = x < 0 ? SceneKey::track_scene() : key(x); e.world.loaded(k)) all[utf8(e.world.file_of(k).lexically_relative(made->root))] = scene::save_scene(*e.world.scene(k));
        for (const auto& [x, z] : e.terrain.tiles().keys())
            if (const auto* tile = e.terrain.tiles().loaded(x, z)) {
                std::string names;
                for (const auto& l : tile->layers) names += l.material + "\n";
                all["Terrain/" + std::to_string(x) + "_0.terrain.json5"] = names;
            }
        return all;
    };
    const auto same_as_disk = [&](const std::string& when, const bool all_saved) {
        const auto disk = picture_of(made->root);
        for (const auto& [name, text] : held()) {
            if (!all_saved && name == utf8(e.world.file_of(key(1)).lexically_relative(made->root))) continue;
            if (name == "Terrain/1_0.terrain.json5") continue; // never saved here
            auto there = disk.at(name);
            if (name.starts_with("Terrain/")) {
                std::string names;
                for (const auto& r : project::read_references(project::source_named(name), there).references) names += r.text + "\n";
                there = names;
            }
            check(text == there, when + ": " + name + " held is not what the disk has:\n" + text + "\nthe disk:\n" + there);
        }
    };
    const auto expect_held = [&](const Held& wanted, const std::string& when) {
        const auto now = held();
        for (const auto& [name, text] : wanted) check(now.contains(name) && now.at(name) == text, when + ": " + name + " held is not as it was:\n" + (now.contains(name) ? now.at(name) : "") + "\nwas:\n" + text);
    };
    same_as_disk("at first", false);
    const auto start = picture_of(made->root);
    const auto held_start = held();
    const std::vector<std::tuple<std::string, std::string, std::string>> moves{{"SHAPES/house.s", "SHAPES/pole.s", "own"},
                                                                               {"SHAPES/house.s", "SHAPES/nowhere.s", "own"},
                                                                               {"TEXTURES/old.ace", "TEXTURES/new.ace", "digits"},
                                                                               {own, lost, "ground"}};
    int fresh = 2; // the next tile not read yet
    for (const auto& [from, to, what] : moves) {
        const auto when = [&](const std::string& now) { return from + " to " + to + ", " + now; };
        for (const auto& brush : {own, lost}) {
            e.terrain.brush().layer.material = brush;
            const auto was = picture_of(made->root);
            const auto held_was = held();
            const AssetMoves::Request request{.moves = {{from, to}}};
            const auto preview = e.plan(request);
            check(preview.plan.ok() && e.moves.apply(request, preview.plan, error), when("done: ") + preview.plan.error + error);
            const auto moved = picture_of(made->root);
            const auto held_moved = held();
            check(moved != was && held_moved != held_was, when("something changed"));
            same_as_disk(when("done"), false);
            check(e.world.scene(key(fresh)) != nullptr, "read after the move");
            e.terrain.tiles().put(ground(fresh, what == "ground" ? std::vector<std::string>{lost, lost, lost} : std::vector<std::string>{own, lost, own}));
            e.terrain.tiles().mark_changed(fresh++, 0, false);
            same_as_disk(when("done, one more read"), false);
            e.settle();

            check(e.world.undo().undo(), when("undone"));
            expect_same(was, picture_of(made->root), when("undone"));
            expect_held(held_was, when("undone"));
            same_as_disk(when("undone"), false);
            check(e.terrain.brush().layer.material == brush, when("the brush as it was: ") + e.terrain.brush().layer.material);
            check(e.world.scene(key(fresh)) != nullptr, "read between the undo and the redo");
            e.terrain.tiles().put(ground(fresh, {own, lost, own}));
            e.terrain.tiles().mark_changed(fresh++, 0, false);
            same_as_disk(when("undone, one more read"), false);
            e.settle();

            check(e.world.undo().redo(), when("done again"));
            expect_same(moved, picture_of(made->root), when("done again"));
            expect_held(held_moved, when("done again"));
            same_as_disk(when("done again"), false);
            check(e.world.unsaved() == std::vector<SceneKey>{key(1)}, when("saved and not, as before"));
            e.settle();
            check(e.world.undo().undo(), when("undone again"));
            expect_same(was, picture_of(made->root), when("undone again"));
            expect_held(held_was, when("undone again"));
            same_as_disk(when("undone again"), false);
            e.settle();
        }
    }
    // Saved while it is done: what was not saved goes back with the rest.
    const AssetMoves::Request request{.moves = {{"SHAPES/house.s", "SHAPES/pole.s"}}};
    const auto preview = e.plan(request);
    check(preview.plan.ok() && e.moves.apply(request, preview.plan, error), "done: " + preview.plan.error + error);
    check(e.world.save(error) && e.world.unsaved().empty(), "saved: " + error);
    same_as_disk("saved after the move", true);
    const auto saved = picture_of(made->root);
    e.settle();
    check(e.world.undo().undo(), "undone after the save");
    same_as_disk("undone after the save", true);
    expect_held(held_start, "undone after the save");
    auto wanted = start;
    const auto one = utf8(e.world.file_of(key(1)).lexically_relative(made->root));
    wanted[one] = held_start.at(one);
    expect_same(wanted, picture_of(made->root), "undone after the save: what was not saved before is, the rest to the letter");
    e.settle();
    check(e.world.undo().redo(), "done again after the save");
    same_as_disk("done again after the save", true);
    expect_same(saved, picture_of(made->root), "done again after the save");
    e.settle();
    e.work.close();
}

// A model that stands on a car: its name follows the file in the car's
// companion on the disk and in what the editor holds not saved, there, back
// and there again.
void on_cars_checks(const fs::path& work) {
    std::string error;
    const auto made = project::create_project(work / "cars", "Cars", "On_cars", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    write(made->content() / "SHAPES" / "step.s", "a shape");
    const auto game = work / "cars_game";
    write(game / "TRAINS" / "TRAINSET" / "Box" / "box.wag", "Wagon ( box Type ( Freight ) WagonShape ( s.s ) Size ( 3m 4m 14m ) Mass ( 22t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) )");
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(game);
    vfs->build_index();
    Editor e;
    CarDataModel cars;
    cars.set_undo(&e.world.undo());
    cars.set_vfs(vfs.get());
    cars.set_project(made->root);
    e.vfs = vfs, e.cars = &cars;
    e.work.auto_build = false;
    check(e.work.open(made->root, error), "the project opens: " + error);
    const StockItem box{.folder = "Box", .name = "box"};
    check(cars.put_attach(box, {.name = "Saved", .model = "step.s"}, {}, "Put").empty() && cars.save().empty() && cars.put_attach(box, {.name = "Not saved", .model = "step.s"}, {}, "Put").empty(), "one saved, one not");
    const auto file = made->root / "Trains" / "TRAINSET" / "Box" / "box.wag.openrts";
    const auto expect = [&](const std::string& name, const std::string& when) {
        check(read(file).find("Model ( " + name + " )") != std::string::npos || read(file).find("Model ( \"" + name + "\" )") != std::string::npos, when + ": in the file: " + read(file));
        const auto& points = cars.car(box).attached;
        check(points.size() == 2 && points[0].model == name && points[1].model == name && cars.unsaved(box), when + ": in the editor: " + (points.empty() ? "" : points.back().model));
    };
    expect("step.s", "at first");
    const AssetMoves::Request request{.moves = {{"SHAPES/step.s", "SHAPES/ladder.s"}}};
    const auto preview = e.plan(request);
    check(preview.plan.ok() && e.moves.apply(request, preview.plan, error), "moved: " + preview.plan.error + error);
    expect("ladder.s", "moved");
    check(e.world.undo().undo(), "undone");
    expect("step.s", "undone");
    check(e.world.undo().redo(), "done again");
    expect("ladder.s", "done again");
    e.settle();
    e.work.close();
}

// A text shape of one triangle: it builds.
constexpr const char* triangle = R"(SIMISA@@@@@@@@@@JINX0s1t______

shape (
	shape_header ( 00000000 00000000 )
	volumes ( 1 vol_sphere ( vector ( 0 0 0 ) 2 ) )
	shader_names ( 1 named_shader ( TexDiff ) )
	texture_filter_names ( 1 named_filter_mode ( MipLinear ) )
	points ( 3 point ( -1 0 0 ) point ( 1 0 0 ) point ( 0 3 0 ) )
	uv_points ( 3 uv_point ( 0 0 ) uv_point ( 1 0 ) uv_point ( 1 1 ) )
	normals ( 1 vector ( 0 0 1 ) )
	sort_vectors ( 0 )
	colours ( 0 )
	matrices ( 1 matrix MAIN ( 1 0 0 0 1 0 0 0 1 0 0 0 ) )
	images ( 1 image ( "bark.ace" ) )
	textures ( 1 texture ( 0 0 -3 ff000000 ) )
	light_materials ( 0 )
	light_model_cfgs ( 1 light_model_cfg ( 00000000 uv_ops ( 1 uv_op_copy ( 1 0 ) ) ) )
	vtx_states ( 1 vtx_state ( 00000000 0 -5 0 00000002 ) )
	prim_states ( 1 prim_state Bark ( 00000000 0 tex_idxs ( 1 0 ) 0 0 0 0 1 ) )
	lod_controls ( 1 lod_control (
		distance_levels_header ( 0 )
		distance_levels ( 1 distance_level (
			distance_level_header ( dlevel_selection ( 2000 ) hierarchy ( 1 -1 ) )
			sub_objects ( 1 sub_object (
				sub_object_header ( 00000400 -1 -1 000001d2 000001c4
					geometry_info ( 1 0 0 3 0 0 1 0 0 0
						geometry_nodes ( 1 geometry_node ( 1 0 0 0 0 cullable_prims ( 1 1 3 ) ) )
						geometry_node_map ( 1 0 )
					)
					subobject_shaders ( 1 0 )
					subobject_light_cfgs ( 1 0 ) 0
				)
				vertices ( 3
					vertex ( 00000000 0 0 ffffffff ff000000 vertex_uvs ( 1 0 ) )
					vertex ( 00000000 1 0 ffffffff ff000000 vertex_uvs ( 1 1 ) )
					vertex ( 00000000 2 0 ffffffff ff000000 vertex_uvs ( 1 2 ) )
				)
				vertex_sets ( 1 vertex_set ( 0 0 3 ) )
				primitives ( 2
					prim_state_idx ( 0 )
					indexed_trilist ( vertex_idxs ( 3 0 1 2 ) normal_idxs ( 1 0 3 ) flags ( 1 00000000 ) )
				)
			) )
		) )
	) )
)
)";

// What the Fill tool planted: a model of it moved, the tiles in memory, saved
// and not, as the disk has them; the brush and the row with them; the game
// told once the files are built; back to the letter.
void planting_checks(const fs::path& work) {
    std::string error;
    const auto made = project::create_project(work / "planting", "Planting", "Planting_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    const auto c = made->content();
    write(c / "Planting_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Planting_test ) )\n");
    for (const char* shape : {"birch.s", "stone.s"}) write(c / "SHAPES" / shape, "a shape that does not read");
    write(c / "SHAPES" / "pine.s", formats::utf16_file_bytes(triangle)); // the one that builds
    for (const int x : {0, 1}) {
        const auto sources = assets::terrain_tile_sources(assets::flat_terrain_tile(x, 0, 100.0));
        write(made->terrain() / (std::to_string(x) + "_0.terrain.json5"), sources.description);
        for (const auto& [file, bytes] : sources.files) write(made->terrain() / file, bytes);
    }
    // Two tiles planted before, touched by hand since; the second is not read here.
    const auto by_hand = [](const int x) {
        return "// \"pine.s\": посадки у станции\r\n{ format: \"openrts-scatter\", version: 1, tile: [" + std::to_string(x)
               + ", 0],\r\n  models: [ 'PINE.s', \"birch.s\", \"nowhere.s\", \"SHAPES/none.s\", \"pine.s\" ],\r\n"
                 "  instances: [ [1,0,1,100,3,0], [2,1,5,100,9,0], [3,2,8,100,3,0], [4,4,-4,100,3,0] ] }\r\n";
    };
    write(made->scatter() / "0_0.scatter.json5", by_hand(0));
    write(made->scatter() / "2_0.scatter.json5", by_hand(2));
    const auto out = work / "inst" / "ROUTES_OPENRTS" / "Planting_test";
    check(project::build_project(*made, {.output = out, .jobs = 2, .version = "test"}).error.empty(), "the project builds");
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Planting_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Planting_test"));
    check(content != nullptr, "the built route opens");
    Editor e;
    e.vfs = vfs;
    e.work.set_installation(work / "inst");
    e.work.auto_build = false;
    check(e.work.open(made->root, error) && e.world.attach(*made, content, error), "the project opens: " + error);
    FrameState frame;
    frame.route_content = content;
    const Bridge bridge;
    e.terrain.update({.frame = &frame, .bridge = &bridge, .project = &*made, .world = &e.world, .tab = Tab::edit, .tool = Tool::fill});
    e.fill.update({.frame = &frame, .bridge = &bridge, .project = &*made, .world = &e.world, .tab = Tab::edit, .tool = Tool::fill, .terrain = &e.terrain});
    auto& field = e.fill.field();

    // A tile read; another planted now: pines and stones, the stones taken
    // away again (their name waits in memory, no file has it).
    check(field.tile(0, 0) && field.tile(0, 0)->instances.size() == 4, "the tile planted before is read");
    const std::vector<RoutePoint> line{{2048.0, 0.0}, {2100.0, 0.0}};
    ScatterBrush brush;
    brush.models = {{"stone.s", 1.0}};
    brush.radius = 20.0, brush.density = 2.0, brush.clearings = 0.0;
    check(field.stroke(brush, line, "stones").planted > 0, "stones planted");
    const auto by_number = [&] { // the order in memory is anybody's
        auto all = field.tile(1, 0)->instances;
        std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        return all;
    };
    const auto was_stones = by_number();
    brush.erase = true;
    check(field.stroke(brush, line, "no stones").removed == was_stones.size() && field.tile(1, 0)->instances.empty(), "and taken away");
    brush.erase = false;
    brush.models = {{"pine.s", 1.0}, {"birch.s", 1.0}};
    check(field.stroke(brush, line, "trees").planted > 0, "trees planted");
    const auto pines = [&] {
        std::size_t n = 0;
        for (const auto& i : field.tile(1, 0)->instances) n += field.tile(1, 0)->models[i.model].find("birch") == std::string::npos ? 1U : 0U;
        return n;
    };
    const auto planted = pines();
    check(planted > 0 && planted < field.tile(1, 0)->instances.size(), "both kinds");
    e.fill.brush().models = {{"pine.s", 2.0}, {"birch.s", 1.0}};
    e.fill.row().model = "SHAPES\\pine.s";
    (void)e.world.take_changes();
    const auto was = picture_of(made->root);
    using Names = std::vector<std::string>;
    const Names first = field.tile(0, 0)->models, second = field.tile(1, 0)->models;
    check(second.size() == 3 && second[0] == "stone.s", "the tile's list"); // the pine or the birch first, as they were planted
    const auto as_the_disk = [&](const std::string& when) {
        const auto disk = assets::parse_scatter_tile(read(made->scatter() / "0_0.scatter.json5"), "0_0.scatter.json5");
        check(disk.ok() && disk.models == field.tile(0, 0)->models && disk.instances == field.tile(0, 0)->instances, when + ": the tile in memory is the disk's");
        check(field.unsaved_tiles() == std::vector<ScatterField::TileKey>{{1, 0}}, when + ": the tile saved stays so, the other not");
    };

    // Who uses it: the files, and the tile not saved as it is in memory.
    AssetLinks::Links links;
    const auto uses = [&] {
        std::map<std::string, std::uint32_t> all;
        bool given = false;
        e.links.when_ready([&](const AssetLinks::Links& now) { links = now, given = true; });
        for (int i = 0; i < 4000 && !given; ++i) {
            e.frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (links)
            for (const auto& use : links->used_by("SHAPES/pine.s")) all[project::shown_name(use.file->file)] += use.reference->planted;
        return all;
    };
    const std::map<std::string, std::uint32_t> wanted{{"Scatter/0_0.scatter.json5", 2}, {"Scatter/1_0.scatter.json5", static_cast<std::uint32_t>(planted)}, {"Scatter/2_0.scatter.json5", 2}};
    const auto used = uses();
    check(used == wanted, "used by three tiles, so many planted: " + std::to_string(used.size()));
    // The same in "Assets": a line a tile, all its names of the model together.
    AssetsBrowser browser;
    browser.links = links;
    browser.show_sources = true;
    browser.reveal_source = "SHAPES/pine.s";
    for (int i = 0; i < 6; ++i) {
        ImGui::GetIO().DisplaySize = {1280.0f, 800.0f};
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1000.0f, 600.0f});
        draw_assets_window("Assets", nullptr, browser, vfs.get(), &e.work);
        ImGui::Render();
    }
    std::map<std::string, std::string> rows;
    for (const auto& row : browser.used_rows) rows[row.text] = row.note;
    check(rows == std::map<std::string, std::string>{{"Scatter/0_0.scatter.json5", "planted: 2"}, {"Scatter/1_0.scatter.json5", "planted: " + std::to_string(planted)}, {"Scatter/2_0.scatter.json5", "planted: 2"}},
          "the window's lines: " + std::to_string(rows.size()) + " " + (rows.empty() ? "" : rows.begin()->first + " " + rows.begin()->second));

    // Not while a stroke is under way.
    AssetMoves::Request request{.moves = {{"SHAPES/pine.s", "SHAPES/Лес/сосна.S"}}};
    auto preview = e.plan(request);
    check(preview.plan.ok() && preview.plan.changes.size() == 2, "two files are rewritten: " + preview.plan.error + std::to_string(preview.plan.changes.size()));
    check(preview.unsaved == std::vector<std::pair<std::string, std::size_t>>{{"Scatter/1_0.scatter.json5", 1}}, "the tile not saved is named");
    check(field.begin(brush) && !e.moves.apply(request, preview.plan, error) && !error.empty(), "not during a stroke");
    field.cancel();
    expect_same(was, picture_of(made->root), "nothing done");

    // Done: memory, brush and row; the game told when the files are built.
    check(e.moves.apply(request, preview.plan, error), "done: " + error);
    const Names first_now{"Лес/сосна.S", "birch.s", "nowhere.s", "SHAPES/none.s", "Лес/сосна.S"};
    auto second_now = second;
    std::replace(second_now.begin(), second_now.end(), std::string("pine.s"), std::string("Лес/сосна.S"));
    check(field.tile(0, 0)->models == first_now && field.tile(1, 0)->models == second_now, "the names in memory, each at its number");
    check(e.fill.brush().models[0].file == "Лес/сосна.S" && e.fill.brush().models[1].file == "birch.s" && e.fill.row().model == "SHAPES\\Лес\\сосна.S",
          "the brush and the row: " + e.fill.brush().models[0].file + " " + e.fill.row().model);
    as_the_disk("done");
    check(read(made->scatter() / "2_0.scatter.json5").find("'Лес/сосна.S', \"birch.s\"") != std::string::npos, "the tile not read here too");
    check(e.world.take_changes().empty(), "the game is told nothing before the files are built");
    e.settle();
    const auto moved = picture_of(made->root);
    bool early = false;
    for (int i = 0; i < 160; ++i) { // longer than what has no file to wait for is kept back
        e.frame();
        early = early || !e.world.take_changes().empty();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    check(!early, "nor before it sees the model's file: it would drop the trees");
    std::size_t told = 0;
    check(fs::exists(out / "SHAPES" / path("Лес/сосна.S.orc")), "the model is built under its new name");
    auto after_build = std::make_shared<core::Vfs>();
    after_build->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Planting_test")});
    after_build->build_index();
    e.vfs = after_build;
    const auto hear = [&](const std::string& name) { // of the trees of the two tiles
        told = 0;
        for (int i = 0; i < 400 && told == 0; ++i) {
            e.frame();
            for (const auto& change : e.world.take_changes())
                if (change.uid >= assets::scatter_uid_base && change.placement && change.placement->shape_file == path(name)) ++told;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return told;
    };
    check(hear("Лес/сосна.S") == planted + 2, "then of every tree of that model: " + std::to_string(told));

    // Painted on with its new name: the same number in the list, not one more.
    const auto more = std::vector<RoutePoint>{{2300.0, 0.0}};
    check(field.stroke(e.fill.brush(), more, "more trees").planted > 0 && field.tile(1, 0)->models == second_now, "planted under the new name");
    check(e.world.undo().undo(), "that undone");

    // Undone, done again: to the letter.
    for (int again = 0; again < 2; ++again) {
        (void)e.world.take_changes();
        check(e.world.undo().undo(), "undone");
        expect_same(was, picture_of(made->root), "undone");
        check(field.tile(0, 0)->models == first && field.tile(1, 0)->models == second, "the names in memory as they were");
        check(e.fill.brush().models[0].file == "pine.s" && e.fill.row().model == "SHAPES\\pine.s", "the brush and the row too: " + e.fill.brush().models[0].file + " " + e.fill.row().model);
        as_the_disk("undone");
        e.settle();
        check(e.world.undo().redo(), "done again");
        expect_same(moved, picture_of(made->root), "done again");
        check(field.tile(0, 0)->models == first_now && field.tile(1, 0)->models == second_now && e.fill.brush().models[0].file == "Лес/сосна.S", "in memory too");
        as_the_disk("done again");
        e.settle();
    }
    // Saved since, then undone: its file has the names back; the steps before it are as they were.
    check(field.save(error) && read(made->scatter() / "1_0.scatter.json5").find("\"Лес/сосна.S\",\n") != std::string::npos, "saved with the new name: " + error);
    check(e.world.undo().undo(), "undone after the save");
    check(field.unsaved() == 0 && read(made->scatter() / "1_0.scatter.json5") == assets::scatter_tile_text(*field.tile(1, 0)) && field.tile(1, 0)->models == second,
          "the file saved since is what the memory has");
    e.settle();
    check(e.world.undo().undo() && field.tile(1, 0)->instances.empty(), "the trees undone");

    // The model of no instance left goes with its file, and comes back with its stones.
    const AssetMoves::Request stones{.moves = {{"SHAPES/stone.s", "SHAPES/rock.s"}}};
    preview = e.plan(stones);
    check(preview.plan.ok() && preview.plan.changes.empty() && preview.unsaved.empty(), "no file names the stones: " + preview.plan.error);
    check(e.moves.apply(stones, preview.plan, error) && field.tile(1, 0)->models[0] == "rock.s", "the list has the new name: " + error);
    e.settle();
    check(e.world.undo().undo() && field.tile(1, 0)->models[0] == "stone.s", "and back");
    e.settle();
    check(e.world.undo().undo() && by_number() == was_stones, "the stones are back");

    // A model that does not build is not waited for: the game is told at once.
    const AssetMoves::Request birch{.moves = {{"SHAPES/birch.s", "SHAPES/Лес/берёза.s"}}};
    preview = e.plan(birch);
    (void)e.world.take_changes();
    check(preview.plan.ok() && e.moves.apply(birch, preview.plan, error), "the birch moved: " + preview.plan.error + error);
    e.settle();
    check(hear("Лес/берёза.s") == 1, "told of the tree whose model does not build: " + std::to_string(told));
    e.work.close();
}

// The window, drawn without a screen: the list as the name is typed; the
// button pressed, it says so in a frame of its own, and then the files go.
void window_checks(const fs::path& work) {
    std::string error;
    const auto made = project::create_project(work / "window", "Window", "Window_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    const auto old_file = made->content() / "SHAPES" / "house.s", new_file = made->content() / "SHAPES" / "Old" / "barn.s";
    write(old_file, "a shape that does not read");
    scene::Scene s;
    s.create("house").add<scene::Model>().file.path = "house.s";
    write(made->scenes() / "tiles" / "one.scene.json5", scene::save_scene(s));
    Editor e;
    e.work.set_installation(work / "inst");
    e.work.auto_build = false;
    check(e.work.open(made->root, error), "it opens: " + error);
    auto& io = ImGui::GetIO();
    std::string text; // what the last frame has
    const auto frame = [&](const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            e.frame();
            io.DisplaySize = {1280.0f, 800.0f};
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            ImGui::LogToBuffer();
            e.moves.draw();
            text = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::Render();
        }
    };
    const auto shows = [&](const char* what) { return text.find(what) != std::string::npos; };
    e.moves.ask("SHAPES/house.s", false);
    frame(4);
    check(shows("Type the new path"), "it asks for the new path: " + text);
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiKey_A, true);
    frame(2);
    io.AddKeyEvent(ImGuiKey_A, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame(2);
    io.AddInputCharactersUTF8("SHAPES/Old/barn.s");
    for (int i = 0; i < 1000 && !shows("Files that go: 1"); ++i) {
        frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    check(shows("SHAPES/house.s  ->  SHAPES/Old/barn.s") && shows("Scenes/tiles/one.scene.json5: 1") && shows("Nothing is written till"), "the change is listed: " + text);
    // The button under the mouse of this window (nobody's desktop).
    auto* window = ImGui::FindWindowByName("###asset_move");
    check(window != nullptr, "the window is there");
    if (!window) return;
    const auto button = window->GetID("Move the files");
    const auto over = [&] { return ImGui::GetCurrentContext()->HoveredId == button; };
    for (float y = window->InnerRect.Max.y - 4.0f; y > window->InnerRect.Max.y - 60.0f && !over(); y -= 4.0f)
        for (float x = window->InnerRect.Max.x - 30.0f; x > window->InnerRect.Min.x && !over(); x -= 40.0f) {
            io.AddMousePosEvent(x, y);
            frame(2);
        }
    check(over(), "the button is found");
    io.AddMouseButtonEvent(0, true);
    frame(2);
    io.AddMouseButtonEvent(0, false);
    int told = 0;
    for (int i = 0; i < 10 && fs::exists(old_file); ++i) {
        frame();
        if (shows("Moving...") && !shows("Nothing is written till")) ++told;
    }
    check(told >= 2, "it says that they are being moved before it waits for that: " + std::to_string(told));
    check(!fs::exists(old_file) && fs::exists(new_file) && read(made->scenes() / "tiles" / "one.scene.json5").find("Old/barn.s") != std::string::npos, "moved");
    frame(2);
    check(text.empty(), "the window closed: " + text);
    e.settle();
    // From the keyboard alone: a name and Enter.
    const auto key = [&](const ImGuiKey k, const bool ctrl = false) {
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(k, true);
        frame(2);
        io.AddKeyEvent(k, false);
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame(2);
    };
    e.moves.ask("SHAPES/Old/barn.s", false);
    frame(4);
    io.AddInputCharactersUTF8("shed"); // the name is marked, its folder and ending stay
    for (int i = 0; i < 1000 && !shows("Files that go: 1"); ++i) {
        frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    key(ImGuiKey_Enter);
    frame(6);
    check(!fs::exists(new_file) && fs::exists(new_file.parent_path() / "shed.s") && text.empty(), "the name typed over, Enter moves it: " + text);
    e.settle();
    e.work.close();
}

// A move of a big scene is a small step of the undo: the edits before it stay
// on the list, and its way back is to the letter. A folder that went takes
// the project's drop folder with it.
void step_checks(const fs::path& work) {
    std::string error;
    auto made = project::create_project(work / "step", "Step", "Step_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    write(made->content() / "Models" / "house.gltf", "{}");
    write(made->content() / "Models" / "Sub" / "notes.txt", "of a folder in it");
    scene::Scene s;
    s.create("house").add<scene::Model>().file.path = "Models/house.gltf";
    write(made->scenes() / "tiles" / "far.scene.json5", scene::save_scene(s) + "// " + std::string(4'000'000, 'x') + "\n");
    Editor e;
    e.work.set_installation(work / "inst");
    e.work.auto_build = false;
    check(e.work.open(made->root, error), "it opens: " + error);
    // Changed by hand while the editor has it open: a mount and a comment.
    {
        auto text = read(made->root / "project.json5");
        const std::string old = "mounts: []";
        check(text.find(old) != std::string::npos, "no mounts at first");
        text.replace(text.find(old), old.size(), "mounts: [\"Kuban\"] /* мой */");
        write(made->root / "project.json5", text);
    }
    const auto drop_folder = [&] {
        const auto now = project::load_project(made->root, error);
        const auto at = now ? now->drop_folders.at("models") : error;
        check(at == e.work.project()->drop_folders.at("models"), "the same on the disk and in the editor");
        return at;
    };
    check(drop_folder() == "Content/Models", "models are dropped there at first");
    e.world.undo().push({.name = "an edit before it", .undo = [] {}, .redo = [] {}, .bytes = 100});
    const auto was = picture_of(made->root);
    const AssetMoves::Request request{.moves = {{"Models", "Houses/Old"}}};
    const auto preview = e.plan(request);
    check(preview.plan.ok() && preview.plan.changes.size() == 1, "worked out: " + preview.plan.error);
    check(e.moves.apply(request, preview.plan, error), "done: " + error);
    e.settle();
    check(e.world.undo().size() == 2 && e.world.undo().bytes() < 20'000, "a small step: " + std::to_string(e.world.undo().bytes()));
    check(drop_folder() == "Content/Houses/Old", "models are dropped into its new place: " + drop_folder());
    const auto moved = picture_of(made->root);
    for (int again = 0; again < 2; ++again) {
        check(e.world.undo().undo(), "undone");
        e.settle();
        check(drop_folder() == "Content/Models", "and back");
        expect_same(was, picture_of(made->root), "undone");
        check(e.world.undo().redo(), "done again");
        e.settle();
        expect_same(moved, picture_of(made->root), "done again");
    }
    check(e.world.undo().size() == 2 && e.world.undo().bytes() < 20'000, "small as before");
    // A file out of the folder: it stays where it was, and so does it.
    const AssetMoves::Request one{.moves = {{"Houses/Old/house.gltf", "Other/house.gltf"}}};
    check(e.moves.apply(one, e.plan(one).plan, error), "one file of it: " + error);
    e.settle();
    check(drop_folder() == "Content/Houses/Old", "not the folder: " + drop_folder());
    // The only file of the folder moved, and a file into an empty one and
    // back: neither is the folder's own move.
    const AssetMoves::Request last{.moves = {{"Houses/Old/Sub/notes.txt", "Other/notes.txt"}}};
    check(e.moves.apply(last, e.plan(last).plan, error), "its last file: " + error);
    e.settle();
    check(drop_folder() == "Content/Houses/Old", "the last file of a folder is not the folder: " + drop_folder());
    const AssetMoves::Request in{.moves = {{"Other/house.gltf", "Houses/Old/house.gltf"}}};
    check(e.moves.apply(in, e.plan(in).plan, error), "into the empty one: " + error);
    e.settle();
    check(e.world.undo().undo(), "and back");
    e.settle();
    check(drop_folder() == "Content/Houses/Old", "taken back out of it, it stays: " + drop_folder());
    check(read(made->root / "project.json5").find("[\"Kuban\"] /* мой */") != std::string::npos, "what was changed by hand is there");
    e.work.close();
}

// An edit not saved that reads as the file does after the move is the
// person's; a scenes' folder in another case on the disk is the same one.
void own_edit_checks(const fs::path& work) {
    for (const bool other_case : {false, true}) {
        std::string error;
        const auto made = project::create_project(work / (other_case ? "own_case" : "own"), "Own", "Own_edit", error);
        check(made.has_value(), "a project is made: " + error);
        if (!made) return;
        const auto c = made->content();
        write(c / "Own_edit.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Own_edit ) )\n");
        write(c / "SHAPES" / "cart.s", "a shape that does not read");
        write(work / "inst" / "GLOBAL" / "SHAPES" / "pole.s", "the game's");
        const auto out = work / "inst" / "ROUTES_OPENRTS" / "Own_edit";
        check(project::build_project(*made, {.output = out, .jobs = 2, .version = "test"}).error.empty(), "the project builds");
        auto vfs = std::make_shared<core::Vfs>();
        vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Own_edit")});
        vfs->mount_directory(work / "inst" / "GLOBAL", {.mount_point = *core::VirtualPath::parse("GLOBAL")});
        vfs->build_index();
        const std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Own_edit"));
        check(content != nullptr, "the built route opens");
        Editor e;
        e.vfs = vfs;
        e.work.set_installation(work / "inst");
        e.work.auto_build = false;
        check(e.work.open(made->root, error) && e.world.attach(*made, content, error), "the project opens: " + error);
        const auto tile = SceneKey::tile(0, 0);
        const auto file = e.world.file_of(tile);
        {
            scene::Scene s;
            s.create("cart").add<scene::Model>().file.path = "cart.s";
            write(file, scene::save_scene(s));
        }
        if (other_case) {
            const auto low = file.parent_path(), other = low.parent_path() / "x_tiles";
            fs::rename(low, other);
            fs::rename(other, low.parent_path() / "Tiles");
            if (!fs::exists(file)) return; // a disk that tells the cases apart: another folder
        }
        auto* scene = e.world.scene(tile);
        check(scene != nullptr, "the scene is read");
        if (!scene) return;
        const auto held = [&] { return scene::save_scene(*e.world.scene(tile)); };
        if (!other_case) {
            for (auto* object : scene->ordered())
                if (auto* m = object->get<scene::Model>()) m->file.path = "pole.s";
            e.world.changed(tile);
        }
        const auto was = held();
        const auto disk = picture_of(made->root);
        const AssetMoves::Request request{.moves = {{"SHAPES/cart.s", "SHAPES/pole.s"}}};
        const auto preview = e.plan(request);
        check(preview.plan.ok() && e.moves.apply(request, preview.plan, error), "done: " + preview.plan.error + error);
        e.settle();
        const auto moved = held();
        if (other_case) check(moved != was, "the scene in memory names the new file");
        check(e.world.undo().undo(), "undone");
        expect_same(disk, picture_of(made->root), "undone");
        check(held() == was, "the scene in memory is as it was:\n" + held() + "\nwas:\n" + was);
        e.settle();
        check(e.world.undo().redo(), "done again");
        check(held() == moved, "done again, in memory too:\n" + held() + "\nwas:\n" + moved);
        e.settle();
        e.work.close();
    }
}

} // namespace

#ifdef _WIN32
// A name that is no text beside the others: the editor builds and reads on
// its threads, says which file it is, and moves nothing past it.
void broken_name_checks(const fs::path& work) {
    std::string error;
    const auto made = project::create_project(work / "broken", "Broken", "Broken_name", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    write(made->content() / "SHAPES" / "house.s", "a shape that does not read");
    Editor e;
    e.work.set_installation(work / "inst");
    check(e.work.open(made->root, error), "it opens: " + error);
    e.settle();
    const auto file = made->content() / "SHAPES" / (std::wstring(L"dam") + wchar_t{0xDC00} + L".s");
    std::ofstream(file, std::ios::binary) << "x"; // the watcher tells of it
    const auto told = [&] { return std::any_of(e.work.log.begin(), e.work.log.end(), [](const std::string& l) { return l.find("Content/SHAPES/dam") != std::string::npos || l.find(" SHAPES/dam") != std::string::npos; }); };
    for (int i = 0; i < 1000 && !told(); ++i) {
        e.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    check(told(), "the build after it names it");
    e.settle();
    const auto shown = e.plan({.moves = {{"SHAPES/house.s", "SHAPES/barn.s"}}});
    check(!shown.plan.ok() && shown.plan.error.find("SHAPES/dam") != std::string::npos, "the move is refused with its name: " + shown.plan.error);
    fs::remove(file);
}
#endif

int main() {
    ui::set_ui_language(ui::UiLanguage::english);
    const auto work = tests::test_temp_folder("openrts-editor-asset-move");
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work / "inst");
    std::string error;
    const auto made = project::create_project(work / path("Проект"), "Moves", "Moves_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return 1;
    write(made->content() / "Moves_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Moves_test ) )\n");
    write(made->content() / "SHAPES" / path("Дом.s.material.json5"), "{ format: \"openrts-shape-material/1\", primitives: [ { match: { image: \"x.ace\" }, normal: '../TEXTURES/n.png' } ] }\n");
    write(made->content() / "TEXTURES" / "n.png", "a picture");
    write(made->content() / "SHAPES" / path("Дом.s"), "a shape that does not read");
    write(made->content() / "TERRTEX" / "grass.material.json5", "{ format: \"openrts-material/1\" }\n");
    const auto out = work / "inst" / "ROUTES_OPENRTS" / "Moves_test";
    check(project::build_project(*made, {.output = out, .jobs = 2, .version = "test"}).error.empty(), "the project builds");
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Moves_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Moves_test"));
    check(content != nullptr, "the built route opens");

    ImGui::CreateContext();
    {
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        Editor e;
        e.vfs = vfs;
        e.work.set_installation(work / "inst");
        e.work.auto_build = false;
        check(e.work.open(made->root, error), "the project opens: " + error);
        check(e.world.attach(*made, content, error), "the world attaches: " + error);

        // Two saved tiles; one of them changed since, with a new object.
        const auto a = e.world.create_model("ДОМ.s", {.tile_x = 0, .tile_z = 0, .position = {10.0, 0.0, 20.0}}, "A", error);
        const auto b = e.world.create_model("SHAPES\\Дом.s", {.tile_x = 1, .tile_z = 0, .position = {10.0, 0.0, 20.0}}, "B", error);
        check(a && b, "models placed: " + error);
        if (!a || !b) return 1;
        check(e.world.save(error) && e.world.unsaved().empty(), "saved: " + error);
        const auto c = e.world.create_model("Дом.s", {.tile_x = 1, .tile_z = 0, .position = {30.0, 0.0, 20.0}}, "C, not saved", error);
        check(c && e.world.unsaved().size() == 1, "one scene is not saved");
        if (!c) return 1;
        // The ground: a tile as its file has it, one changed.
        for (const int x : {0, 1}) {
            auto tile = std::make_shared<assets::TerrainTile>();
            tile->tile_x = x;
            tile->layers.push_back({.material = "TERRTEX/grass.material.json5"});
            e.terrain.tiles().put(std::move(tile));
        }
        e.terrain.tiles().mark_changed(0, 0, false);
        e.terrain.brush().layer.material = "TERRTEX/grass.material.json5";
        const auto steps = e.world.undo().size();
        const auto was = picture_of(made->root);

        // Shown first, nothing written.
        const AssetMoves::Request request{.moves = {{"SHAPES/Дом.s", "SHAPES/Старые/Дом 2.s"}}};
        auto preview = e.plan(request);
        check(preview.plan.ok() && preview.plan.changes.size() == 3 && preview.plan.files.size() == 2,
              "two scenes and the material are rewritten: " + preview.plan.error + std::to_string(preview.plan.changes.size()));
        check(preview.unsaved.size() == 1 && preview.unsaved[0].second == 2, "the scene not saved: two references of it in memory");
        expect_same(was, picture_of(made->root), "shown");

        // A file changed since it was shown: not done, the new change given.
        write(made->content() / "New.trackpiece.json5", "{ format: \"openrts.trackpiece\", version: 1, piece: { name: \"x\", model: \"Дом.s\" } }");
        std::optional<project::MovePlan> now;
        check(!e.moves.apply(request, preview.plan, error, &now) && now && now->changes.size() == 4, "changed since: shown again: " + error);
        fs::remove(made->content() / "New.trackpiece.json5");
        expect_same(was, picture_of(made->root), "changed since");

        // Done: the files, the memory, one step.
        check(e.moves.apply(request, preview.plan, error), "done: " + error);
        check(e.model(*a) == "Старые/Дом 2.s" && e.model(*b) == "SHAPES\\Старые\\Дом 2.s" && e.model(*c) == "Старые/Дом 2.s",
              "the names in memory: " + e.model(*a) + " " + e.model(*b) + " " + e.model(*c));
        check(e.world.unsaved().size() == 1, "the saved scene stays saved, the other not: " + std::to_string(e.world.unsaved().size()));
        check(e.world.undo().size() == steps + 1, "one step");
        const auto scene_text = [&](const ObjectKey& key) { return read(e.world.file_of(key.scene)); };
        check(scene_text(*b).find("C, not saved") == std::string::npos && scene_text(*b).find("Старые\\\\Дом 2.s") != std::string::npos,
              "the file of the scene not saved has its reference alone changed: " + scene_text(*b));
        e.settle();
        const auto moved = picture_of(made->root);
        // The shape itself does not read; its material is built.
        check(fs::exists(out / "SHAPES" / path("Старые/Дом 2.s.material.json5")) && !fs::exists(out / "SHAPES" / path("Дом.s.material.json5")), "built under its new name");

        // Undone: byte for byte, and in memory as it was written.
        check(e.world.undo().undo(), "undone");
        expect_same(was, picture_of(made->root), "undone");
        check(e.model(*a) == "ДОМ.s" && e.model(*b) == "SHAPES\\Дом.s" && e.model(*c) == "Дом.s", "the names back to the letter: " + e.model(*a) + " " + e.model(*b));
        check(e.world.unsaved().size() == 1, "saved and not, as before");
        e.settle();
        check(e.world.undo().redo(), "done again");
        expect_same(moved, picture_of(made->root), "done again");
        e.settle();
        // Saved after it: the scene not saved has the new names on the disk; then undone all the same.
        check(e.world.save(error), "saved: " + error);
        check(scene_text(*c).find("ДОМ") == std::string::npos && scene_text(*c).find("C, not saved") != std::string::npos, "saved with the new names");
        check(e.world.undo().undo(), "undone after a save");
        check(e.model(*c) == "Дом.s" && scene_text(*c).find("Старые") == std::string::npos && scene_text(*c).find("C, not saved") != std::string::npos,
              "the names go back in what was saved since: " + scene_text(*c));
        check(read(made->content() / "SHAPES" / path("Дом.s.material.json5")) == was.at("Content/SHAPES/Дом.s.material.json5"), "the material byte for byte");
        e.settle();

        // A material of the ground: the tiles in memory and the brush.
        const AssetMoves::Request ground{.moves = {{"TERRTEX/grass.material.json5", "TERRTEX/Трава/grass.material.json5"}}};
        preview = e.plan(ground);
        check(preview.unsaved.size() == 1, "the changed tile alone is not saved");
        check(e.moves.apply(ground, preview.plan, error), "done: " + error);
        const auto layer = [&](const int x) { return e.terrain.tiles().loaded(x, 0)->layers[0].material; };
        check(layer(0) == "TERRTEX/Трава/grass.material.json5" && layer(1) == layer(0) && e.terrain.brush().layer.material == layer(0), "the tiles and the brush: " + layer(0));
        check(e.terrain.unsaved() == 1, "the tile saved stays so");
        e.settle();
#ifdef _WIN32
        // A file held by another program: the step stays, nothing half done.
        {
            const auto before = picture_of(made->root);
            const auto count = e.world.undo().size();
            std::ifstream held(made->content() / "TERRTEX" / path("Трава/grass.material.json5"), std::ios::binary);
            check(!e.world.undo().undo() && e.world.undo().size() == count, "it cannot be undone now: the step stays");
            check(layer(0) == "TERRTEX/Трава/grass.material.json5", "the memory too");
            held.close();
            expect_same(before, picture_of(made->root), "not undone");
        }
#endif
        check(e.world.undo().undo() && layer(0) == "TERRTEX/grass.material.json5" && e.terrain.brush().layer.material == layer(0), "undone: " + layer(0));
        e.settle();

        // Moved in Explorer: offered after a build, nothing written by itself.
        const auto shapes = made->content() / "SHAPES";
        e.build();
        check(e.moves.offers().empty(), "nothing moved outside so far");
        fs::create_directories(shapes / path("Руками"));
        fs::rename(shapes / path("Дом.s"), shapes / path("Руками/Дом 3.s"));
        const auto by_hand = picture_of(made->root);
        e.build();
        const auto offered = [&] {
            std::string text;
            for (const auto& o : e.moves.offers()) {
                text += o.from + " >";
                for (const auto& to : o.to) text += " " + to;
                text += " [" + std::to_string(o.chosen) + "]\n";
            }
            return text;
        };
        check(offered() == "SHAPES/Дом.s > SHAPES/Руками/Дом 3.s [0]\n", "offered: " + offered());
        expect_same(by_hand, picture_of(made->root), "offered, not agreed to");
        check(e.model(*a) == "ДОМ.s", "the memory too: " + e.model(*a));
        // Two the same: nobody chooses for the person.
        fs::copy_file(shapes / path("Руками/Дом 3.s"), shapes / path("Руками/Ещё.s"));
        e.build();
        check(offered() == "SHAPES/Дом.s > SHAPES/Руками/Дом 3.s SHAPES/Руками/Ещё.s [-1]\n", "two the same: " + offered());
        const auto two = picture_of(made->root);
        // Agreed to: the references alone, one step; undone byte for byte.
        const AssetMoves::Request fix{.moves = {{"SHAPES/Дом.s", "SHAPES/Руками/Ещё.s"}}, .files_there = true};
        preview = e.plan(fix);
        const auto before_fix = e.world.undo().size();
        check(preview.plan.ok() && e.moves.apply(fix, preview.plan, error), "agreed to: " + preview.plan.error + error);
        check(e.model(*a) == "Руками/Ещё.s" && e.model(*b) == "SHAPES\\Руками\\Ещё.s", "they lead there: " + e.model(*a) + " " + e.model(*b));
        check(fs::exists(shapes / path("Руками/Дом 3.s")) && fs::exists(shapes / path("Руками/Ещё.s")) && !fs::exists(shapes / path("Дом.s")), "the files stay where they were put");
        check(e.world.undo().size() == before_fix + 1, "one step");
        e.settle();
        e.build();
        check(e.moves.offers().empty(), "no reference leads nowhere: no offer: " + offered());
        check(e.world.undo().undo(), "undone");
        expect_same(two, picture_of(made->root), "the fix undone");
        check(e.model(*a) == "ДОМ.s", "the memory as it was: " + e.model(*a));
        e.settle();
        e.build();
        check(e.moves.offers().size() == 1, "offered again");
        // Not wanted: not said again.
        check(e.work.forget_moved({"SHAPES/Дом.s"}), "forgotten");
        e.build();
        check(e.moves.offers().empty(), "not offered again: " + offered());

        // Not while an edit is open.
        e.world.touch(*a);
        check(!e.moves.apply(ground, preview.plan, error) && !error.empty(), "not during an edit");
        e.world.cancel();
        e.work.close();
    }
    both_names_checks(work);
    on_cars_checks(work);
    planting_checks(work);
    window_checks(work);
    step_checks(work);
    own_edit_checks(work);
#ifdef _WIN32
    broken_name_checks(work);
#endif
    ImGui::DestroyContext();
    fs::remove_all(work, ec);
    if (failures == 0) std::cout << "editor asset move: ok\n";
    return failures == 0 ? 0 : 1;
}
