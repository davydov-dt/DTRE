// Prefabs among a project's files (docs/editor.md, "Asset references",
// "Moving assets"): what a prefab's file names and who names it, the files
// in what a copy has otherwise than its prefab; a prefab, a model of one and
// their folder renamed, taken back byte for byte; the copies the editor
// holds in memory, saved and not, the prefab open, names used again.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <imgui.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/files.hpp>
#include <openrts/project/move.hpp>
#include <openrts/project/project.hpp>
#include <openrts/project/references.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/ui/text.hpp>

#include "asset_move.hpp"
#include "project_work.hpp"
#include "terrain_tools.hpp"
#include "track_tools.hpp"

#include "test_temp.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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
    return {std::istreambuf_iterator<char>(in), {}};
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

void expect_same(const std::map<std::string, std::string>& was, const fs::path& root, const std::string& when) {
    const auto now = picture_of(root);
    for (const auto& [name, bytes] : was) {
        const auto it = now.find(name);
        if (it == now.end()) check(false, when + ": " + name + " is gone");
        else check(it->second == bytes, when + ": " + name + " is not as it was:\n" + it->second + "\nwas\n" + bytes);
    }
    for (const auto& [name, _] : now) check(was.contains(name), when + ": " + name + " is new");
}

// A triangle: enough to be built.
std::string shape() {
    return formats::utf16_file_bytes(R"(SIMISA@@@@@@@@@@JINX0s1t______

shape (
	shape_header ( 00000000 00000000 )
	volumes ( 1 vol_sphere ( vector ( 0 0 0 ) 2 ) )
	shader_names ( 1 named_shader ( TexDiff ) )
	texture_filter_names ( 1 named_filter_mode ( MipLinear ) )
	points ( 3 point ( 0 0 0 ) point ( 1 0 0 ) point ( 0 1 0 ) )
	uv_points ( 1 uv_point ( 0 0 ) )
	normals ( 1 vector ( 0 0 1 ) )
	sort_vectors ( 0 ) colours ( 0 )
	matrices ( 1 matrix MAIN ( 1 0 0 0 1 0 0 0 1 0 0 0 ) )
	images ( 0 ) textures ( 0 ) light_materials ( 0 )
	light_model_cfgs ( 1 light_model_cfg ( 00000000 uv_ops ( 0 ) ) )
	vtx_states ( 1 vtx_state ( 00000000 0 -5 0 00000002 ) )
	prim_states ( 1 prim_state Plain ( 00000000 0 tex_idxs ( 0 ) 0 0 0 0 1 ) )
	lod_controls ( 1 lod_control ( distance_levels_header ( 100 ) distance_levels ( 1 distance_level (
		distance_level_header ( dlevel_selection ( 2000 ) hierarchy ( 1 -1 ) )
		sub_objects ( 1 sub_object (
			sub_object_header ( 00000400 -1 -1 000001d2 000001c4
				geometry_info ( 1 1 0 3 0 0 1 0 0 0 geometry_nodes ( 1 geometry_node ( 1 0 0 0 0 cullable_prims ( 1 1 3 ) ) ) geometry_node_map ( 1 0 ) )
				subobject_shaders ( 1 0 ) subobject_light_cfgs ( 1 0 ) 0 )
			vertices ( 3
				vertex ( 00000000 0 0 ffffffff ff000000 vertex_uvs ( 0 ) )
				vertex ( 00000000 1 0 ffffffff ff000000 vertex_uvs ( 0 ) )
				vertex ( 00000000 2 0 ffffffff ff000000 vertex_uvs ( 0 ) ) )
			vertex_sets ( 1 vertex_set ( 0 0 3 ) )
			primitives ( 2 prim_state_idx ( 0 ) indexed_trilist ( vertex_idxs ( 3 0 1 2 ) normal_idxs ( 1 0 3 ) flags ( 1 00000000 ) ) )
		) )
	) ) ) )
)
)");
}

const std::string lamp = "Prefabs/Фонарь.prefab.json5", yard = "Prefabs/Двор.prefab.json5", tile = "Scenes/tiles/0_0.scene.json5";

std::string placed(const std::string& at) { return "{ type: \"Transform\", position: [" + at + "], rotation: [0, 0, 0, 1], scale: [1, 1, 1] }"; }
std::string model(const std::string& file) {
    return "{ type: \"Model\", file: \"" + file + "\" },\n        { type: \"MstsObject\", kind: \"static\", static_flags: 0, collide_flags: 0, other: [] }";
}
std::string scene_text(const std::string& objects) { return "{\n  format: \"openrts.scene\",\n  version: 1,\n  objects: [\n" + objects + "  ],\n}\n"; }

// A lamp; a yard with one; a tile with a yard (another case, the other
// slash, changes of its own), a lamp and a house.
project::Project make_project(const fs::path& root, const std::string& id) {
    std::error_code ec;
    fs::remove_all(root, ec);
    std::string error;
    auto made = project::create_project(root, "Префабы", id, error);
    check(made.has_value(), "a project is made: " + error);
    const auto& p = *made;
    write(p.content() / (id + ".trk"), "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( " + id + " ) )\n");
    for (const char* name : {"лампа.s", "скамья.s", "новая.s"}) write(p.content() / "SHAPES" / path(name), shape());
    write(p.content() / "TEXTURES" / "oak.png", formats::encode_png(1, 1, {90, 120, 40, 255}));
    write(p.content() / path(lamp), "// \"лампа.s\" в примечании остаётся\n" + scene_text("    { id: 11, name: \"Столб\", components: [ " + placed("0, 0, 0") + ", " + model("лампа.s") + " ]},\n"));
    write(p.content() / path(yard),
          scene_text("    { id: 21, name: \"Скамья\", components: [ " + placed("0, 0, 0") + ", " + model("скамья.s") + " ]},\n"
                     "    { id: 22, name: \"Фонарь двора\", components: [ " + placed("3, 0, 0") + ", { type: \"Prefab\", prefab: \"" + lamp + "\" } ]},\n"));
    write(p.scenes() / "tiles" / "0_0.scene.json5",
          scene_text("    { id: 500, name: \"Двор 1\", components: [ " + placed("100, 0, 100") + ", { type: \"Prefab\", prefab: \"prefabs\\\\ДВОР.prefab.json5\", overrides: [\n"
                     "        { object: [22, 11], component: \"Model\", field: \"file\", value: \"новая.s\" }, // своя\n"
                     "        { object: 21, component: \"Forest\", value: { tree_texture: \"oak.png\" } },\n"
                     "        { object: 21, component: \"Light\", value: null },\n"
                     "        { object: 21, whose: \"новая.s\" },\n"
                     "      ] } ]},\n"
                     "    { id: 501, name: \"Фонарь\", components: [ " + placed("50, 0, 50") + ", { type: \"Prefab\", prefab: \"" + lamp + "\" } ]},\n"
                     "    { id: 502, name: \"Дом\", components: [ " + placed("10, 0, 10") + ", " + model("скамья.s") + " ]},\n"));
    return *made;
}

project::MoveOptions options(const bool files_there = false) {
    project::MoveOptions out;
    out.in_game = [](const core::VirtualPath&) { return false; };
    out.files_there = files_there;
    return out;
}

std::shared_ptr<const project::References> references_of(const project::Project& p) {
    project::ScanOptions scan;
    scan.in_game = options().in_game;
    auto all = project::References::scan(p, scan);
    check(all != nullptr, "scanned");
    return all;
}

std::string text_of(const project::Reference& r) { return std::to_string(r.object) + " " + r.object_name + " " + r.what + ": " + r.text; }

// "file: object name field: text" of each use, sorted.
std::string users(const project::References& all, const std::string& file) {
    std::vector<std::string> lines;
    for (const auto& use : all.used_by(file)) lines.push_back(project::shown_name(use.file->file) + ": " + text_of(*use.reference));
    std::sort(lines.begin(), lines.end());
    std::string out;
    for (const auto& line : lines) out += line + "\n";
    return out;
}

void expect(const std::string& got, const std::string& wanted, const std::string& what) { check(got == wanted, what + ":\n" + got + "wanted\n" + wanted); }

void reference_checks(const fs::path& work) {
    const auto p = make_project(work / path("Ссылки"), "Links_test");
    const auto all = references_of(p);
    if (!all) return;
    expect(users(*all, lamp), yard + ": 22 Фонарь двора Prefab: " + lamp + "\n" + tile + ": 501 Фонарь Prefab: " + lamp + "\n", "who uses a prefab: a prefab and a scene");
    expect(users(*all, yard), tile + ": 500 Двор 1 Prefab: prefabs\\ДВОР.prefab.json5\n", "another case, the other slash");
    expect(users(*all, "SHAPES/лампа.s"), lamp + ": 11 Столб Model: лампа.s\n", "a prefab's own model");
    expect(users(*all, "SHAPES/скамья.s"), yard + ": 21 Скамья Model: скамья.s\n" + tile + ": 502 Дом Model: скамья.s\n", "a model of a prefab and of a scene");
    expect(users(*all, "SHAPES/новая.s"), tile + ": 500 Двор 1 Model: новая.s\n", "a model one copy has otherwise; an entry nobody knows is not read");
    expect(users(*all, "TEXTURES/oak.png"), tile + ": 500 Двор 1 Forest: oak.png\n", "a component one copy has besides");
    const auto* read_lamp = all->file({project::Root::content, lamp});
    check(read_lamp && read_lamp->own && all->missing() == 0, "a prefab's file is openRTS's own; no name leads nowhere");

    // In memory the same, the copies' parts not counted.
    const auto text = read(p.scenes() / "tiles" / "0_0.scene.json5");
    const auto source = project::source_named(tile);
    const auto load = [&](const std::string& bytes) {
        auto loaded = scene::load_scene(bytes, assets::world_registry());
        check(loaded.ok(), "a scene loads: " + loaded.error);
        return std::move(loaded.scene);
    };
    std::map<std::string, std::unique_ptr<scene::Scene>> prefabs;
    scene::PrefabLibrary library(assets::world_registry(), [&](const std::string& name) -> scene::PrefabLibrary::Source {
        auto& s = prefabs[scene::prefab_key(name)];
        if (!s) s = load(read(p.content() / path(scene::prefab_key(name) == scene::prefab_key(lamp) ? lamp : yard)));
        return {.scene = s.get()};
    });
    const auto scene = load(text);
    const auto made = scene::expand_prefabs(*scene, [&](const std::string& name) { return library.get(name); }, assets::world_registry());
    check(made.problems.empty() && made.made.size() == 4, "the copies' parts: " + std::to_string(made.made.size()));
    const auto lines = [](const project::FileReferences& f) {
        std::string out;
        for (const auto& r : f.references) out += text_of(r) + "\n";
        return out;
    };
    expect(lines(project::scene_references(source, *scene)), lines(project::read_references(source, text)), "in memory as in the file");

    // Every name given anew, in memory and in the file: the same scene.
    const auto changed = project::rename_in_scene(*scene, [](const project::Reference& r) {
        return std::optional((r.look == project::LookIn::content ? "Другие/" : "new ") + r.text);
    });
    check(changed == std::vector<std::uint64_t>{500, 501, 502}, "the objects changed: the copies, no part of them");
    std::vector<std::optional<std::string>> texts;
    for (const auto& r : project::read_references(source, text).references) texts.push_back((r.look == project::LookIn::content ? "Другие/" : "new ") + r.text);
    std::string error;
    const auto rewritten = project::rewrite_references(source, text, texts, error);
    check(rewritten.has_value(), "rewritten: " + error);
    if (!rewritten) return;
    expect(scene::save_scene(*scene), scene::save_scene(*load(*rewritten)), "in memory as in the file, the names given anew");
    check(rewritten->find("whose: \"новая.s\"") != std::string::npos && rewritten->find("// своя") != std::string::npos, "the rest of the file as it was");
}

// The route as it is built: each placement's UiD, model and place.
std::string built(const project::Project& p, const fs::path& output) {
    const auto report = project::build_project(p, {.output = output, .jobs = 2, .version = "test"});
    check(report.ok(), "the project builds: " + report.error + (report.failed ? " " + std::to_string(report.failed) + " failed" : ""));
    core::Vfs vfs;
    const auto at = *core::VirtualPath::parse("ROUTES/" + p.id);
    vfs.mount_directory(output, {.mount_point = at});
    vfs.build_index();
    const auto route = assets::RouteContent::open(vfs, at);
    const auto there = route ? route->world_tile(0, 0) : nullptr;
    std::string out;
    if (there)
        for (const auto& o : there->objects) out += std::to_string(o.uid) + " " + utf8(o.shape_file) + " " + std::to_string(o.position.x) + "\n";
    return out;
}

void move_checks(const fs::path& work) {
    const auto p = make_project(work / path("Перенос"), "Move_test");
    const auto output = work / "built";
    const auto was = picture_of(p.root);
    const auto route = built(p, output);
    check(std::count(route.begin(), route.end(), '\n') == 4, "four placements built:\n" + route);
    std::string error;
    const auto changes = [](const project::MovePlan& plan) {
        std::set<std::string> lines;
        for (const auto& c : plan.changes) lines.insert(project::shown_name(c.file) + " " + std::to_string(c.references) + "\n");
        std::string out;
        for (const auto& line : lines) out += line;
        return out;
    };
    const auto there_and_back = [&](const std::string& what, const std::vector<project::FileMove>& moves, const std::string& rewritten, const std::map<std::string, std::string>& used,
                                    const bool same_route) {
        const auto plan = project::plan_move(p, moves, options());
        check(plan.ok(), what + ": planned: " + plan.error);
        expect(changes(plan), rewritten, what + ": the files rewritten");
        check(project::apply_move(p, plan, error), what + ": done: " + error);
        const auto all = references_of(p);
        check(all && all->missing() == 0, what + ": every name leads somewhere");
        if (all)
            for (const auto& [file, by] : used) expect(users(*all, file), by, what + ": who uses " + file);
        const auto now = built(p, output);
        check((now == route) == same_route && std::count(now.begin(), now.end(), '\n') == 4, what + ": the route built:\n" + now);
        const auto back = project::plan_back(p, plan);
        check(back.ok() && project::apply_move(p, back, error), what + ": back: " + back.error + error);
        expect_same(was, p.root, what + ": taken back");
        check(built(p, output) == route, what + ": the route as it was");
    };
    const std::string old_lamp = "Улица/Старый фонарь.prefab.json5";
    there_and_back("a prefab renamed", {{lamp, old_lamp}}, yard + " 1\n" + tile + " 1\n",
                   {{old_lamp, yard + ": 22 Фонарь двора Prefab: " + old_lamp + "\n" + tile + ": 501 Фонарь Prefab: " + old_lamp + "\n"}, {lamp, ""}}, true);
    there_and_back("the folder of them", {{"Prefabs", "Префабы/Все"}}, tile + " 2\nПрефабы/Все/Двор.prefab.json5 1\n",
                   {{"Префабы/Все/Двор.prefab.json5", tile + ": 500 Двор 1 Prefab: Префабы\\Все\\Двор.prefab.json5\n"}}, true);
    there_and_back("a prefab's model", {{"SHAPES/лампа.s", "SHAPES/Старые/лампа 1.s"}}, lamp + " 1\n",
                   {{"SHAPES/Старые/лампа 1.s", lamp + ": 11 Столб Model: Старые/лампа 1.s\n"}}, false);
    there_and_back("a model one copy has", {{"SHAPES/новая.s", "SHAPES/своя.s"}, {"TEXTURES/oak.png", "TEXTURES/дуб.png"}}, tile + " 2\n",
                   {{"SHAPES/своя.s", tile + ": 500 Двор 1 Model: своя.s\n"}, {"TEXTURES/дуб.png", tile + ": 500 Двор 1 Forest: дуб.png\n"}}, false);

    // Its ending says what it is.
    for (const char* to : {"Prefabs/Фонарь.json5", "Prefabs/Фонарь.scene.json5", "Prefabs/Фонарь.material.json5"}) {
        const auto plan = project::plan_move(p, {{lamp, to}}, options());
        check(!plan.ok() && plan.error.find(".prefab.json5") != std::string::npos, std::string(to) + ": refused: " + plan.error);
    }
    check(project::plan_move(p, {{lamp, "Prefabs/Ф.PREFAB.json5"}}, options()).ok(), "in another case it is the same");

    // Moved in Explorer: the build knows it by its bytes, the references follow when that is agreed to.
    fs::create_directories(p.content() / path("Улица"));
    fs::rename(p.content() / path(lamp), p.content() / path(old_lamp));
    const auto report = project::build_project(p, {.output = output, .jobs = 2, .version = "test"});
    check(std::find(report.moved.begin(), report.moved.end(), project::MovedOutside{.from = lamp, .to = {old_lamp}}) != report.moved.end() && report.failed == 2,
          "moved by hand: known, the prefab and the scene naming it fail: " + std::to_string(report.failed));
    const auto fix = project::plan_move(p, {{lamp, old_lamp}}, options(true));
    check(fix.ok() && project::apply_move(p, fix, error), "the references led there: " + fix.error + error);
    check(built(p, output) == route, "and the route is as it was");
}

struct Editor {
    ProjectWork work;
    World world;
    TerrainTools terrain;
    TrackTools track;
    AssetLinks links;
    AssetMoves moves;
    std::shared_ptr<const core::Vfs> vfs;
    std::size_t told = 0; // placements the game was told of

    void frame() {
        work.update();
        links.update({.work = &work, .world = &world, .ground = &terrain.tiles(), .vfs = vfs});
        moves.update({.work = &work, .world = &world, .terrain = &terrain, .track = &track, .links = &links, .vfs = vfs});
        told += world.take_changes().size();
    }
    void settle() {
        for (int i = 0; i < 4000 && work.building(); ++i) {
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        frame();
        check(!work.building(), "the build ends");
    }
    // Shown, then done: false with `error`, or with what it would not do.
    bool move(const std::vector<project::FileMove>& files, std::string& error, std::string* unsaved = nullptr) {
        const AssetMoves::Request request{.moves = files};
        std::optional<AssetMoves::Preview> out;
        moves.plan(request, [&](AssetMoves::Preview p) { out = std::move(p); });
        for (int i = 0; i < 4000 && !out; ++i) {
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(out.has_value(), "worked out");
        if (!out) return false;
        if (unsaved)
            for (const auto& [file, n] : out->unsaved) *unsaved += file + " " + std::to_string(n) + "\n";
        error = out->plan.error;
        const bool done = out->plan.ok() && moves.apply(request, out->plan, error);
        settle();
        return done;
    }
    bool undo() {
        const bool done = world.undo().undo();
        settle();
        return done;
    }
    bool redo() {
        const bool done = world.undo().redo();
        settle();
        return done;
    }
    // The prefab a copy names, its parts: "model at x" each.
    std::string copy(const ObjectKey& key) {
        const auto* object = world.find(key);
        const auto* prefab = object ? object->get<scene::Prefab>() : nullptr;
        if (!prefab) return "(none)";
        std::string out = prefab->file.path + ":";
        std::vector<const scene::Object*> stack(object->children().rbegin(), object->children().rend());
        while (!stack.empty()) {
            const auto* one = stack.back();
            stack.pop_back();
            if (const auto* m = one->get<scene::Model>()) out += " " + m->file.path + " at " + std::to_string(std::lround(scene::world_pose(*one).position.x));
            stack.insert(stack.end(), one->children().rbegin(), one->children().rend());
        }
        return out;
    }
    std::set<scene::ObjectId> ids(const SceneKey& key) {
        std::set<scene::ObjectId> out;
        if (const auto* s = world.scene(key))
            for (const auto* object : s->ordered()) out.insert(object->id());
        return out;
    }
};

// A folder of prefabs moved in the editor: the models in it and the drop
// folder there go with it, an edit of a prefab not saved stays not saved and
// is the file's under its new name; taken back and done again. And one
// prefab moved alone: the game goes on being told of edits at once.
void folder_checks(const fs::path& work) {
    auto p = make_project(work / path("Папка"), "Folder_test");
    const std::string hut = "Prefabs/Домик.prefab.json5", street = "Улица/Сборные", hut_there = street + "/Домик.prefab.json5";
    const auto hut_text = [](const std::string& model_file, const double x) {
        scene::Scene s;
        auto& o = s.create("Домик", nullptr, 31);
        o.transform().position.x = x;
        o.add<scene::Model>().file.path = model_file;
        o.add<assets::MstsObject>().kind = formats::WorldObjectKind::static_object;
        return scene::save_scene(s);
    };
    write(p.content() / "Prefabs" / path("Модели") / path("домик.s"), shape());
    write(p.content() / path(hut), hut_text("Prefabs/Модели/домик.s", 0.0));
    std::string error;
    p.drop_folders["models"] = "Content/Prefabs/Модели";
    check(project::save_project(p, error), "the project saved: " + error);
    const auto output = work / "inst" / "ROUTES_OPENRTS" / "Folder_test";
    (void)built(p, output);
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(output, {.mount_point = *core::VirtualPath::parse("ROUTES/Folder_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Folder_test"));
    check(content != nullptr, "the built route opens");
    Editor e;
    e.vfs = vfs;
    e.work.set_installation(work / "inst");
    e.work.auto_build = false;
    check(e.work.open(p.root, error), "the project opens: " + error);
    check(e.world.attach(p, content, error), "the world attaches: " + error);
    auto& world = e.world;
    const ObjectKey yard_copy{SceneKey::tile(0, 0), 500}, lamp_copy{SceneKey::tile(0, 0), 501};
    const auto hut_copy = world.create_prefab_copy(hut, {.tile_x = 0, .tile_z = 0, .position = {200.0, 0.0, 0.0}}, "дом", error);
    check(hut_copy && world.save(error) && world.unsaved().empty(), "a copy of the hut saved: " + error);
    if (!hut_copy) return;
    const auto was = picture_of(p.root);
    const auto drop_folder = [&] {
        const auto now = project::load_project(p.root, error);
        const auto at = now ? now->drop_folders.at("models") : error;
        check(at == e.work.project()->drop_folders.at("models"), "the drop folder is the same on the disk and in the editor");
        return at;
    };

    // The hut's prefab edited, not saved, and closed.
    const auto lift = [&](const std::string& name, const scene::ObjectId id, const double by) {
        const ObjectKey own{world.prefab_scene(name), id};
        world.touch(own);
        auto* object = world.find(own);
        check(object != nullptr, name + ": its object");
        if (!object) return;
        object->transform().position.x += by;
        world.changed(own.scene);
        world.commit("Move");
    };
    lift(hut, 31, 5.0);
    check(e.copy(*hut_copy) == hut + ": Prefabs/Модели/домик.s at 205" && world.unsaved() == std::vector{world.prefab_scene(hut)}, "edited, not saved: " + e.copy(*hut_copy));
    const auto there = [&](const std::string& when, const bool saved) {
        check(e.copy(*hut_copy) == hut_there + ": " + street + "/Модели/домик.s at 205", when + ": the hut: " + e.copy(*hut_copy));
        check(e.copy(yard_copy) == "Улица\\Сборные\\Двор.prefab.json5: скамья.s at 100 новая.s at 103" && e.copy(lamp_copy) == street + "/Фонарь.prefab.json5: лампа.s at 50",
              when + ": the others, one in another: " + e.copy(yard_copy) + "; " + e.copy(lamp_copy));
        check(!fs::exists(p.content() / "Prefabs") && fs::exists(p.content() / path(street) / path("Модели") / path("домик.s")), when + ": the folder went whole");
        check(drop_folder() == "Content/" + street + "/Модели", when + ": the drop folder: " + drop_folder());
        check(read(p.content() / path(hut_there)) == hut_text(street + "/Модели/домик.s", saved ? 5.0 : 0.0), when + ": the hut's file: " + read(p.content() / path(hut_there)));
        const auto all = references_of(p);
        check(all && all->missing() == 0 && all->used_by(hut_there).size() == 1 && all->used_by(street + "/Модели/домик.s").size() == 1, when + ": every name leads somewhere");
    };
    check(e.move({{"Prefabs", street}}, error), "the folder moved: " + error);
    there("moved", false);
    check(world.unsaved() == std::vector{world.prefab_scene(hut_there)}, "the edit is not saved yet");
    check(e.undo(), "the move undone");
    check(e.copy(*hut_copy) == hut + ": Prefabs/Модели/домик.s at 205" && drop_folder() == "Content/Prefabs/Модели", "undone: " + e.copy(*hut_copy));
    expect_same(was, p.root, "the folder's move undone, the edit not saved");
    check(e.redo(), "done again");
    there("done again", false);
    check(world.save(error) && world.unsaved().empty(), "saved: " + error);
    there("saved", true);
    // Taken back after a save: the edit stays, the names are as they were.
    check(e.undo() && e.copy(*hut_copy) == hut + ": Prefabs/Модели/домик.s at 205", "undone after a save: " + e.copy(*hut_copy));
    check(world.save(error) && read(p.content() / path(hut)) == hut_text("Prefabs/Модели/домик.s", 5.0), "its file under the old name has the edit: " + read(p.content() / path(hut)));
    check(e.undo() && e.copy(*hut_copy) == hut + ": Prefabs/Модели/домик.s at 200" && world.save(error), "the edit undone too: " + e.copy(*hut_copy));
    expect_same(was, p.root, "all of it undone and saved");

    // A prefab alone has nothing built to wait for.
    check(e.move({{lamp, "Prefabs/Лампа.prefab.json5"}}, error), "a prefab alone moved: " + error);
    e.told = 0;
    lift("Prefabs/Лампа.prefab.json5", 11, 1.0);
    const auto began = std::chrono::steady_clock::now();
    while (e.told == 0 && std::chrono::steady_clock::now() - began < std::chrono::seconds(10)) {
        e.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    check(e.told > 0 && e.copy(lamp_copy) == "Prefabs/Лампа.prefab.json5: лампа.s at 51", "the game is told of the next edit: " + std::to_string(e.told) + "; " + e.copy(lamp_copy));
    e.work.close();
}

void editor_checks(const fs::path& work) {
    const auto p = make_project(work / path("Редактор"), "Editor_test");
    const auto output = work / "inst" / "ROUTES_OPENRTS" / "Editor_test";
    std::string error;
    (void)built(p, output);
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(output, {.mount_point = *core::VirtualPath::parse("ROUTES/Editor_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Editor_test"));
    check(content != nullptr, "the built route opens");
    Editor e;
    e.vfs = vfs;
    e.work.set_installation(work / "inst");
    e.work.auto_build = false;
    check(e.work.open(p.root, error), "the project opens: " + error);
    check(e.world.attach(p, content, error), "the world attaches: " + error);
    auto& world = e.world;
    const auto here = SceneKey::tile(0, 0), next = SceneKey::tile(1, 0);
    const ObjectKey first{here, 500}, second{here, 501};
    const auto at = [](const double x) { return RoutePose{.tile_x = 1, .tile_z = 0, .position = {x, 0.0, 0.0}}; };

    // A copy saved, one not saved; the yard's copies stay in their tile, not changed.
    const auto saved = world.create_prefab_copy(lamp, at(10.0), "saved", error);
    check(saved && world.save(error) && world.unsaved().empty(), "a copy saved: " + error);
    const auto fresh = world.create_prefab_copy(lamp, at(20.0), "not saved", error);
    check(fresh && world.unsaved().size() == 1, "another one not saved: " + error);
    if (!saved || !fresh) return;
    const auto parts = e.ids(here), others = e.ids(next);
    check(e.copy(first) == "prefabs\\ДВОР.prefab.json5: скамья.s at 100 новая.s at 103" && e.copy(second) == lamp + ": лампа.s at 50", "the copies: " + e.copy(first) + "; " + e.copy(second));
    check(world.prefab_path(world.prefab_scene("PREFABS\\двор.prefab.json5")) == yard, "a prefab goes by its file's name, whatever the scene's letters are");
    const auto was = picture_of(p.root);

    // The lamp's prefab open, away from every copy: the editor's own is shown.
    check(world.open_prefab(lamp, std::nullopt, at(500.0), error) && world.open_prefab(), "it opens: " + error);
    const std::string moved = "Улица/Лампа.prefab.json5";
    const auto all_named = [&](const std::string& name, const std::string& when) {
        check(e.copy(second) == name + ": лампа.s at 50" && e.copy(*saved) == name + ": лампа.s at 10" && e.copy(*fresh) == name + ": лампа.s at 20",
              when + ": the copies: " + e.copy(second) + "; " + e.copy(*saved) + "; " + e.copy(*fresh));
        check(e.copy(first) == "prefabs\\ДВОР.prefab.json5: скамья.s at 100 новая.s at 103", when + ": the yard: " + e.copy(first));
        check(e.ids(here) == parts, when + ": the parts are the same objects");
        check(world.unsaved().size() == 1 && world.unsaved().front() == next, when + ": saved and not, as before");
        const auto open = world.open_prefab();
        check(open && world.prefab_path(*open) == name, when + ": the prefab open stays open: " + (open ? world.prefab_path(*open) : std::string("closed")));
        check(world.prefab_problem(name).empty() && !world.prefab_problem(name == lamp ? moved : lamp).empty(), when + ": the one name is there, the other is not");
    };
    std::string unsaved;
    check(e.move({{lamp, moved}}, error, &unsaved), "renamed: " + error);
    expect(unsaved, "Scenes/tiles/1_0.scene.json5 2\n", "told: the names in the scene not saved");
    all_named(moved, "renamed");
    // An object of it changed under the new name: every copy follows.
    const auto lift = [&](const double by) {
        const ObjectKey own{world.prefab_scene(moved), 11};
        world.touch(own);
        world.find(own)->transform().position.x += by;
        world.changed(own.scene);
        world.commit("Move");
    };
    lift(5.0);
    check(e.copy(second) == moved + ": лампа.s at 55" && e.copy(first) == "prefabs\\ДВОР.prefab.json5: скамья.s at 100 новая.s at 108", "edited after it: " + e.copy(second) + "; " + e.copy(first));
    check(e.undo(), "the edit undone");
    // Edited there and back, it counts as not saved: written as it was.
    check(e.copy(second) == moved + ": лампа.s at 50", "the edit undone: " + e.copy(second));
    check(e.undo(), "the move undone: " + (e.work.log.empty() ? std::string() : e.work.log.back()));
    expect_same(was, p.root, "undone");
    {
        const auto now = world.unsaved();
        check(e.copy(*fresh) == lamp + ": лампа.s at 20" && e.copy(second) == lamp + ": лампа.s at 50" && now.size() == 2, "undone in memory: " + e.copy(*fresh) + "; " + e.copy(second));
    }
    check(e.redo() && e.copy(*fresh) == moved + ": лампа.s at 20" && fs::exists(p.content() / path(moved)) && !fs::exists(p.content() / path(lamp)), "done again: " + e.copy(*fresh));
    // Saved under the new names, then undone all the same.
    check(world.save(error), "saved: " + error);
    check(read(p.scenes() / "tiles" / "1_0.scene.json5").find("Фонарь") == std::string::npos && read(p.content() / path(yard)).find(moved) != std::string::npos, "saved with the new name");
    check(picture_of(p.root).contains("Content/" + yard), "a file saved keeps its name to the letter");
    check(e.undo() && e.copy(*saved) == lamp + ": лампа.s at 10" && read(p.scenes() / "tiles" / "1_0.scene.json5").find("Улица") == std::string::npos
              && fs::exists(p.content() / path(lamp)) && !fs::exists(p.content() / path(moved)),
          "undone after a save: " + e.copy(*saved));
    world.close_prefab();
    check(!world.open_prefab() && e.ids(next) == others, "closed: nothing of the editor's own is left");

    // A model of a prefab, and one a copy alone has: the parts follow.
    check(e.move({{"SHAPES/лампа.s", "SHAPES/Старые/лампа.s"}, {"SHAPES/новая.s", "SHAPES/своя.s"}}, error), "models renamed: " + error);
    check(e.copy(second) == lamp + ": Старые/лампа.s at 50" && e.copy(first) == "prefabs\\ДВОР.prefab.json5: скамья.s at 100 своя.s at 103",
          "the parts have the new names: " + e.copy(second) + "; " + e.copy(first));
    check(world.prefab_changes(first).size() == 3, "the copy's own changes are the same ones: " + std::to_string(world.prefab_changes(first).size()));
    check(e.undo() && e.copy(second) == lamp + ": лампа.s at 50" && e.copy(first) == "prefabs\\ДВОР.prefab.json5: скамья.s at 100 новая.s at 103", "undone: " + e.copy(first));

    // One name used twice: made, renamed, another made under the name it had;
    // all of it undone and done again, saved between.
    const std::string b = "Prefabs/B.prefab.json5", c = "Prefabs/C.prefab.json5";
    const auto on_disk = [&](const std::string& name) { return fs::exists(p.content() / path(name)); };
    const auto made_of = [&](const std::string& file, const double x, const std::string& name) {
        const auto object = world.create_model(file, at(x), "one", error);
        const auto copy = object ? world.make_prefab(std::span(&*object, 1), name, error) : std::nullopt;
        check(copy.has_value(), name + " made: " + error);
        return copy.value_or(ObjectKey{});
    };
    const auto one = made_of("скамья.s", 200.0, b);
    check(e.move({{b, c}}, error), "renamed: " + error);
    const auto two = made_of("лампа.s", 210.0, b);
    const auto both = [&](const std::string& when) {
        check(e.copy(one) == c + ": скамья.s at 200" && e.copy(two) == b + ": лампа.s at 210" && on_disk(b) && on_disk(c), when + ": both there: " + e.copy(one) + "; " + e.copy(two));
    };
    both("made");
    for (const bool save_between : {false, true}) {
        const std::string when = save_between ? "saved between" : "not saved";
        if (save_between) check(world.save(error), "saved: " + error);
        check(e.undo() && e.undo(), when + ": the second making and its model's placing undone");
        check(on_disk(b) == save_between, when + ": its file " + (save_between ? "waits for the next save" : "goes"));
        if (save_between) {
            // It is there: the first may not come back over it.
            check(!e.undo() && e.copy(one) == c + ": скамья.s at 200", when + ": the name is taken: the move stays");
            check(project::remove_file(p.content() / path(b)), "deleted by hand, before the save would");
        }
        check(e.undo(), when + ": the move undone");
        check(e.copy(one) == b + ": скамья.s at 200" && on_disk(b) && !on_disk(c), when + ": the first has its name back: " + e.copy(one));
        check(world.save(error) && on_disk(b) && world.prefab_problem(b).empty(), when + ": saving does not take its file for the other's");
        check(e.redo() && e.redo() && e.redo(), when + ": done again");
        both(when + ", done again");
        check(world.save(error), "saved: " + error);
        both(when + ", saved");
    }

    // Its making undone after a save, its file still there; renamed, it is wanted.
    const std::string d = "Prefabs/D.prefab.json5", f = "Prefabs/F.prefab.json5";
    (void)made_of("скамья.s", 300.0, d);
    check(world.save(error) && e.undo() && on_disk(d), "undone after a save: the file waits");
    check(e.move({{d, f}}, error), "renamed: " + error);
    check(world.save(error) && on_disk(f) && !on_disk(d) && world.prefab_objects(f)->parts.size() == 1, "renamed after its making was undone: it stays, as its file has it");

    // Names typed in other letters than the folders have: the disk's count.
    const auto own_name = [&](const std::string& name) { return world.prefab_path(world.prefab_scene(name)); };
    const auto lower = made_of("скамья.s", 400.0, "prefabs\\G.prefab.json5");
    check(own_name("PREFABS/g.prefab.json5") == "Prefabs/G.prefab.json5" && e.copy(lower) == "Prefabs/G.prefab.json5: скамья.s at 400", "made: " + own_name("prefabs/G.prefab.json5"));
    check(e.move({{"prefabs/g.prefab.json5", "shapes/G.prefab.json5"}}, error) && own_name("shapes/G.prefab.json5") == "SHAPES/G.prefab.json5", "renamed: " + error);
    check(e.move({{"SHAPES/G.prefab.json5", "Prefabs/H.prefab.json5"}}, error) && e.copy(lower) == "Prefabs/H.prefab.json5: скамья.s at 400", "and again: " + error + " " + e.copy(lower));
    check(e.undo() && e.undo() && own_name("prefabs/g.prefab.json5") == "Prefabs/G.prefab.json5" && on_disk("Prefabs/G.prefab.json5"), "both undone: " + e.copy(lower));

#ifdef _WIN32
    // Its file read by another thread or program at that very moment (the
    // references' own thread does): waited for, not given up.
    {
        const std::string k = "Prefabs/K.prefab.json5";
        (void)made_of("скамья.s", 500.0, k);
        const auto held_for_a_moment = [&] {
            const HANDLE file = CreateFileW((p.content() / path(k)).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            check(file != INVALID_HANDLE_VALUE, "held");
            return std::jthread([file] {
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CloseHandle(file);
            });
        };
        {
            const auto holding = held_for_a_moment();
            check(world.undo().undo() && !on_disk(k), "the making undone: its held file goes");
        }
        check(world.undo().redo() && on_disk(k), "made again");
        const auto scene = world.prefab_scene(k);
        const auto* own = world.scene(scene);
        check(own && own->size() == 1, "its object");
        if (own && own->size() == 1) world.rename({scene, own->ordered().front()->id()}, "Другое имя");
        const auto holding = held_for_a_moment();
        check(world.save(error) && read(p.content() / path(k)).find("Другое имя") != std::string::npos, "saved over the held file: " + error);
    }
#endif
    e.work.close();
}

} // namespace

int main() {
    ui::set_ui_language(ui::UiLanguage::english);
    const auto work = tests::test_temp_folder("openrts-prefab-links");
    std::error_code ec;
    fs::remove_all(work, ec);
    reference_checks(work);
    move_checks(work);
    ImGui::CreateContext();
    editor_checks(work);
    folder_checks(work);
    ImGui::DestroyContext();
    fs::remove_all(work, ec);
    if (failures == 0) std::cout << "prefab links: ok\n";
    return failures == 0 ? 0 : 1;
}
