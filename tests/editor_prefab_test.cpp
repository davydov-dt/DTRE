// Prefabs in the map editor (docs/scene.md, "Prefabs"; editor/world.hpp,
// editor/src/prefab_ui.cpp): objects made a prefab, its copies placed and
// moved as one, a part edited in one copy alone, the prefab opened and
// edited (every copy follows), a copy's changes applied and taken back, a
// prefab in a prefab, each step undone and redone; what is saved, read again
// and built the same as what the editor showed. Then the windows and the
// MCP tool over it, drawn without a screen. Then what may go wrong: a sick
// prefab inside one, one put inside itself, a file held by another program
// at the save, one file by two names, objects regrouped, taken from a group
// that is off, edited where the prefab is open, a name in no UTF-8, hundreds
// of prefabs one inside another.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <share.h>
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include "fill_row.hpp"
#include "objects.hpp"

using namespace openrts;
namespace fs = std::filesystem;
using editor::ObjectKey;
using editor::RoutePose;
using editor::SceneKey;
using ui::tr;
using ui::trf;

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

std::string read(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)), {});
}

bool close_to(const glm::dvec3& a, const glm::dvec3& b, const double by = 1e-3) { return glm::length(a - b) < by; }

// What the game has, by the changes it was given: (tile, UiD) -> placement.
struct Game {
    std::map<std::tuple<std::int32_t, std::int32_t, std::uint32_t>, formats::WorldObjectPlacement> objects;

    // How many changes came.
    std::size_t take(editor::World& world) {
        const auto changes = world.take_changes();
        for (const auto& c : changes) {
            const std::tuple key{c.tile_x, c.tile_z, c.uid};
            if (c.placement) objects.insert_or_assign(key, *c.placement);
            else objects.erase(key);
        }
        return changes.size();
    }
    // Those of a model, west to east.
    [[nodiscard]] std::vector<glm::dvec3> places(const std::string& shape) const {
        std::vector<glm::dvec3> out;
        for (const auto& [key, p] : objects)
            if (p.shape_file == fs::path(shape)) out.push_back({std::get<0>(key) * 2048.0 + p.position.x, p.position.y, std::get<1>(key) * 2048.0 + p.position.z});
        std::sort(out.begin(), out.end(), [](const glm::dvec3& a, const glm::dvec3& b) { return std::tuple(a.x, a.z, a.y) < std::tuple(b.x, b.z, b.y); });
        return out;
    }
    [[nodiscard]] bool has(const std::string& shape, const glm::dvec3& at) const {
        const auto all = places(shape);
        return std::any_of(all.begin(), all.end(), [&](const glm::dvec3& place) { return close_to(place, at); });
    }
};

std::string text_of(const std::vector<glm::dvec3>& places) {
    std::string out;
    for (const auto& p : places) out += "(" + std::to_string(p.x) + ", " + std::to_string(p.y) + ", " + std::to_string(p.z) + ") ";
    return out;
}

// The copy's parts (and what stands under it by hand), by their label.
std::optional<ObjectKey> under(editor::World& world, const ObjectKey& copy, const std::string& label) {
    const auto* object = world.find(copy);
    std::vector<const scene::Object*> stack;
    if (object) stack.assign(object->children().begin(), object->children().end());
    while (!stack.empty()) {
        const auto* one = stack.back();
        stack.pop_back();
        if (editor::World::label(*one) == label) return ObjectKey{copy.scene, one->id()};
        stack.insert(stack.end(), one->children().begin(), one->children().end());
    }
    return std::nullopt;
}

std::optional<ObjectKey> root_named(editor::World& world, const SceneKey& key, const std::string& label) {
    if (const auto* s = world.scene(key))
        for (const auto* object : s->ordered())
            if (editor::World::label(*object) == label) return ObjectKey{key, object->id()};
    return std::nullopt;
}

void move_by(editor::World& world, const ObjectKey& key, const glm::dvec3& by, const std::string& step = "Move") {
    world.touch(key);
    if (auto pose = world.route_pose(key)) {
        pose->position += by;
        world.set_route_pose(key, *pose);
    }
    world.commit(step);
}

// An object of a prefab's own scene (no prefab is open: it has no place on
// the route).
void move_by_scene(editor::World& world, const ObjectKey& key, const glm::dvec3& by) {
    world.touch(key);
    world.find(key)->transform().position += by;
    world.changed(key.scene);
    world.commit("Move");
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
    if (error) *error = !result || (result->find("isError") && result->find("isError")->boolean);
    const auto* content = result ? result->find("content") : nullptr;
    if (!content || !content->is_array() || content->items.empty()) return {};
    const auto* text = content->items[0].find("text");
    return text && text->is_string() ? text->string : std::string();
}

std::string key_text(editor::World& world, const ObjectKey& key) {
    std::string out = "{";
    if (key.scene.prefab) out += "\"prefab\":\"" + world.prefab_path(key.scene) + "\",";
    else out += "\"tile_x\":" + std::to_string(key.scene.tile_x) + ",\"tile_z\":" + std::to_string(key.scene.tile_z) + ",";
    return out + "\"id\":" + std::to_string(key.id) + "}";
}

// How long `what` takes (milliseconds, the mean of `times`), printed; far
// above what it should take: failed.
template <class What>
void timed(const char* name, const double at_most, const int times, What&& what) {
    const auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < times; ++i) what();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count() / times;
    std::printf("  %-52s %8.2f ms\n", name, ms);
    check(ms < at_most, std::string(name) + ": " + std::to_string(ms) + " ms");
}

// Two thousand copies of a prefab of ten objects in one tile: opening and
// editing it stays quick. (The bounds are loose: another machine, other
// tests beside it.)
void many(const fs::path& work) {
    constexpr int copies = 2000, parts = 10;
    std::string error;
    const auto made = project::create_project(work / "many", "Many", "Many_test", error);
    check(made.has_value(), "a project of many copies: " + error);
    if (!made) return;
    write(made->content() / "Many_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Many_test ) )\n");
    const std::string prefab = "Prefabs/ten.prefab.json5";
    const auto tile = SceneKey::tile(0, 0);
    {
        scene::Scene ten;
        for (int i = 0; i < parts; ++i) {
            auto& object = ten.create("Part " + std::to_string(i));
            object.transform().position = {i % 5 * 2.0, 0.0, i / 5 * 3.0};
            object.add<scene::Model>().file.path = "SHAPES/m" + std::to_string(i) + ".s";
            object.add<assets::MstsObject>().kind = formats::WorldObjectKind::static_object;
        }
        write(made->content() / "Prefabs" / "ten.prefab.json5", scene::save_scene(ten));
        scene::Scene full;
        for (int i = 0; i < copies; ++i) {
            auto& object = full.create({});
            object.transform().position = {i % 50 * 20.0 - 500.0, 0.0, i / 50 * 20.0 - 400.0};
            object.add<scene::Prefab>().file.path = prefab;
        }
        write(made->scenes() / "tiles" / assets::tile_scene_name(0, 0), scene::save_scene(full));
    }
    std::printf("%d copies of a prefab of %d objects in one tile:\n", copies, parts);
    const auto out = work / "out" / "Many_test";
    timed("built", 20000.0, 1, [&] {
        const auto built = project::build_project(*made, {.output = out, .jobs = 2, .version = "test"});
        check(built.ok() && built.failed == 0, "many copies build: " + built.error);
    });
    core::Vfs vfs;
    vfs.mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Many_test")});
    vfs.build_index();
    const auto content = assets::RouteContent::open(vfs, *core::VirtualPath::parse("ROUTES/Many_test"));
    check(content != nullptr, "the built route opens");
    if (!content) return;
    timed("the built tile read by the game", 5000.0, 1, [&] {
        const auto built = content->world_tile(0, 0);
        check(built && built->objects.size() == copies * parts, "every object is in the built tile");
    });
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1600.0f, 900.0f};
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    {
        editor::ObjectsEditor objects;
        editor::FrameState frame;
        frame.route_content = content;
        editor::Snapping snap;
        std::vector<editor::PickedObject> under_mouse;
        editor::Bridge bridge;
        bridge.pick = [&](float, float, float, float, const editor::PickReply reply) { reply({.done = true, .objects = under_mouse, .ground = false}); };
        std::size_t told = 0;
        bool held = false; // something is dragged: its step stays open
        const auto draw = [&] {
            ImGui::NewFrame();
            if (held) ImGui::SetActiveID(ImGui::GetID("held"), ImGui::GetCurrentWindow());
            objects.update({.frame = &frame, .bridge = &bridge, .project = &*made, .snap = &snap});
            ImGui::SetNextWindowPos({0.0f, 0.0f});
            ImGui::SetNextWindowSize({400.0f, 860.0f});
            ImGui::Begin("###inspector_tree");
            ImGui::End();
            ImGui::SetNextWindowPos({1000.0f, 0.0f});
            ImGui::SetNextWindowSize({460.0f, 860.0f});
            ImGui::Begin("###inspector_properties");
            ImGui::End();
            objects.draw_windows();
            ImGui::Render();
        };
        auto& world = objects.world();
        const auto flush = [&] { told = world.take_changes().size(); };
        timed("the first frame", 5000.0, 1, draw);
        check(objects.active(), "the objects editor attaches: " + objects.why_off());
        if (!objects.active()) {
            ImGui::DestroyContext();
            return;
        }
        timed("the tile read with every copy's parts", 5000.0, 1, [&] { check(world.scene(tile)->size() == copies * (1 + parts), "all there"); });
        std::vector<ObjectKey> all;
        for (const auto* object : world.scene(tile)->ordered())
            if (!object->get<scene::PrefabPart>()) all.push_back({tile, object->id()});
        check(all.size() == copies, "every copy is there");
        if (all.size() != copies) {
            ImGui::DestroyContext();
            return;
        }
        flush();
        check(told == 0, "opened: the game is told nothing");

        // One of them dragged, a frame at a time, its row in the Hierarchy
        // in sight.
        const auto one = all[copies / 2];
        const auto part = world.game_ref(ObjectKey{tile, world.find(one)->children().front()->id()});
        if (part) under_mouse = {{part->tile_x, part->tile_z, part->uid}};
        objects.pick_and_choose(0.5f, 0.5f, 0.5f, 0.5f, editor::ChooseMode::replace, false, {});
        check(world.choice() == std::vector{one}, "one chosen by a click");
        timed("the frame after a click on one", 500.0, 1, draw);
        timed("a frame with one chosen", 100.0, 60, draw);
        const auto drag = [&](const std::vector<ObjectKey>& keys, const double by) {
            for (const auto& key : keys) {
                world.touch(key);
                auto pose = *world.route_pose(key);
                pose.position.x += by;
                world.set_route_pose(key, pose);
                world.changed(key.scene);
            }
            flush();
        };
        timed("the first move of a drag of one", 1000.0, 1, [&] { drag({one}, 0.01); });
        timed("a move of it, told to the game", 20.0, 60, [&] { drag({one}, 0.01); });
        check(told == parts, "a move tells the game this copy's objects alone: " + std::to_string(told));
        held = true;
        timed("a move of it and a frame of the windows", 100.0, 60, [&] {
            drag({one}, 0.01);
            draw();
        });
        held = false;
        ImGui::ClearActiveID();
        check(world.stepping(), "one step all the while");
        timed("its end", 1000.0, 1, [&] {
            world.commit("Move");
            flush();
        });
        check(told == parts, "and once more at the end: " + std::to_string(told));
        timed("undone", 1000.0, 1, [&] {
            world.undo().undo();
            flush();
        });
        check(told == parts, "the game follows the undo");

        // The prefab opened at it, an object of it dragged: every copy
        // follows at the end.
        timed("the prefab opened", 2000.0, 1, [&] {
            check(world.open_prefab(prefab, one, std::nullopt, error), "opened: " + error);
            flush();
        });
        const auto own = root_named(world, world.prefab_scene(prefab), "Part 3");
        check(own.has_value(), "its object");
        if (own) {
            drag({*own}, 0.01);
            timed("a move of its object, told to the game", 20.0, 60, [&] { drag({*own}, 0.01); });
            check(told == 1, "a move shows in the open copy alone: " + std::to_string(told));
            timed("its end: every copy follows", 3000.0, 1, [&] {
                world.commit("Move");
                flush();
            });
            check(told == copies, "the object in every copy: " + std::to_string(told));
            timed("undone", 3000.0, 1, [&] {
                world.undo().undo();
                flush();
            });
            check(told == copies, "and back: " + std::to_string(told));
        }
        world.close_prefab();
        flush();

        // Every copy chosen and moved.
        world.choose(all);
        timed("the frame after all are chosen", 2000.0, 1, draw);
        timed("the boxes round them all", 200.0, 10, [&] { check(objects.marks().size() == copies * (1 + parts), "every copy boxed"); });
        timed("a frame with all chosen", 500.0, 10, draw);
        timed("the first move of a drag of all", 5000.0, 1, [&] { drag(all, 0.01); });
        timed("a move of all, told to the game", 1000.0, 10, [&] { drag(all, 0.01); });
        check(told == copies * parts, "every object told: " + std::to_string(told));
        timed("its end", 5000.0, 1, [&] {
            world.commit("Move");
            flush();
        });
        timed("undone", 5000.0, 1, [&] {
            world.undo().undo();
            flush();
        });
        timed("saved", 5000.0, 1, [&] {
            world.touch(one);
            world.find(one)->name = "One";
            world.changed(tile);
            world.commit("Name");
            check(world.save(error), "saved: " + error);
        });
        objects.update({.frame = nullptr, .bridge = &bridge, .project = nullptr});
    }
    ImGui::DestroyContext();
}

// A small project of a test's own, its route built and open; the files the
// test writes afterwards are the project's.
struct Own {
    std::optional<project::Project> project;
    core::Vfs vfs;
    std::shared_ptr<assets::RouteContent> content;
    fs::path out;

    Own(const fs::path& work, const std::string& id) : out(work / "out" / id) {
        std::string error;
        project = project::create_project(work / id, id, id, error);
        check(project.has_value(), "a project " + id + ": " + error);
        if (!project) return;
        write(project->content() / (id + ".trk"), "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( " + id + " ) )\n");
        const auto built = build();
        check(built.ok(), id + " builds: " + built.error);
        vfs.mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/" + id)});
        vfs.build_index();
        content = assets::RouteContent::open(vfs, *core::VirtualPath::parse("ROUTES/" + id));
        check(content != nullptr, id + ": its route opens");
    }
    [[nodiscard]] project::BuildReport build() const { return project::build_project(*project, {.output = out, .jobs = 2, .version = "test"}); }
    [[nodiscard]] fs::path file(const std::string& name) const { return project->content() / "Prefabs" / (name + ".prefab.json5"); }
};

// A file as another program may hold it: it reads, nothing is put in its place.
struct Held {
    std::FILE* file = nullptr;
#ifdef _WIN32
    explicit Held(const fs::path& path) : file(_wfsopen(path.c_str(), L"rb", _SH_DENYWR)) { check(file != nullptr, "held"); }
#endif
    ~Held() { let_go(); }
    void let_go() {
        if (file) std::fclose(std::exchange(file, nullptr));
    }
};

std::string prefab_name_of(const std::string& name) { return "Prefabs/" + name + ".prefab.json5"; }

// A part given another model in its copy alone.
void own_model(editor::World& world, const ObjectKey& part, const std::string& file) {
    world.touch(part);
    if (auto* object = world.find(part)) object->get<scene::Model>()->file.path = file;
    world.changed(part.scene);
    world.commit("Another model");
}

std::string changes_text(editor::World& world, const ObjectKey& copy) {
    std::string out;
    for (const auto& change : world.prefab_changes(copy)) out += change.component + "." + change.field + "=" + core::json5::write(change.value) + " ";
    return out;
}

// A prefab whose inner one is gone opens and is put right; one is never put
// inside itself, whichever way is tried.
void sick_inside(const fs::path& work) {
    const Own own(work, "Sick_test");
    if (!own.content) return;
    const auto tile = SceneKey::tile(0, 0);
    std::string error;
    {
        editor::World world;
        check(world.attach(*own.project, own.content, error), "attaches: " + error);
        const auto a = world.create_model("SHAPES/a.s", {.position = {10.0, 0.0, 10.0}}, "A", error);
        const auto post = world.create_model("SHAPES/post.s", {.position = {20.0, 0.0, 10.0}}, "Post", error);
        const auto inner = world.make_prefab(std::vector{*a}, prefab_name_of("inner"), error);
        const auto outer = inner ? world.make_prefab(std::vector{*inner, *post}, prefab_name_of("outer"), error) : std::nullopt;
        check(outer.has_value() && world.save(error), "a prefab in a prefab: " + error);
        if (!outer) return;

        // The outer one into the copy inside it: refused, all as it was.
        check(world.open_prefab(prefab_name_of("outer"), outer, std::nullopt, error), "opened: " + error);
        const auto open = world.open_prefab().value_or(SceneKey{});
        const auto within = root_named(world, open, "inner");
        check(within.has_value(), "the inner copy");
        if (!within) return;
        const auto was = scene::save_scene(*world.scene(open));
        const auto steps = world.undo().size();
        const auto put = [&](const std::string& file) {
            world.touch(*within);
            world.find(*within)->get<scene::Prefab>()->file.path = file;
            world.changed(open);
            // (A frame between, as while it is typed.)
            (void)world.take_changes();
            return world.commit("The file");
        };
        for (const auto& name : {prefab_name_of("outer"), std::string("prefabs\\OUTER.prefab.json5"), std::string("Prefabs//outer.prefab.json5")}) {
            const bool done = put(name);
            const auto why = world.take_refusal();
            check(!done && why == trf("%s would be inside itself.", "outer") && world.take_refusal().empty(), "inside itself by its file: " + why);
            check(!world.stepping() && world.undo().size() == steps && scene::save_scene(*world.scene(open)) == was && world.prefab_problem(prefab_name_of("outer")).empty(),
                  "and nothing of it is left");
        }
        world.close_prefab();
        check(world.unsaved().empty() || (world.save(error) && !read(own.file("outer")).empty()), "saved: " + error);
        // Through one inside: the inner one holds the outer.
        const auto inner_scene = world.prefab_scene(prefab_name_of("inner"));
        const auto its_a = root_named(world, inner_scene, "A");
        check(its_a.has_value(), "the inner's own A");
        if (!its_a) return;
        world.touch(*its_a);
        world.find(*its_a)->add<scene::Prefab>().file.path = prefab_name_of("outer");
        world.changed(inner_scene);
        check(!world.commit("Put on") && !world.take_refusal().empty() && !world.find(*its_a)->get<scene::Prefab>(), "nor through another one, its component put on");
        // Pasted into a prefab's scene with none open (its object chosen).
        const auto text = world.copy(std::vector{*outer});
        world.choose(std::vector{*its_a});
        core::json5::Value list = *core::json5::parse(text).value;
        std::erase_if(list.members, [](const auto& m) { return m.first == "tile_x" || m.first == "tile_z"; });
        const auto size = world.scene(inner_scene)->size();
        error.clear();
        check(world.paste(core::json5::write(list), std::nullopt, error).empty() && !error.empty() && world.scene(inner_scene)->size() == size, "nor pasted: " + error);
        // Another prefab may be: one that is not there too (a mistyped name is seen at the copy).
        check(world.open_prefab(prefab_name_of("outer"), outer, std::nullopt, error) && put(prefab_name_of("nowhere")) && world.take_refusal().empty(), "another file is taken");
        world.undo().undo();
        world.close_prefab();
        world.detach();
    }
    // The inner one's file gone, by another program.
    fs::remove(own.file("inner"));
    editor::World world;
    check(world.attach(*own.project, own.content, error), "attaches again: " + error);
    const auto copy = root_named(world, tile, "outer");
    check(copy && world.prefab_problem(prefab_name_of("outer")).find("inner") != std::string::npos && world.prefab_unread(prefab_name_of("outer")).empty()
              && !world.prefab_unread(prefab_name_of("inner")).empty(),
          "the outer one: told of the inner, itself it reads");
    if (!copy) return;
    check(!world.open_prefab(prefab_name_of("inner"), std::nullopt, RoutePose{}, error) && !error.empty(), "the one gone does not open: " + error);
    check(world.open_prefab(prefab_name_of("outer"), copy, std::nullopt, error) && error.empty(), "the outer one opens: " + error);
    const auto sick = world.open_prefab() ? root_named(world, *world.open_prefab(), "inner") : std::nullopt;
    check(sick.has_value(), "the sick copy is there to be deleted");
    if (!sick) return;
    // (A change of this copy goes into it all the same.)
    world.close_prefab();
    const auto post = under(world, *copy, "Post");
    check(post.has_value(), "the copy has the rest");
    if (!post) return;
    own_model(world, *post, "SHAPES/other.s");
    check(world.apply_to_prefab(*copy, error) && error.empty(), "applied: " + error);
    check(world.open_prefab(prefab_name_of("outer"), copy, std::nullopt, error), "opened: " + error);
    world.destroy(std::vector{*sick});
    check(world.prefab_problem(prefab_name_of("outer")).empty(), "deleted there: whole again");
    world.close_prefab();
    check(world.save(error), "saved: " + error);
    const auto built = own.build();
    check(built.ok() && built.failed == 0, "and it builds: " + built.error);
}

// A save while another program holds a file: what a step moved between two
// files is in both or in neither.
void held_files([[maybe_unused]] const fs::path& work) {
#ifdef _WIN32
    const Own own(work, "Held_test");
    if (!own.content) return;
    // (West of the prefabs in the keys' order, and east of them.)
    const auto west = SceneKey::tile(-1, 0), east = SceneKey::tile(1, 0);
    std::string error;
    editor::World world;
    check(world.attach(*own.project, own.content, error), "attaches: " + error);
    const auto has = [&](const fs::path& file, const std::string& what) { return read(file).find(what) != std::string::npos; };
    const auto a = world.create_model("SHAPES/a.s", {.tile_x = -1, .position = {10.0, 0.0, 10.0}}, "A", error);
    const auto copy = a ? world.make_prefab(std::vector{*a}, prefab_name_of("t"), error) : std::nullopt;
    const auto part = copy ? under(world, *copy, "A") : std::nullopt;
    check(part.has_value(), "a prefab: " + error);
    if (!part) return;
    own_model(world, *part, "SHAPES/own.s");
    check(world.save(error), "saved: " + error);
    const auto tile_file = world.file_of(west), prefab_file = own.file("t");
    const auto tile_was = read(tile_file), prefab_was = read(prefab_file);

    // Applied, the prefab's file held.
    check(world.apply_to_prefab(*copy, error), "applied: " + error);
    // (And something else, not of that step.)
    check(world.create_model("SHAPES/else.s", {.tile_x = 2, .position = {0.0, 0.0, 0.0}}, "Else", error).has_value(), "another tile changed: " + error);
    {
        const Held held(prefab_file);
        check(!world.save(error) && error.find("t.prefab.json5") != std::string::npos, "not saved, and why: " + error);
        check(read(prefab_file) == prefab_was && read(tile_file) == tile_was, "the tile keeps its own while the prefab has it not");
        check(has(world.file_of(SceneKey::tile(2, 0)), "else.s") && world.unsaved().size() == 2, "what is not of it is saved: " + std::to_string(world.unsaved().size()) + " left");
    }
    // The tile's held: the prefab stays without it too.
    {
        const Held held(tile_file);
        check(!world.save(error), "not saved again: " + error);
        check(read(prefab_file) == prefab_was && read(tile_file) == tile_was && world.unsaved().size() == 2, "both as they were");
    }
    check(world.save(error) && world.unsaved().empty(), "let go: saved: " + error);
    check(has(prefab_file, "own.s") && !has(tile_file, "own.s"), "the prefab has it now, not the tile");

    // Undone: the other way round.
    world.undo().undo(); // the other model
    world.undo().undo();
    check(world.prefab_changes(*copy).size() == 1, "undone: the copy's own again");
    const auto applied = read(prefab_file);
    {
        const Held held(tile_file);
        check(!world.save(error), "not saved: " + error);
        check(read(prefab_file) == applied, "the prefab keeps it while the tile has it not");
    }
    check(world.save(error) && !has(prefab_file, "own.s") && has(tile_file, "own.s"), "let go: the tile has it, not the prefab: " + error);

    // Made and saved, undone, the tile's file held: the prefab's file stays
    // while a tile on the disk names it.
    const auto b = world.create_model("SHAPES/b.s", {.tile_x = 1, .position = {10.0, 0.0, 10.0}}, "B", error);
    check(b && world.make_prefab(std::vector{*b}, prefab_name_of("l"), error) && world.save(error), "another prefab, saved: " + error);
    world.undo().undo();
    {
        const Held held(world.file_of(east));
        check(!world.save(error), "not saved: " + error);
        check(has(world.file_of(east), "l.prefab.json5") && has(own.file("l"), "b.s"), "the tile names it: its file is there");
    }
    check(world.save(error) && world.unsaved().empty() && !fs::exists(own.file("l")) && has(world.file_of(east), "b.s"), "let go: the object in its tile, the prefab's file gone: " + error);

    // An object gone over a tile's border: in one of the two, never in none.
    const auto c = world.create_model("SHAPES/c.s", {.tile_x = 1, .position = {1000.0, 0.0, 0.0}}, "C", error);
    check(c && world.save(error), "an object near a border: " + error);
    if (!c) return;
    move_by(world, *c, {100.0, 0.0, 0.0});
    {
        const Held held(world.file_of(SceneKey::tile(2, 0)));
        check(!world.save(error) && has(world.file_of(east), "c.s"), "the next tile's file held: it is still in the first: " + error);
    }
    check(world.save(error) && !has(world.file_of(east), "c.s") && has(world.file_of(SceneKey::tile(2, 0)), "c.s"), "let go: in the next: " + error);
#endif
}

// One file under several spellings of its name: one scene, no edit lost.
void one_file(const fs::path& work) {
    const Own own(work, "Name_test");
    if (!own.content) return;
    std::string error;
    editor::World world;
    check(world.attach(*own.project, own.content, error), "attaches: " + error);
    const auto a = world.create_model("SHAPES/a.s", {.position = {10.0, 0.0, 10.0}}, "A", error);
    const auto copy = a ? world.make_prefab(std::vector{*a}, prefab_name_of("q"), error) : std::nullopt;
    check(copy && world.save(error), "a prefab: " + error);
    if (!copy) return;
    std::vector<ObjectKey> placed;
    double x = 50.0;
    for (const std::string name : {"Prefabs//q.prefab.json5", "Prefabs/./q.prefab.json5", ".\\prefabs\\Q.prefab.json5"}) {
        const auto one = world.create_prefab_copy(name, {.position = {x += 10.0, 0.0, 10.0}}, {}, error);
        check(one && world.prefab_scene(name) == world.prefab_scene(prefab_name_of("q")), "the same prefab: " + name + ": " + error);
        if (one) placed.push_back(*one);
    }
    // Typed into a copy's file, or set by an AI client.
    const auto typed = world.create_prefab_copy(prefab_name_of("q"), {.position = {100.0, 0.0, 10.0}}, {}, error);
    check(typed && placed.size() == 3, "placed: " + error);
    if (!typed || placed.size() != 3) return;
    world.touch(*typed);
    world.find(*typed)->get<scene::Prefab>()->file.path = "prefabs\\.\\\\Q.PREFAB.json5";
    world.changed(typed->scene);
    world.commit("The file");
    placed.push_back(*typed);
    for (const auto& one : placed)
        check(world.find(one)->get<scene::Prefab>()->file.path == prefab_name_of("q"), "its file's own name is written: " + world.find(one)->get<scene::Prefab>()->file.path);
    // Edited under one name, then under another: both are in the file.
    check(world.open_prefab(prefab_name_of("q"), copy, std::nullopt, error) && world.create_model("SHAPES/first.s", {.position = {11.0, 0.0, 10.0}}, "First", error), "an edit: " + error);
    world.close_prefab();
    check(world.open_prefab("Prefabs//q.prefab.json5", placed[0], std::nullopt, error) && world.create_model("SHAPES/second.s", {.position = {61.0, 0.0, 10.0}}, "Second", error),
          "another by the other name: " + error);
    world.close_prefab();
    check(world.save(error), "saved: " + error);
    const auto text = read(own.file("q"));
    check(text.find("first.s") != std::string::npos && text.find("second.s") != std::string::npos, "both are there");
    const auto last = under(world, *typed, "Second");
    check(last && under(world, *copy, "Second") && under(world, *copy, "First"), "and in every copy");
}

// The prefab's objects put under other parents: what a copy has of its own
// stays where it is, in the scenes read and near the camera, and undone.
void regrouped(const fs::path& work) {
    const Own own(work, "Group_test");
    if (!own.content) return;
    std::string error;
    const auto near_tile = SceneKey::tile(3, 0);
    editor::World world;
    // A copy in a tile near the camera, not read when the prefab is edited.
    {
        editor::World before;
        check(before.attach(*own.project, own.content, error), "attaches: " + error);
        const auto a = before.create_model("SHAPES/a.s", {.position = {10.0, 0.0, 10.0}}, "A", error);
        const auto b = before.create_model("SHAPES/b.s", {.position = {30.0, 0.0, 10.0}}, "B", error);
        const auto c = before.create_model("SHAPES/c.s", {.position = {50.0, 0.0, 10.0}}, "C", error);
        const auto copy = before.make_prefab(std::vector{*a, *b, *c}, prefab_name_of("r"), error);
        const auto there = before.create_prefab_copy(prefab_name_of("r"), {.tile_x = 3, .position = {0.0, 0.0, 0.0}}, "Near", error);
        const auto part = there ? under(before, *there, "C") : std::nullopt;
        check(copy && part, "a prefab and a copy in another tile: " + error);
        if (!part) return;
        move_by(before, *part, {0.0, 0.0, 2.0});
        // One in a prefab with a change of its own, and a copy of that one
        // with others.
        const auto third = before.create_prefab_copy(prefab_name_of("r"), {.position = {30.0, 0.0, 200.0}}, "Third", error);
        const auto post = before.create_model("SHAPES/post.s", {.position = {30.0, 0.0, 210.0}}, "Post", error);
        if (!third || !post) return check(false, "a third copy: " + error);
        move_by(before, *under(before, *third, "C"), {0.0, 4.0, 0.0});
        const auto outer = before.make_prefab(std::vector{*third, *post}, prefab_name_of("outer"), error);
        const auto outer2 = before.create_prefab_copy(prefab_name_of("outer"), {.position = {30.0, 0.0, 300.0}}, "Outer two", error);
        check(outer && outer2, "one in another prefab: " + error);
        if (!outer || !outer2) return;
        move_by(before, *under(before, *outer2, "B"), {7.0, 0.0, 0.0});
        const auto deep = under(before, *outer2, "C");
        before.touch(*deep);
        auto pose = *before.route_pose(*deep);
        pose.rotation = pose.rotation * glm::angleAxis(0.25f, glm::vec3{0.0f, 1.0f, 0.0f});
        before.set_route_pose(*deep, pose);
        before.commit("Turn");
        check(before.save(error), "saved: " + error);
    }
    check(world.attach(*own.project, own.content, error), "attaches again: " + error);
    world.set_view(3, 0);
    const auto tile = SceneKey::tile(0, 0);
    const auto first = root_named(world, tile, "r"), outer = root_named(world, tile, "outer"), outer2 = root_named(world, tile, "Outer two");
    const auto second = world.create_prefab_copy(prefab_name_of("r"), {.position = {30.0, 0.0, 100.0}, .rotation = glm::angleAxis(0.5f, glm::vec3{0.0f, 1.0f, 0.0f})}, "Second", error);
    check(first && second && outer && outer2, "the copies: " + error);
    if (!first || !second || !outer || !outer2) return;
    const auto c2 = under(world, *second, "C"), a2 = under(world, *second, "A");
    move_by(world, *c2, {0.0, 0.0, 1.0});
    world.touch(*c2);
    auto pose = *world.route_pose(*c2);
    pose.rotation = pose.rotation * glm::angleAxis(0.75f, glm::vec3{0.0f, 1.0f, 0.0f});
    world.set_route_pose(*c2, pose);
    world.commit("Turn");
    move_by(world, *a2, {0.0, 3.0, 0.0});
    const auto places = [&] {
        std::vector<std::pair<std::string, RoutePose>> out;
        const auto near_copy = world.loaded(near_tile) ? root_named(world, near_tile, "Near") : std::nullopt;
        for (const auto& copy : {*first, *second, *outer, *outer2, near_copy.value_or(*first)})
            for (const char* label : {"A", "B", "C"})
                if (const auto part = under(world, copy, label)) out.emplace_back(label, *world.route_pose(*part));
        return out;
    };
    const auto same = [&](const auto& was, const std::string& when) {
        const auto now = places();
        std::string off;
        for (std::size_t i = 0; i < was.size() && i < now.size(); ++i)
            if (!close_to(was[i].second.position, now[i].second.position) || std::abs(glm::dot(was[i].second.rotation, now[i].second.rotation)) < 0.99999f)
                off += std::to_string(i / 3) + was[i].first + text_of({was[i].second.position, now[i].second.position}) + "; ";
        check(was.size() == 15 && now.size() == 15 && off.empty(), when + ": each where it stood: " + off + std::to_string(was.size()) + ", " + std::to_string(now.size()));
    };
    check(!world.loaded(near_tile), "the near tile is not read");
    check(world.open_prefab(prefab_name_of("r"), first, std::nullopt, error), "opened: " + error);
    const auto open = world.open_prefab().value_or(SceneKey{});
    const auto oa = root_named(world, open, "A"), ob = root_named(world, open, "B"), oc = root_named(world, open, "C");
    check(oa && ob && oc, "its objects");
    if (!oa || !ob || !oc) return;
    const auto group = world.group(std::vector{*ob, *oc}, "G");
    check(group.has_value() && world.loaded(near_tile), "two of them grouped");
    const auto near_copy = root_named(world, near_tile, "Near");
    const auto near_c = near_copy ? under(world, *near_copy, "C") : std::nullopt;
    // (The prefab lies in its copy as C looks: along its own axes.)
    check(near_c && close_to(world.route_pose(*near_c)->position, {20.0, 0.0, 2.0}), "the near tile's C where it stood: " + (near_c ? text_of({world.route_pose(*near_c)->position}) : std::string()));
    world.undo().undo();
    const auto was = places();
    check(was.size() == 15, "all of them read: " + std::to_string(was.size()));
    if (was.size() != 15) return;
    world.undo().redo();
    same(was, "grouped");
    world.undo().undo();
    same(was, "undone");
    // Under one the second copy has moved.
    check(world.set_parent(*oc, *oa), "C under A");
    same(was, "under another");
    check(world.prefab_changes(*second).size() == 3, "no more of its own than before: " + changes_text(world, *second));
    check(world.set_parent(*oc, std::nullopt), "and out again");
    same(was, "out again");
    world.undo().undo();
    world.undo().undo();
    same(was, "both undone");
    world.undo().redo();
    world.close_prefab();
    same(was, "closed");
    check(world.save(error), "saved: " + error);
    // As they are read again.
    editor::World again;
    check(again.attach(*own.project, own.content, error), "attaches: " + error);
    const auto second_again = root_named(again, tile, "Second");
    const auto c_again = second_again ? under(again, *second_again, "C") : std::nullopt;
    check(c_again && close_to(again.route_pose(*c_again)->position, was[5].second.position), "and read again");
}

// Made of objects some of which are in a group that is off: as much is seen
// as before, whichever was chosen first.
void of_a_group_off(const fs::path& work) {
    const Own own(work, "Off_test");
    if (!own.content) return;
    const auto tile = SceneKey::tile(0, 0);
    std::string error;
    editor::World world;
    Game game;
    check(world.attach(*own.project, own.content, error), "attaches: " + error);
    const auto seen = world.create_model("SHAPES/seen.s", {.position = {10.0, 0.0, 10.0}}, "Seen", error);
    const auto off = world.create_model("SHAPES/off.s", {.position = {20.0, 0.0, 10.0}}, "Off", error);
    const auto off2 = world.create_model("SHAPES/off2.s", {.position = {30.0, 0.0, 10.0}}, "Off two", error);
    const auto group = off && off2 ? world.group(std::vector{*off, *off2}, "Group") : std::nullopt;
    check(seen && group, "a group: " + error);
    if (!seen || !group) return;
    world.touch(*group);
    world.find(*group)->active = false;
    world.changed(tile);
    world.commit("Off");
    game.take(world);
    const auto shown = [&] {
        std::string out;
        for (const auto& [_, p] : game.objects) out += p.shape_file.generic_string() + " ";
        return out;
    };
    check(shown() == "SHAPES/seen.s ", "one is seen: " + shown());
    int n = 0;
    for (const auto& chosen : {std::vector{*seen, *off}, std::vector{*off, *seen}, std::vector{*off, *seen, *off2}}) {
        const auto copy = world.make_prefab(chosen, prefab_name_of("off" + std::to_string(++n)), error);
        check(copy && world.find(*copy)->active_in_hierarchy(), "made, its copy is on: " + error);
        game.take(world);
        check(shown() == "SHAPES/seen.s ", "as much is seen as before: " + shown());
        const auto part = copy ? under(world, *copy, "Off") : std::nullopt;
        check(part && !world.find(*part)->active, "the other one is there, off");
        world.undo().undo();
        game.take(world);
        check(shown() == "SHAPES/seen.s " && world.find(*off)->active, "undone");
    }
    // All of them off: off with the group, themselves as they were.
    const auto copy = world.make_prefab(std::vector{*off, *off2}, prefab_name_of("offs"), error);
    check(copy && world.find(*copy)->active && world.find(*copy)->parent() == world.find(*group), "all of them off: the copy in their group: " + error);
    const auto part = copy ? under(world, *copy, "Off") : std::nullopt;
    check(part && world.find(*part)->active, "they as they were in it");
    game.take(world);
    check(shown() == "SHAPES/seen.s ", "as much is seen: " + shown());
}

// The copy a prefab is open at is shown without what it has of its own: an
// edit of it there, an AI client's, is refused and takes nothing from it.
void where_it_is_open(const fs::path& work) {
    const Own own(work, "Open_test");
    if (!own.content) return;
    const auto tile = SceneKey::tile(0, 0);
    std::string error;
    editor::World world;
    check(world.attach(*own.project, own.content, error), "attaches: " + error);
    const auto a = world.create_model("SHAPES/a.s", {.position = {10.0, 0.0, 10.0}}, "A", error);
    const auto copy = a ? world.make_prefab(std::vector{*a}, prefab_name_of("a"), error) : std::nullopt;
    const auto other = world.create_prefab_copy(prefab_name_of("a"), {.position = {50.0, 0.0, 10.0}}, "Other", error);
    const auto part = copy ? under(world, *copy, "A") : std::nullopt;
    check(part && other, "a prefab: " + error);
    if (!part || !other) return;
    own_model(world, *part, "SHAPES/own.s");
    const auto had = changes_text(world, *copy);
    const auto steps = world.undo().size();
    check(world.why_fixed(*part).empty() && !world.prefab_open_at(*copy), "it may be edited");
    check(world.open_prefab(prefab_name_of("a"), copy, std::nullopt, error), "opened: " + error);
    check(world.why_fixed(*part) == tr("a prefab is open at this copy: close it first") && !world.why_fixed(*copy).empty() && world.why_fixed(*other).empty(),
          "not while the prefab is open at it: " + world.why_fixed(*part));
    const auto still = [&](const std::string& what) {
        check(changes_text(world, *copy) == had && world.undo().size() == steps && !world.stepping(), what + ": nothing of the copy's own is lost: " + changes_text(world, *copy));
    };
    world.touch(*part);
    world.find(*part)->name = "Renamed";
    world.changed(tile);
    world.commit("Edit");
    still("a field of its part");
    world.rename(*part, "Renamed");
    still("its name");
    world.set_hidden(std::vector{*part}, true);
    still("hidden");
    check(!world.take_apart(std::vector{*copy}) && world.find(*copy)->get<scene::Prefab>(), "nor is it taken apart");
    world.destroy(std::vector{*part});
    still("deleted");
    // (The prefab's own object is edited all the while.)
    const auto of_prefab = root_named(world, *world.open_prefab(), "A");
    check(of_prefab && world.why_fixed(*of_prefab).empty(), "the prefab's own may be edited");
    world.close_prefab();
    check(changes_text(world, *copy) == had && world.find(*part)->get<scene::Model>()->file.path == "SHAPES/own.s" && editor::World::label(*world.find(*part)) == "A",
          "closed: the copy with its own");
    check(world.take_apart(std::vector{*copy}), "and now it may be taken apart");
    const auto plain = under(world, *copy, "A");
    check(plain && world.find(*plain)->get<scene::Model>()->file.path == "SHAPES/own.s", "with what it had");
}

// Scenes another program wrote: a prefab's name in no UTF-8, hundreds of
// prefabs one inside another. The world reads them and says what is wrong.
void odd_scenes(const fs::path& work) {
    const Own own(work, "Odd_test");
    if (!own.content) return;
    const auto copy_of = [](const std::string& name) {
        return "{ format: \"openrts.scene\", version: 1, objects: [ { id: 5, name: \"Copy\", components: [ { type: \"Prefab\", prefab: \"" + prefab_name_of(name) + "\" } ] }, { id: 6, name: \"Beside\", components: [ { type: \"Transform\", position: [1, 0, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1] } ] } ] }";
    };
    constexpr int all = 400;
    write(own.file("0"), "{ format: \"openrts.scene\", version: 1, objects: [ { id: 1, name: \"One\", components: [] } ] }");
    for (int n = 1; n <= all; ++n) write(own.file(std::to_string(n)), copy_of(std::to_string(n - 1)));
    const auto tile_file = [&](const int x) { return own.project->scenes() / "tiles" / assets::tile_scene_name(x, 0); };
    write(tile_file(0), copy_of("\xEF\xF0\xE5"));
    write(tile_file(1), copy_of(std::to_string(all)));
    std::string error;
    editor::World world;
    check(world.attach(*own.project, own.content, error), "attaches: " + error);
    bool thrown = false;
    try {
        const auto* bad = world.scene(SceneKey::tile(0, 0));
        check(bad && bad->size() == 2, "the scene with the odd name is read");
        const auto problem = world.prefab_problem(prefab_name_of("\xEF\xF0\xE5"));
        check(problem.find("its name is not UTF-8") != std::string::npos, "what is wrong with it: " + problem);
        check(!world.open_prefab(prefab_name_of("\xEF\xF0\xE5"), std::nullopt, RoutePose{}, error), "it does not open");
        check(!world.create_prefab_copy(prefab_name_of("\xEF\xF0\xE5"), {}, {}, error), "nor is it placed");
        const auto beside = root_named(world, SceneKey::tile(0, 0), "Beside");
        if (beside) move_by(world, *beside, {1.0, 0.0, 0.0});
        check(beside && world.save(error) && read(tile_file(0)).find("\xEF\xF0\xE5") != std::string::npos, "what is beside is edited, the name kept as it was: " + error);
    } catch (const std::exception& e) {
        thrown = true;
        check(false, std::string("it throws: ") + e.what());
    }
    if (thrown) return;
    // The chain, from its top: read a file after another, not one in another.
    const auto* deep = world.scene(SceneKey::tile(1, 0));
    check(deep && deep->size() == 2, "no copy of what is too deep: " + std::to_string(deep ? deep->size() : 0));
    const auto problem = world.prefab_problem(prefab_name_of(std::to_string(all)));
    check(problem == trf("the prefab %s has more than %d prefabs one inside another", prefab_name_of(std::to_string(all)).c_str(), scene::prefab_depth_limit), problem);
    // As deep as may be is placed; into one that is itself inside others it does not go.
    const auto last = std::to_string(scene::prefab_depth_limit - 1);
    const auto placed = world.create_prefab_copy(prefab_name_of(last), {.position = {0.0, 0.0, 50.0}}, "Last", error);
    check(placed && under(world, *placed, "One"), "as deep as may be: " + error);
    check(placed && !world.make_prefab(std::vector{*placed}, prefab_name_of("over"), error) && !error.empty() && world.find(*placed) && under(world, *placed, "One")
              && !fs::exists(own.file("over")),
          "one more over it is refused, the copy stays: " + error);
    // One too deep opens: what is in it can be taken out.
    check(world.open_prefab(prefab_name_of(std::to_string(all)), std::nullopt, RoutePose{}, error), "it opens: " + error);
    const auto inside = world.open_prefab() ? root_named(world, *world.open_prefab(), "Copy") : std::nullopt;
    if (inside) world.destroy(std::vector{*inside});
    check(inside && world.prefab_problem(prefab_name_of(std::to_string(all))).empty(), "its copy deleted: right again");
    world.close_prefab();
}

} // namespace

int main() {
    const auto work = fs::temp_directory_path() / "openrts-editor-prefab-test";
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string error;
    const auto made = project::create_project(work / "p", "Prefabs", "Prefab_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return 1;
    write(made->content() / "Prefab_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Prefab_test ) )\n");
    const auto out = work / "out" / "Prefab_test";
    const auto build = [&] { return project::build_project(*made, {.output = out, .jobs = 2, .version = "test"}); };
    const auto open_route = [&](std::shared_ptr<core::Vfs>& vfs) -> std::shared_ptr<assets::RouteContent> {
        vfs = std::make_shared<core::Vfs>();
        vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Prefab_test")});
        vfs->build_index();
        return assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Prefab_test"));
    };
    const auto first_build = build();
    check(first_build.ok(), "the project builds: " + first_build.error);
    std::shared_ptr<core::Vfs> vfs;
    auto content = open_route(vfs);
    check(content && content->kind() == assets::RouteContent::Kind::openrts, "the built route is openRTS's");
    if (!content) return 1;

    const auto tile = SceneKey::tile(0, 0);
    const auto pair_file = made->content() / "Prefabs" / "pair.prefab.json5";
    std::vector<scene::ObjectId> kept_ids;
    {
        editor::World world;
        Game game;
        check(world.attach(*made, content, error) && world.active(), "the world attaches to the project's route: " + error);
        game.take(world);

        // Two models made a prefab: both stay where they were, one copy in
        // their place.
        const auto a = world.create_model("SHAPES/a.s", {.position = {10.0, 1.0, 20.0}}, "A", error);
        const auto b = world.create_model("SHAPES/b.s", {.position = {14.0, 3.0, 20.0}, .rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3{0.0f, 1.0f, 0.0f})},
                                          "B", error);
        check(a && b, "two models placed: " + error);
        if (!a || !b) return 1;
        game.take(world);
        const auto steps = world.undo().size();
        const auto copy = world.make_prefab(std::vector{*a, *b}, "Prefabs/pair.prefab.json5", error);
        check(copy.has_value(), "made a prefab: " + error);
        if (!copy) return 1;
        check(world.undo().size() == steps + 1, "one step of the undo");
        check(!world.find(*a) && !world.find(*b), "the objects are the prefab's now");
        check(fs::exists(pair_file), "its file is there at once");
        check(world.choice().size() == 1 && world.choice()[0] == *copy, "its copy is chosen");
        const auto origin = world.route_pose(*copy);
        check(origin && close_to(origin->position, {12.0, 1.0, 20.0}), "the origin: the middle of them, the lowest's height");
        const auto file_text = read(pair_file);
        check(file_text.find("position: [0, 0, -2]") != std::string::npos && file_text.find("position: [0, 2, 2], rotation: [0, 0, 0, 1]") != std::string::npos,
              "round numbers in the file, its Z as the last chosen looks: " + file_text);
        check(world.scene(tile)->size() == 3, "the tile: a copy and its two parts");
        {
            // A row of its copies: one step, each a copy with its parts.
            const auto before = world.undo().size();
            const std::vector<glm::dvec3> line{{100.0, 0.0, 0.0}, {100.0, 0.0, 40.0}};
            editor::RowSettings row;
            row.model = "Prefabs/pair.prefab.json5";
            row.along = editor::RowAlong::line;
            row.step = 10.0;
            const auto plan = row_along_line(line, row, {});
            const auto copies = place_row(world, plan, row, "Row", error);
            check(copies.size() == 5 && error.empty() && world.undo().size() == before + 1, "a row of five copies, one step: " + error);
            const auto* first = copies.empty() ? nullptr : world.find(copies.front());
            check(first && first->get<scene::Prefab>() && first->children().size() == 2, "a copy with its parts");
            check(world.scene(tile)->size() == 18, "the tile: six copies and their parts: " + std::to_string(world.scene(tile)->size()));
            world.undo().undo();
            check(world.scene(tile)->size() == 3, "the row undone");
            row.model = "Prefabs/none.prefab.json5";
            check(place_row(world, plan, row, "Row", error).empty() && !error.empty() && !world.stepping(), "no such prefab: nothing placed, told why");
            error.clear();
            world.choose(std::span(&*copy, 1));
        }
        const auto had = game.objects.size();
        game.take(world);
        check(game.objects.size() == had && game.has("SHAPES/a.s", {10.0, 1.0, 20.0}) && game.has("SHAPES/b.s", {14.0, 3.0, 20.0}),
              "the game has both where they were: " + text_of(game.places("SHAPES/a.s")) + text_of(game.places("SHAPES/b.s")));
        check(std::all_of(game.objects.begin(), game.objects.end(), [](const auto& o) { return std::get<2>(o.first) >= assets::prefab_uid_base; }),
              "the parts' UiDs are above the objects' own");

        // Undone: the objects back, the file gone; redone.
        world.undo().undo();
        game.take(world);
        check(world.find(*a) && world.find(*b) && !world.find(*copy) && !fs::exists(pair_file), "undone: two objects again, no file");
        check(game.objects.size() == 2 && game.has("SHAPES/a.s", {10.0, 1.0, 20.0}), "and in the game");
        world.undo().redo();
        game.take(world);
        check(world.find(*copy) && !world.find(*a) && fs::exists(pair_file) && game.objects.size() == 2, "redone");
        check(!world.make_prefab(std::vector{*copy}, "Prefabs/pair.prefab.json5", error) && !error.empty(), "a name taken is refused: " + error);
        const auto part_a = under(world, *copy, "A"), part_b = under(world, *copy, "B");
        check(part_a && part_b && world.prefab_part(*part_a) && world.prefab_copy(*part_a) == copy, "its parts know their copy");
        if (!part_a || !part_b) return 1;
        check(!world.make_prefab(std::vector{*part_a}, "Prefabs/one.prefab.json5", error) && !error.empty(), "a part alone is refused: " + error);

        // A second copy, moved and turned as one object.
        const auto second = world.create_prefab_copy("Prefabs/pair.prefab.json5", {.position = {100.0, 0.0, 50.0}}, {}, error);
        check(second.has_value(), "a second copy: " + error);
        if (!second) return 1;
        check(editor::World::label(*world.find(*second)) == "pair", "named by its file: " + editor::World::label(*world.find(*second)));
        game.take(world);
        check(game.objects.size() == 4, "four objects in the game");
        // (The prefab lies as B looks, 90 degrees: along its own z.)
        const auto shift = [&](const std::string& shape) { return game.places(shape).back(); };
        const auto a2 = shift("SHAPES/a.s"), b2 = shift("SHAPES/b.s");
        check(std::abs(glm::length(a2 - b2) - glm::length(glm::dvec3(4.0, 2.0, 0.0))) < 1e-3, "the same distance between its parts");
        move_by(world, *second, {10.0, 0.0, 0.0});
        game.take(world);
        check(close_to(shift("SHAPES/a.s"), a2 + glm::dvec3(10.0, 0.0, 0.0)) && close_to(shift("SHAPES/b.s"), b2 + glm::dvec3(10.0, 0.0, 0.0)), "moved: its parts with it");
        world.touch(*second);
        auto turned = *world.route_pose(*second);
        turned.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3{0.0f, 1.0f, 0.0f});
        world.set_route_pose(*second, turned);
        world.commit("Turn");
        game.take(world);
        check(close_to(shift("SHAPES/a.s"), {108.0, 0.0, 50.0}) && close_to(shift("SHAPES/b.s"), {112.0, 2.0, 50.0}),
              "turned: about its origin: " + text_of(game.places("SHAPES/a.s")) + text_of(game.places("SHAPES/b.s")));
        check(world.prefab_changes(*second).empty(), "a copy moved has nothing of its own");

        // B raised in the second copy alone.
        const auto second_b = under(world, *second, "B");
        check(second_b.has_value(), "the second's B");
        if (!second_b) return 1;
        move_by(world, *second_b, {0.0, 5.0, 0.0}, "Raise");
        game.take(world);
        check(game.has("SHAPES/b.s", {112.0, 7.0, 50.0}) && game.has("SHAPES/b.s", {14.0, 3.0, 20.0}), "raised there, not in the other copy");
        auto changes = world.prefab_changes(*second);
        check(changes.size() == 1 && changes[0].component == "Transform" && changes[0].field == "position",
              "one change of its own: " + std::to_string(changes.size()) + (changes.empty() ? "" : " " + changes[0].component + "." + changes[0].field));
        check(world.find(*second_b) != nullptr, "the part is still the same object");
        world.undo().undo();
        game.take(world);
        check(game.has("SHAPES/b.s", {112.0, 2.0, 50.0}) && world.prefab_changes(*second).empty(), "undone");
        world.undo().redo();
        game.take(world);
        check(game.has("SHAPES/b.s", {112.0, 7.0, 50.0}) && world.prefab_changes(*second).size() == 1, "redone");

        // The prefab opened at the first copy: its own objects where that
        // copy stands; changed, every copy follows but for its own.
        check(world.open_prefab("Prefabs/pair.prefab.json5", copy, std::nullopt, error), "opened: " + error);
        const auto open = world.open_prefab();
        check(open && world.prefab_path(*open) == "Prefabs/pair.prefab.json5" && world.choice().empty(), "it is open, nothing chosen");
        if (!open) return 1;
        const auto own_a = root_named(world, *open, "A"), own_b = root_named(world, *open, "B");
        check(own_a && own_b, "its own objects");
        if (!own_a || !own_b) return 1;
        check(close_to(world.route_pose(*own_a)->position, {10.0, 1.0, 20.0}), "seen where the copy stands");
        const auto seen = world.game_ref(*own_a);
        check(seen && world.by_uid(seen->tile_x, seen->tile_z, seen->uid) == own_a, "a click on the copy's part finds the prefab's object");
        move_by(world, *own_b, {0.0, 1.0, 0.0}, "In the prefab");
        world.touch(*own_a);
        world.find(*own_a)->get<scene::Model>()->file.path = "SHAPES/c.s";
        world.changed(own_a->scene);
        world.commit("Another model");
        game.take(world);
        check(game.places("SHAPES/a.s").empty() && game.places("SHAPES/c.s").size() == 2, "another model in both copies");
        check(game.has("SHAPES/b.s", {14.0, 4.0, 20.0}) && game.has("SHAPES/b.s", {112.0, 7.0, 50.0}), "B raised in the first, the second keeps its own");
        world.undo().undo();
        world.undo().undo();
        game.take(world);
        check(game.places("SHAPES/c.s").empty() && game.places("SHAPES/a.s").size() == 2 && game.has("SHAPES/b.s", {14.0, 3.0, 20.0}), "both undone in every copy");
        world.undo().redo();
        world.undo().redo();
        game.take(world);
        check(game.places("SHAPES/c.s").size() == 2 && game.has("SHAPES/b.s", {14.0, 4.0, 20.0}), "and redone");
        // A new object made while it is open goes into it, into every copy.
        const auto lamp = world.create_model("SHAPES/lamp.s", {.position = {12.0, 1.0, 26.0}}, "Lamp", error);
        check(lamp && lamp->scene == *open, "a model placed goes into the open prefab: " + error);
        game.take(world);
        check(game.places("SHAPES/lamp.s").size() == 2 && game.has("SHAPES/lamp.s", {12.0, 1.0, 26.0}) && game.has("SHAPES/lamp.s", {110.0, 0.0, 56.0}),
              "and stands in both copies: " + text_of(game.places("SHAPES/lamp.s")));
        check(!world.create_prefab_copy("Prefabs/pair.prefab.json5", {.position = {12.0, 0.0, 30.0}}, {}, error) && !error.empty(), "itself inside itself is refused: " + error);
        world.close_prefab();
        check(!world.open_prefab() && world.choice().size() == 1 && world.choice()[0] == *copy, "closed: its copy chosen");

        // The second's change into the prefab: the first follows.
        check(world.apply_to_prefab(*second, error), "applied: " + error);
        game.take(world);
        check(world.prefab_changes(*second).empty() && game.has("SHAPES/b.s", {112.0, 7.0, 50.0}) && game.has("SHAPES/b.s", {14.0, 8.0, 20.0}),
              "every copy has it: " + text_of(game.places("SHAPES/b.s")));
        world.undo().undo();
        game.take(world);
        check(world.prefab_changes(*second).size() == 1 && game.has("SHAPES/b.s", {14.0, 4.0, 20.0}), "undone");

        // Taken back: as the prefab is.
        check(world.revert_to_prefab(std::vector{*second}), "taken back");
        game.take(world);
        check(world.prefab_changes(*second).empty() && game.has("SHAPES/b.s", {112.0, 3.0, 50.0}), "the second as the prefab: " + text_of(game.places("SHAPES/b.s")));
        world.undo().undo();
        game.take(world);
        check(game.has("SHAPES/b.s", {112.0, 7.0, 50.0}), "undone: its own again");

        // Deleted in one copy: off there alone.
        const auto second_lamp = under(world, *second, "Lamp");
        check(second_lamp.has_value(), "the second's lamp");
        if (!second_lamp) return 1;
        world.destroy(std::vector{*second_lamp});
        game.take(world);
        check(game.places("SHAPES/lamp.s").size() == 1 && world.find(*second_lamp) && !world.find(*second_lamp)->active, "a part deleted is off in that copy");
        check(world.prefab_changes(*second).size() == 2, "and is a change of its own");
        const auto both = world.prefab_changes(*second);
        const auto off = std::find_if(both.begin(), both.end(), [](const auto& change) { return change.field == "active"; });
        check(off != both.end() && world.revert_to_prefab(*second, std::span(&*off, 1)), "one change alone taken back");
        game.take(world);
        check(game.places("SHAPES/lamp.s").size() == 2 && world.prefab_changes(*second).size() == 1, "the lamp again, the other change kept");

        // An object under a copy: this copy's own, applied into the prefab.
        const auto extra = world.create_model("SHAPES/d.s", {.position = {110.0, 0.0, 44.0}}, "D", error);
        check(extra && world.set_parent(*extra, *second), "a model under the second copy: " + error);
        game.take(world);
        check(world.prefab_additions(*second).size() == 1 && game.places("SHAPES/d.s").size() == 1, "it is this copy's alone");
        check(world.apply_to_prefab(*second, error), "applied with it: " + error);
        game.take(world);
        check(game.places("SHAPES/d.s").size() == 2 && world.prefab_additions(*second).empty(), "every copy has it: " + text_of(game.places("SHAPES/d.s")));
        check(game.has("SHAPES/d.s", {110.0, 0.0, 44.0}), "it stands where it stood");
        world.undo().undo();
        game.take(world);
        check(game.places("SHAPES/d.s").size() == 1 && world.prefab_additions(*second).size() == 1 && world.prefab_changes(*second).size() == 1, "undone: this copy's again");

        // A duplicate and a paste into another tile: copies with their own
        // changes.
        const auto third = world.duplicate(std::vector{*second});
        check(third.size() == 1 && world.prefab_changes(third[0]).size() == 1, "a duplicate has the same changes");
        const auto text = world.copy(std::vector{*second});
        const auto pasted = world.paste(text, RoutePose{.tile_x = 1, .position = {-500.0, 0.0, 0.0}}, error);
        check(pasted.size() == 1 && pasted[0].scene == SceneKey::tile(1, 0) && world.prefab_changes(pasted[0]).size() == 1, "pasted into another tile: " + error);
        game.take(world);
        check(game.places("SHAPES/c.s").size() == 4, "four copies in the game");
        // Moved into another tile: its scene has it, its parts with it.
        if (third.size() == 1) {
            move_by(world, third[0], {2000.0, 0.0, 0.0});
            const auto it = world.moved().find(third[0]);
            check(it != world.moved().end() && it->second.scene == SceneKey::tile(1, 0) && under(world, it->second, "B"), "moved into the next tile with its parts");
            game.take(world);
            check(game.places("SHAPES/c.s").size() == 4, "still four");
        }

        // Made of objects on both sides of a tile's border: the copy in the
        // middle's tile, each where it stood; undone, each in its own again.
        {
            const auto west = world.create_model("SHAPES/west.s", {.position = {1020.0, 0.0, -700.0}}, "West", error);
            const auto east = world.create_model("SHAPES/east.s", {.tile_x = 1, .position = {-1018.0, 0.0, -700.0}}, "East", error);
            const auto border = west && east ? world.make_prefab(std::vector{*west, *east}, "Prefabs/border.prefab.json5", error) : std::nullopt;
            check(border && border->scene == SceneKey::tile(1, 0), "a prefab of two tiles' objects: " + error);
            game.take(world);
            check(game.has("SHAPES/west.s", {1020.0, 0.0, -700.0}) && game.has("SHAPES/east.s", {1030.0, 0.0, -700.0}) && game.places("SHAPES/east.s").size() == 1,
                  "each where it stood: " + text_of(game.places("SHAPES/west.s")) + text_of(game.places("SHAPES/east.s")));
            if (border) world.undo().undo();
            check(west && east && world.find(*west) && world.find(*east), "undone: each in its own tile");
            if (east) world.undo().undo();
            if (west) world.undo().undo();
            game.take(world);
            check(game.places("SHAPES/west.s").empty() && game.places("SHAPES/east.s").empty(), "and neither made");
        }

        // A prefab in a prefab.
        const auto post = world.create_model("SHAPES/post.s", {.position = {300.0, 0.0, 300.0}}, "Post", error);
        const auto inner = world.create_prefab_copy("Prefabs/pair.prefab.json5", {.position = {306.0, 0.0, 300.0}}, "Pair here", error);
        check(post && inner, "a post and a copy beside it: " + error);
        if (!post || !inner) return 1;
        const auto street = world.make_prefab(std::vector{*post, *inner}, "Prefabs/street.prefab.json5", error);
        check(street.has_value(), "a prefab of a post and a prefab: " + error);
        if (!street) return 1;
        const auto street2 = world.create_prefab_copy("Prefabs/street.prefab.json5", {.position = {300.0, 0.0, 400.0}}, {}, error);
        check(street2.has_value(), "its second copy: " + error);
        if (!street2) return 1;
        game.take(world);
        check(game.places("SHAPES/post.s").size() == 2 && game.places("SHAPES/c.s").size() == 6, "the inner prefab's parts too");
        check(world.open_prefab("Prefabs/street.prefab.json5", street2, std::nullopt, error), "the outer opened: " + error);
        const auto within = root_named(world, *world.open_prefab(), "Pair here");
        check(within.has_value(), "the inner copy in it");
        if (within) {
            check(world.open_prefab("Prefabs/pair.prefab.json5", within, std::nullopt, error) && world.open_prefabs().size() == 2, "the inner one opened from it: " + error);
            check(!world.create_prefab_copy("Prefabs/street.prefab.json5", {.position = {300.0, 0.0, 410.0}}, {}, error) && !error.empty(),
                  "the outer one inside the inner is refused: " + error);
            const auto deep = root_named(world, *world.open_prefab(), "A");
            check(deep.has_value(), "the inner's A");
            if (deep) {
                const auto before = game.places("SHAPES/c.s");
                move_by(world, *deep, {0.0, 0.5, 0.0}, "Deep");
                game.take(world);
                const auto after = game.places("SHAPES/c.s");
                bool every = before.size() == after.size();
                for (std::size_t i = 0; every && i < after.size(); ++i) every = std::abs(after[i].y - before[i].y - 0.5) < 1e-3;
                check(every, "every copy at every depth follows: " + text_of(before) + "-> " + text_of(after));
            }
            world.close_prefab();
            check(world.open_prefabs().size() == 1 && world.choice().size() == 1 && world.choice()[0] == *within, "back in the outer one, the inner copy chosen");
        }
        world.close_prefab();
        check(!world.open_prefab(), "all closed");

        // The second street taken apart: its post is an object of its own, the
        // pair in it still a copy, which follows its prefab.
        {
            const auto same_places = [&](const std::vector<glm::dvec3>& a, const std::vector<glm::dvec3>& b) {
                return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const glm::dvec3& x, const glm::dvec3& y) { return close_to(x, y); });
            };
            const auto posts = game.places("SHAPES/post.s"), pairs = game.places("SHAPES/c.s");
            check(world.take_apart(std::vector{*street2}), "the second street taken apart");
            game.take(world);
            check(same_places(game.places("SHAPES/post.s"), posts) && same_places(game.places("SHAPES/c.s"), pairs),
                  "all where it stood: " + text_of(pairs) + "-> " + text_of(game.places("SHAPES/c.s")));
            const auto pair_there = under(world, *street2, "Pair here"), post_there = under(world, *street2, "Post");
            const auto* kept = pair_there ? world.find(*pair_there) : nullptr;
            check(kept && kept->get<scene::Prefab>() && !kept->get<scene::PrefabPart>() && world.prefab_changes(*pair_there).empty() && post_there
                      && !world.find(*post_there)->get<scene::PrefabPart>(),
                  "the pair in it a copy of its own, the post an object");
            const auto pair_scene = world.prefab_scene("Prefabs/pair.prefab.json5");
            const auto of_pair = root_named(world, pair_scene, "A");
            check(of_pair.has_value(), "the pair's own A");
            if (of_pair && pair_there) {
                const auto part = under(world, *pair_there, "A");
                const auto before = part ? world.route_pose(*part) : std::nullopt;
                move_by_scene(world, *of_pair, {0.0, 0.25, 0.0});
                const auto after = part ? world.route_pose(*part) : std::nullopt;
                check(before && after && std::abs(after->position.y - before->position.y - 0.25) < 1e-3, "its prefab changed: it follows");
                world.undo().undo();
            }
            world.undo().undo();
            game.take(world);
            check(world.find(*street2) && world.find(*street2)->get<scene::Prefab>() && same_places(game.places("SHAPES/c.s"), pairs) && same_places(game.places("SHAPES/post.s"), posts),
                  "undone: one copy of the street");
        }

        // Shown where no copy stands: a copy of the editor's, never saved.
        const auto count = world.scene(tile)->size();
        check(world.open_prefab("Prefabs/pair.prefab.json5", std::nullopt, RoutePose{.position = {-200.0, 0.0, -200.0}}, error), "opened at a place: " + error);
        game.take(world);
        check(game.places("SHAPES/c.s").size() == 7, "it is seen there");
        check(scene::save_scene(*world.scene(tile)).find("-200") == std::string::npos, "the tile's file would not have it");
        // The Fill tool's row goes into the open prefab as a placed model does.
        {
            const auto open = world.open_prefab().value_or(SceneKey{});
            const auto own = world.scene(open)->size();
            editor::RowPlan row;
            row.spots = {{{-190.0, -200.0}, 0.0, 0.0}, {{-180.0, -200.0}, 0.0, 0.0}};
            const auto fence = editor::place_row(world, row, {.model = "SHAPES/fence.s"}, "Row", error);
            game.take(world);
            check(fence.size() == 2 && fence[0].scene == open && world.scene(open)->size() == own + 2 && game.places("SHAPES/fence.s").size() == 14
                      && game.has("SHAPES/fence.s", {-190.0, 0.0, -200.0}),
                  "a row in the open prefab, in every copy: " + std::to_string(game.places("SHAPES/fence.s").size()) + " " + error);
            world.undo().undo();
            game.take(world);
            check(world.scene(open)->size() == own && game.places("SHAPES/fence.s").empty() && game.places("SHAPES/c.s").size() == 7, "the row undone at once");
        }
        world.close_prefab();
        game.take(world);
        check(game.places("SHAPES/c.s").size() == 6 && world.scene(tile)->size() == count, "closed: gone");

        // Saved: copies without their parts.
        check(world.save(error) && world.unsaved().empty(), "saved: " + error);
        const auto tile_text = read(world.file_of(tile));
        check(tile_text.find("\"Prefab\"") != std::string::npos && tile_text.find("PrefabPart") == std::string::npos
                  && tile_text.find("SHAPES/c.s") == std::string::npos,
              "the tile's file has the copies, not their parts");
        check(read(pair_file).find("SHAPES/c.s") != std::string::npos, "the prefab's file has its objects");
        for (const auto* object : world.scene(tile)->ordered()) kept_ids.push_back(object->id());

        // Built: the game's route has what the editor showed, object by
        // object.
        const auto built = build();
        check(built.ok() && built.failed == 0, "built: " + built.error);
        std::shared_ptr<core::Vfs> built_vfs;
        const auto built_content = open_route(built_vfs);
        std::size_t same = 0, others = 0;
        for (const auto x : {0, 1}) {
            const auto one = built_content ? built_content->world_tile(x, 0) : nullptr;
            check(one && one->error.empty(), "the built tile reads");
            if (!one) continue;
            for (const auto& p : one->objects) {
                const auto it = game.objects.find({x, 0, p.uid});
                (it != game.objects.end() && assets::same_placement(it->second, p) ? same : others) += 1;
            }
        }
        check(same == game.objects.size() && others == 0,
              "the built route has the editor's objects: " + std::to_string(same) + " the same, " + std::to_string(others) + " not, " + std::to_string(game.objects.size()) + " shown");
        world.detach();
    }

    // Read again: the same parts by the same ids, nothing to save.
    {
        content = open_route(vfs);
        editor::World world;
        check(world.attach(*made, content, error), "attaches again: " + error);
        std::vector<scene::ObjectId> ids;
        for (const auto* object : world.scene(tile)->ordered()) ids.push_back(object->id());
        check(ids == kept_ids, "the same objects by the same ids");
        check(world.unsaved().empty(), "nothing to save");
        check(scene::save_scene(*world.scene(tile)) == read(world.file_of(tile)), "the same file, byte for byte");
        check(world.take_changes().empty(), "the game is told nothing");

        // A prefab that is not there or does not read: said, nothing lost.
        write(made->content() / "Prefabs" / "bad.prefab.json5", "{ format: \"openrts.scene\", version: 1, objects: [ { ");
        check(!world.create_prefab_copy("Prefabs/bad.prefab.json5", {.position = {0.0, 0.0, 0.0}}, {}, error) && !error.empty(), "one that does not read: " + error);
        check(!world.create_prefab_copy("Prefabs/none.prefab.json5", {.position = {0.0, 0.0, 0.0}}, {}, error) && !error.empty(), "one that is not there: " + error);
        check(!world.stepping() && world.unsaved().empty(), "and nothing was changed");
        world.detach();
    }

    // The windows and the MCP tool.
    {
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1600.0f, 900.0f};
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        editor::ObjectsEditor objects;
        objects.add_tools(endpoint);
        editor::FrameState frame;
        frame.route_content = content;
        editor::Snapping snap;
        std::vector<editor::PickedObject> under_mouse; // what the next pick finds
        editor::Bridge bridge;
        bridge.pick = [&](float, float, float, float, const editor::PickReply reply) { reply({.done = true, .objects = under_mouse, .ground = false}); };
        // A frame of the two windows (and the bar), what they say.
        const auto draw = [&] {
            ImGui::NewFrame();
            objects.update({.frame = &frame, .bridge = &bridge, .project = &*made, .snap = &snap});
            ImGui::LogToBuffer(0);
            ImGui::SetNextWindowPos({0.0f, 0.0f});
            ImGui::SetNextWindowSize({400.0f, 860.0f});
            ImGui::Begin("###inspector_tree");
            ImGui::End();
            ImGui::SetNextWindowPos({1000.0f, 0.0f});
            ImGui::SetNextWindowSize({460.0f, 860.0f});
            ImGui::Begin("###inspector_properties");
            ImGui::End();
            objects.draw_windows();
            ImGui::SetNextWindowPos({410.0f, 0.0f});
            ImGui::SetNextWindowSize({580.0f, 500.0f});
            ImGui::Begin("the picture");
            objects.prefab_bar(ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail());
            ImGui::End();
            const std::string said = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::Render();
            return said;
        };
        const auto says = [&](const std::string& all, const std::string& what) { return all.find(what) != std::string::npos; };
        // A button of a window (of its prefab's card) pressed by its label.
        const auto press = [&](const char* window, const std::string& label, const bool in_card = false) {
            auto* found = ImGui::FindWindowByName(window);
            check(found != nullptr, std::string("no window ") + window);
            if (!found) return;
            ImGui::ActivateItemByID(in_card ? ImHashStr(label.c_str(), 0, found->GetID("prefab_copy")) : found->GetID(label.c_str()));
            draw();
            draw();
        };
        draw();
        check(objects.active(), "the objects editor attaches: " + objects.why_off());
        auto& world = objects.world();
        Game game;

        const auto copies = [&] {
            std::vector<ObjectKey> found;
            for (const auto* object : world.scene(tile)->ordered())
                if (const auto* prefab = object->get<scene::Prefab>(); prefab && !object->get<scene::PrefabPart>() && prefab->file.path == "Prefabs/pair.prefab.json5")
                    found.push_back({tile, object->id()});
            return found;
        }();
        check(copies.size() == 2, "two copies of the pair in the tile: " + std::to_string(copies.size()));
        if (copies.size() != 2) return 1;
        const auto plain = world.prefab_changes(copies[0]).empty() ? copies[0] : copies[1];
        const auto own = plain == copies[0] ? copies[1] : copies[0];

        // A click chooses the copy whole, the next one its part; a box and
        // Ctrl the copies whole.
        const auto hit = [&](const ObjectKey& key) {
            const auto ref = world.game_ref(key);
            return ref ? editor::PickedObject{ref->tile_x, ref->tile_z, ref->uid} : editor::PickedObject{};
        };
        const auto plain_a = under(world, plain, "A"), plain_b = under(world, plain, "B"), own_b = under(world, own, "B");
        check(plain_a && plain_b && own_b, "their parts");
        if (!plain_a || !plain_b || !own_b) return 1;
        const auto click = [&](std::vector<editor::PickedObject> on, const editor::ChooseMode mode = editor::ChooseMode::replace, const bool box = false) {
            under_mouse = std::move(on);
            objects.pick_and_choose(0.5f, 0.5f, 0.5f, 0.5f, mode, box, {});
            return world.choice();
        };
        check(click({hit(*plain_a)}) == std::vector{plain}, "a click on a part: the copy");
        check(click({hit(*plain_b)}) == std::vector{*plain_b}, "a click again: the part");
        check(click({hit(*plain_a)}) == std::vector{*plain_a}, "another part of it");
        check(objects.escape() && world.choice() == std::vector{plain}, "Esc: the copy again");
        check(click({hit(*own_b)}) == std::vector{own}, "a part of another copy: that copy");
        check(click({hit(*plain_a), hit(*plain_b), hit(*own_b)}, editor::ChooseMode::replace, true).size() == 2, "a box: the copies, each once");
        check(click({hit(*own_b)}, editor::ChooseMode::toggle) == std::vector{plain}, "Ctrl+click takes the copy out");

        // The Inspector of a copy, of a changed one, of a part, of several.
        auto said = draw();
        check(says(said, trf("Prefab: %s", "pair")) && says(said, tr("Open the prefab")) && !says(said, tr("Apply to the prefab")),
              "a copy with nothing of its own: only its prefab and Open");
        world.choose(std::vector{own});
        draw();
        said = draw();
        check(says(said, trf("Changed in this copy: %zu", std::size_t{2})) && says(said, tr("Apply to the prefab")) && says(said, tr("Revert to the prefab"))
                  && says(said, tr("put under this copy")),
              "a changed copy: its changes, Apply and Revert");
        check(says(said, tr("(changed)")), "the Hierarchy tells the changed one");
        // (Marked in the picture: one box for it all.)
        const auto count = [&](const auto& which) {
            const auto marks = objects.marks();
            return std::count_if(marks.begin(), marks.end(), which);
        };
        check(count([](const auto& mark) { return mark.whole && mark.active; }) == 1 && count([](const auto& mark) { return mark.within; }) >= 3
                  && count([](const auto& mark) { return !mark.whole && !mark.within; }) == 0,
              "one box round a copy");
        world.choose(std::vector{*own_b});
        draw();
        said = draw();
        check(says(said, trf("Part of the prefab: %s", "pair")) && says(said, tr("Choose the whole copy")) && says(said, tr("Revert"))
                  && !says(said, tr("Apply to the prefab")),
              "a part: its prefab, its change marked at the field");
        check(count([](const auto& mark) { return mark.active && mark.uid != 0 && !mark.whole; }) == 1 && objects.marks().size() == 1, "a part's own box");
        world.choose(std::vector{plain, own});
        draw();
        said = draw();
        check(says(said, trf("Prefab: %s, copies: %zu", "pair", std::size_t{2})), "two copies");

        // The buttons: Revert, undone; Open and Done.
        world.choose(std::vector{own});
        draw();
        press("###inspector_properties", tr("Revert to the prefab"), true);
        check(world.prefab_changes(own).empty() && world.undo().undo_name() == tr("Revert to the prefab"), "Revert pressed: a step of the undo");
        world.undo().undo();
        check(world.prefab_changes(own).size() == 1, "undone");
        press("###inspector_properties", tr("Open the prefab"), true);
        check(world.open_prefab().has_value(), "Open pressed");
        said = draw();
        check(says(said, trf("Prefab: %s", "pair")) && says(said, tr("Done")) && says(said, tr("The edits go to every copy.")), "the bar over the picture");
        check(count([](const auto& mark) { return mark.whole && mark.open; }) == 1, "the copy it shows on is marked");
        check(!says(said, trf("Tile %d, %d", 0, 0)), "the Hierarchy shows the prefab alone");
        if (const auto open = world.open_prefab()) {
            const auto inside = click({hit(*own_b)});
            check(inside.size() == 1 && inside[0].scene == *open, "a click there: the prefab's own object");
            under_mouse = {hit(*plain_b)};
            objects.pick_and_choose(0.5f, 0.5f, 0.5f, 0.5f, editor::ChooseMode::replace, false, {});
            check(world.choice().empty(), "a click on anything else: nothing");
        }
        check(objects.escape() && !world.open_prefab() && world.choice() == std::vector{own}, "Esc: closed, its copy chosen");

        // The name asked for: made with the button.
        const auto house = world.create_model("SHAPES/house.s", {.position = {-300.0, 0.0, 10.0}}, "", error);
        check(house.has_value(), "a house: " + error);
        objects.ask_prefab();
        draw();
        said = draw();
        check(says(said, tr("Make a prefab")) && says(said, "Content/Prefabs/house.prefab.json5"), "the dialog offers the model's name");
        press((std::string(tr("Make a prefab")) + "###make_prefab").c_str(), tr("Make"));
        check(fs::exists(made->content() / "Prefabs" / "house.prefab.json5"), "made");
        check(world.choice().size() == 1 && world.find(world.choice()[0])->get<scene::Prefab>(), "its copy chosen");

        // MCP: the same by an AI client.
        bool failed = true;
        auto answer = call_tool(endpoint, "prefab", R"({"action":"list"})", &failed);
        check(!failed && says(answer, "Prefabs/pair.prefab.json5") && says(answer, "Prefabs/house.prefab.json5") && says(answer, "problem"), "list: " + answer);
        answer = call_tool(endpoint, "object_create", R"({"prefab":"Prefabs/house.prefab.json5","tile_x":0,"tile_z":0,"x":-320,"y":0,"z":10})", &failed);
        check(!failed && says(answer, "Prefabs/house.prefab.json5"), "object_create with a prefab: " + answer);
        const auto placed = world.choice().empty() ? ObjectKey{} : world.choice()[0];
        const auto placed_part = under(world, placed, "house.s");
        check(placed_part.has_value(), "it has its part");
        if (placed_part) {
            answer = call_tool(endpoint, "object_set", "{" + key_text(world, *placed_part).substr(1, key_text(world, *placed_part).size() - 2) + R"(,"name":"Mine"})", &failed);
            check(!failed && says(answer, "part_of") && !says(answer, "PrefabPart"), "object_set on a part: " + answer);
            answer = call_tool(endpoint, "prefab", R"({"action":"changes","keys":[)" + key_text(world, placed) + "]}", &failed);
            check(!failed && says(answer, "Mine"), "changes: " + answer);
            answer = call_tool(endpoint, "prefab", R"({"action":"apply","keys":[)" + key_text(world, placed) + "]}", &failed);
            check(!failed && !says(answer, "Mine"), "apply: nothing of its own left: " + answer);
            const auto first_house = root_named(world, tile, "house");
            check(first_house && under(world, *first_house, "Mine"), "the other copy has it");
            check(world.undo().undo_name() == std::string("MCP: ") + tr("Apply to the prefab"), "a step of the undo: " + world.undo().undo_name());
        }
        answer = call_tool(endpoint, "prefab", R"({"action":"open","keys":[)" + key_text(world, placed) + "]}", &failed);
        check(!failed && world.open_prefab(), "open: " + answer);
        answer = call_tool(endpoint, "objects_tree", R"({"prefab":"Prefabs/house.prefab.json5"})", &failed);
        check(!failed && (says(answer, "\"total\":1") || says(answer, "\"total\": 1")), "objects_tree of a prefab: " + answer);
        answer = call_tool(endpoint, "prefab", R"({"action":"close"})", &failed);
        check(!failed && !world.open_prefab(), "close: " + answer);
        call_tool(endpoint, "prefab", R"({"action":"apply","keys":[]})", &failed);
        check(failed, "apply without a copy is refused");

        // A prefab put inside itself: refused to an AI client, and to who
        // types it into the copy's field; why is said there.
        const auto street_copy = root_named(world, tile, "street");
        const auto pair_here = root_named(world, world.prefab_scene("Prefabs/street.prefab.json5"), "Pair here");
        check(street_copy && pair_here, "the street, the pair in it");
        if (!street_copy || !pair_here) return 1;
        const auto its_file = [&] { return world.find(*pair_here)->get<scene::Prefab>()->file.path; };
        const auto pair_name = its_file(), refused = trf("%s would be inside itself.", "street");
        const auto pair_key = key_text(world, *pair_here);
        answer = call_tool(endpoint, "object_set", pair_key.substr(0, pair_key.size() - 1) + R"(,"component":"Prefab","fields":{"prefab":"prefabs//Street.prefab.json5"}})", &failed);
        check(failed && says(answer, refused) && its_file() == pair_name, "object_set: " + answer);
        check(objects.open_prefab("Prefabs/street.prefab.json5", street_copy, error), "the street opened: " + error);
        world.choose(std::vector{*pair_here});
        draw();
        draw();
        const auto type = [&](const char* text) {
            const auto field = ImHashStr("##v", 0, ImHashStr("prefab", 0, ImHashStr("##fields", 0, ImGui::FindWindowByName("###inspector_properties")->GetID("prefab_copy"))));
            ImGui::ActivateItemByID(field);
            draw();
            draw();
            check(ImGui::GetActiveID() == field, "typed into the copy's file");
            io.AddInputCharactersUTF8(text);
            draw();
            io.AddKeyEvent(ImGuiKey_Enter, true);
            draw();
            io.AddKeyEvent(ImGuiKey_Enter, false);
            draw();
            return draw();
        };
        const auto street_steps = world.undo().size();
        said = type("Prefabs/street.prefab.json5");
        check(its_file() == pair_name && says(said, refused) && !world.stepping() && world.undo().size() == street_steps, "the field: its file stays, and why is said: " + its_file());
        said = type("Prefabs//house.prefab.json5");
        check(its_file() == "Prefabs/house.prefab.json5" && !says(said, refused) && world.undo().size() == street_steps + 1, "another is taken by its own name: " + its_file());
        world.undo().undo();
        // The copy it is open at: not touched meanwhile, and why.
        for (const auto& [tool, action] : {std::pair{"objects_edit", "hide"}, std::pair{"objects_edit", "delete"}, std::pair{"prefab", "take_apart"}}) {
            answer = call_tool(endpoint, tool, std::string(R"({"action":")") + action + R"(","keys":[)" + key_text(world, *street_copy) + "]}", &failed);
            check(failed && says(answer, tr("a prefab is open at this copy: close it first")), std::string(action) + ": " + answer);
        }
        world.close_prefab();

        // Opened with none chosen (from "Assets"): at the copy nearest to
        // where the camera looks; none there, on the ground.
        glm::dvec3 looked{-318.0, 0.0, 14.0};
        bridge.ground_under = [&](float, float) {
            editor::SurfaceHit hit;
            hit.place.x = looked.x;
            hit.place.y = looked.y;
            hit.place.z = looked.z;
            return std::optional(hit);
        };
        draw();
        world.choose(std::span<const ObjectKey>{});
        check(objects.open_prefab("Prefabs/house.prefab.json5", std::nullopt, error) && world.open_prefab_copy() == placed, "opened at the nearest copy: " + error);
        world.close_prefab();
        world.choose(std::span<const ObjectKey>{});
        looked = {400.0, 2.0, 400.0};
        check(objects.open_prefab("Prefabs/house.prefab.json5", std::nullopt, error) && world.open_prefab(), "opened where there is no copy: " + error);
        const auto on_ground = world.open_prefab_place();
        check(on_ground && close_to(on_ground->position, looked), "on the ground the camera looks at");
        world.close_prefab();
        check(root_named(world, tile, "house") && !world.open_prefab_copy(), "closed: nothing left of it there");
        bridge.ground_under = nullptr;

        // A prefab's picture for the Assets window: all of it as it stands,
        // what is switched off left out; edited, another is asked for and
        // the last one shown till it is there.
        std::map<std::string, editor::ThumbnailScene> asked; // by the pictures' names
        std::set<std::string> drawn;                         // made
        bridge.scene_thumbnail = [&](const std::string& name, const std::function<editor::ThumbnailScene()>& what) -> editor::Thumbnail {
            if (!asked.contains(name) && what) asked.emplace(name, what());
            if (!drawn.contains(name)) return {};
            return {.state = editor::Thumbnail::State::ready, .error = name};
        };
        using State = editor::Thumbnail::State;
        const auto quarter = glm::angleAxis(glm::radians(90.0f), glm::vec3{0.0f, 1.0f, 0.0f});
        const auto off = world.create_model("SHAPES/off.s", {.position = {99.0, 0.0, 200.0}}, "Off", error);
        const auto turned = world.create_model("SHAPES/turned.s", {.position = {101.0, 0.0, 200.0}, .rotation = quarter, .scale = {1.0f, 2.0f, 1.0f}}, "Turned", error);
        const auto post = world.create_model("SHAPES/post.s", {.position = {100.0, 0.0, 200.0}}, "Post", error);
        const auto lamp = post ? world.create_empty({}, "Lamp", *post) : std::nullopt;
        check(off && turned && post && lamp, "a street corner: " + error);
        if (!off || !turned || !post || !lamp) return 1;
        world.touch(*lamp);
        world.find(*lamp)->transform().position = {0.0, 5.0, 2.0};
        world.find(*lamp)->add<scene::Light>().colour = {1.0f, 0.5f, 0.0f};
        world.touch(*off);
        world.find(*off)->active = false;
        world.changed(tile);
        world.commit("Lamp");
        // (The dialog shows what it will be: the chosen, as they stand. In the
        // middle, wherever it was shown last: the window had another size.)
        const auto dialog = std::string(tr("Make a prefab")) + "###make_prefab";
        ImGui::SetWindowPos(dialog.c_str(), {10.0f, 10.0f});
        world.choose(std::vector{*off, *turned, *post});
        objects.ask_prefab();
        draw();
        draw();
        draw();
        const auto* box = ImGui::FindWindowByName(dialog.c_str());
        const auto middle = box ? box->Rect().GetCenter() : ImVec2{};
        check(std::abs(middle.x - ImGui::GetIO().DisplaySize.x * 0.5f) <= 1.0f && std::abs(middle.y - ImGui::GetIO().DisplaySize.y * 0.5f) <= 1.0f,
              "the dialog in the middle: " + std::to_string(middle.x) + ", " + std::to_string(middle.y));
        check(asked.size() == 1 && asked.begin()->second.models.size() == 2 && asked.begin()->second.lamps.size() == 1, "the dialog's picture: what is chosen");
        if (asked.size() == 1 && asked.begin()->second.models.size() == 2) {
            const auto& models = asked.begin()->second.models;
            const auto apart = glm::length(glm::vec3(models[0].place[3] - models[1].place[3]));
            check(std::abs(apart - 1.0f) < 1e-4f && models[0].file != models[1].file, "a metre apart, as they stand: " + std::to_string(apart));
        }
        // (Something else chosen meanwhile, an AI client's: these all the same.)
        world.choose_none();
        check(says(draw(), trf("Objects: %zu. A copy of the prefab will stand here.", std::size_t{3})), "the dialog keeps to what it was asked for");
        press(dialog.c_str(), tr("Cancel"));
        check(!says(draw(), "Content/Prefabs/") && !fs::exists(made->content() / "Prefabs" / "Post.prefab.json5"), "cancelled: nothing made");
        asked.clear();
        const auto corner = world.make_prefab(std::vector{*off, *turned, *post}, "Prefabs/corner.prefab.json5", error);
        check(corner.has_value(), "the corner a prefab: " + error);
        auto shown = objects.prefab_picture("Prefabs/corner.prefab.json5");
        check(shown.state == State::waiting && asked.size() == 1, "its picture is asked for: " + std::to_string(asked.size()));
        if (asked.size() != 1) return 1;
        const auto first = asked.begin()->first;
        const auto& whole = asked.begin()->second;
        check(whole.route == "Prefab_test" && whole.models.size() == 2 && whole.lamps.size() == 1,
              "two models and a lamp in it: " + std::to_string(whole.models.size()) + ", " + std::to_string(whole.lamps.size()));
        for (const auto& model : whole.models) {
            const glm::vec3 at(model.place[3]), east(model.place[0]), top(model.place[1]);
            const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-3f; };
            if (model.file == "SHAPES/turned.s") check(near(at, {1.0f, 0.0f, 0.0f}) && near(east, {0.0f, 0.0f, -1.0f}) && near(top, {0.0f, 2.0f, 0.0f}), "the turned one stands as it is placed");
            else check(model.file == "SHAPES/post.s" && near(at, {0.0f, 0.0f, 0.0f}) && near(east, {1.0f, 0.0f, 0.0f}), "the post in the middle: " + model.file);
        }
        check(whole.lamps.size() == 1 && glm::length(whole.lamps[0].position - glm::vec3{0.0f, 5.0f, 2.0f}) < 1e-3f && whole.lamps[0].colour.g == 0.5f, "the lamp above it, its colour");
        drawn.insert(first);
        shown = objects.prefab_picture("Prefabs/corner.prefab.json5");
        check(shown.state == State::ready && shown.error == first, "made: shown");
        const auto corner_scene = world.prefab_scene("Prefabs/corner.prefab.json5");
        const auto own_post = root_named(world, corner_scene, "Post");
        check(own_post.has_value(), "the prefab's own post");
        if (!own_post) return 1;
        world.touch(*own_post);
        world.find(*own_post)->transform().position.x += 3.0;
        world.changed(corner_scene);
        check(objects.prefab_picture("Prefabs/corner.prefab.json5").error == first && asked.size() == 1, "while it is dragged: the last one, none asked for");
        world.commit("Move");
        shown = objects.prefab_picture("Prefabs/corner.prefab.json5");
        check(shown.error == first && asked.size() == 2, "changed: another asked for, the last one till then");
        for (const auto& [name, _] : asked) drawn.insert(name);
        shown = objects.prefab_picture("Prefabs/corner.prefab.json5");
        check(shown.state == State::ready && shown.error != first, "then the new one");
        world.undo().undo();
        check(objects.prefab_picture("Prefabs/corner.prefab.json5").error == first && asked.size() == 2, "undone: the first again");
        shown = objects.prefab_picture("Prefabs/bad.prefab.json5");
        check(shown.state == State::failed && !shown.error.empty(), "one that does not read: why: " + shown.error);
        const int toasts = ui::look::toast_count();
        // One with a sick prefab inside opens, and what is wrong is said.
        write(made->content() / "Prefabs" / "sick.prefab.json5",
              R"({ format: "openrts.scene", version: 1, objects: [ { id: 1, name: "Sick", components: [ { type: "Prefab", prefab: "Prefabs/bad.prefab.json5" } ] } ] })");
        const auto ground = std::exchange(bridge.ground_under, [](float, float) { return std::optional(editor::SurfaceHit{}); });
        answer = call_tool(endpoint, "prefab", R"({"action":"open","file":"Prefabs/sick.prefab.json5"})", &failed);
        bridge.ground_under = ground;
        check(!failed && world.open_prefab() && says(answer, "Prefabs/bad.prefab.json5") && ui::look::toast_count() == toasts + 1, "opened with a sick one inside: " + answer);
        world.close_prefab();
        check(!objects.open_asked("Prefabs/bad.prefab.json5") && !world.open_prefab(), "nor does it open");
        check(!objects.open_asked("Prefabs/bad.prefab.json5") && ui::look::toast_count() == toasts + 1, "and why is said over the picture, in one place");
        check(!objects.open_prefab("Prefabs/bad.prefab.json5", std::nullopt, error) && says(error, "Prefabs/bad.prefab.json5"), "what it says: " + error);

        // Taken apart: the same objects at the same places, their own now;
        // the prefab goes on without them.
        const auto models_at = [&](const ObjectKey& group) {
            std::map<std::string, glm::dvec3> out;
            std::vector<const scene::Object*> stack{world.find(group)};
            while (!stack.empty()) {
                const auto* object = stack.back();
                stack.pop_back();
                if (!object) continue;
                stack.insert(stack.end(), object->children().begin(), object->children().end());
                if (const auto* model = object->get<scene::Model>())
                    if (const auto pose = world.route_pose({group.scene, object->id()})) out[model->file.path] = pose->position;
            }
            return out;
        };
        const auto turned_part = under(world, *corner, "Turned");
        check(turned_part.has_value(), "the corner's turned one");
        if (!turned_part) return 1;
        world.touch(*turned_part);
        world.find(*turned_part)->transform().position.x += 2.0;
        world.changed(tile);
        world.commit("Move");
        const auto places = models_at(*corner);
        check(places.size() == 3 && world.prefab_changes(*corner).size() == 1, "three models, one moved in this copy");
        game.take(world);
        const auto turned_places = game.places("SHAPES/turned.s"), post_places = game.places("SHAPES/post.s");
        check(world.take_apart(std::vector{*corner}), "taken apart");
        const auto* group = world.find(*corner);
        check(group && !group->get<scene::Prefab>() && group->name == "corner" && group->children().size() == 3
                  && std::none_of(group->children().begin(), group->children().end(),
                                  [](const scene::Object* child) { return child->get<scene::PrefabPart>() != nullptr; }),
              "a group of objects of its own");
        const auto off_one = under(world, *corner, "Off");
        check(models_at(*corner) == places && off_one && !world.find(*off_one)->active, "each where it stood, the one switched off still off");
        game.take(world);
        check(game.places("SHAPES/turned.s") == turned_places && game.places("SHAPES/post.s") == post_places && !turned_places.empty() && !post_places.empty(),
              "the game has the same models: " + text_of(game.places("SHAPES/turned.s")) + text_of(game.places("SHAPES/post.s")));
        world.touch(*own_post);
        world.find(*own_post)->transform().position.x += 3.0;
        world.changed(corner_scene);
        world.commit("Move");
        check(models_at(*corner) == places, "the prefab changed: not these");
        world.undo().undo();
        world.undo().undo();
        group = world.find(*corner);
        check(group && group->get<scene::Prefab>() && group->name.empty() && models_at(*corner) == places && world.prefab_changes(*corner).size() == 1,
              "undone: the copy again, its own change in it");
        world.undo().redo();
        check(!world.find(*corner)->get<scene::Prefab>() && models_at(*corner) == places, "and done again");
        world.undo().undo();

        // Dragged from the Assets window as a model is: it follows the ground
        // under the cursor, let go it stands there, chosen; let go elsewhere,
        // nothing is left of it.
        frame.edit_camera.valid = true;
        bridge.ground_under = [&](const float x, const float y) {
            editor::SurfaceHit on;
            on.place.x = 500.0 + x * 100.0;
            on.place.z = 500.0 + y * 100.0;
            return std::optional(on);
        };
        ImVec2 seen_at, seen_size; // the picture's
        const auto drag_frame = [&](const ImVec2 mouse, const bool held) {
            io.AddMousePosEvent(mouse.x, mouse.y);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, held);
            ImGui::NewFrame();
            objects.update({.frame = &frame, .bridge = &bridge, .project = &*made, .snap = &snap});
            ImGui::SetNextWindowPos({0.0f, 0.0f});
            ImGui::SetNextWindowSize({250.0f, 120.0f});
            ImGui::Begin("files", nullptr, ImGuiWindowFlags_NoDecoration);
            ImGui::Button("a prefab", {200.0f, 80.0f});
            if (ImGui::BeginDragDropSource()) {
                const std::string file = "Prefabs/house.prefab.json5";
                ImGui::SetDragDropPayload("OPENRTS_PREFAB", file.data(), file.size());
                ImGui::EndDragDropSource();
            }
            ImGui::End();
            ImGui::SetNextWindowPos({300.0f, 0.0f});
            ImGui::SetNextWindowSize({800.0f, 800.0f});
            ImGui::Begin("the world", nullptr, ImGuiWindowFlags_NoDecoration);
            seen_at = ImGui::GetCursorScreenPos();
            seen_size = ImGui::GetContentRegionAvail();
            ImGui::InvisibleButton("##world", seen_size);
            const bool hovered = ImGui::IsItemHovered();
            ui::set_game_view({.pos = seen_at, .size = seen_size}, ImGui::GetWindowDrawList());
            objects.draw_in_picture(seen_at, seen_size, hovered);
            ImGui::End();
            ImGui::Render();
        };
        const ImVec2 from{60.0f, 50.0f};
        const auto in_view = [&](const float x, const float y) { return ImVec2{seen_at.x + seen_size.x * x, seen_at.y + seen_size.y * y}; };
        const auto take_it = [&] {
            for (int i = 0; i < 3; ++i) drag_frame(from, false);
            drag_frame(from, true);
            drag_frame({from.x + 40.0f, from.y}, true);
        };
        const auto before_drag = world.scene(tile)->size();
        game.take(world);
        const auto houses = game.places("SHAPES/house.s").size();
        take_it();
        for (int i = 0; i < 3; ++i) drag_frame(in_view(0.25f, 0.25f), true);
        game.take(world);
        check(world.stepping() && game.has("SHAPES/house.s", {525.0, 0.0, 525.0}), "it is under the cursor while it is dragged");
        for (int i = 0; i < 2; ++i) drag_frame(in_view(0.5f, 0.75f), true);
        game.take(world);
        check(game.has("SHAPES/house.s", {550.0, 0.0, 575.0}) && game.places("SHAPES/house.s").size() == houses + 1, "it follows the cursor");
        drag_frame(in_view(0.5f, 0.75f), false);
        drag_frame(in_view(0.5f, 0.75f), false);
        const auto dropped = world.choice().size() == 1 ? world.find(world.choice()[0]) : nullptr;
        const auto stands = dropped ? world.route_pose(world.choice()[0]) : std::nullopt;
        check(!world.stepping() && dropped && dropped->get<scene::Prefab>() && stands && close_to(stands->position, {550.0, 0.0, 575.0}), "let go: it stands there, chosen");
        check(world.undo().undo_name() == tr("Place a prefab"), "one step: " + world.undo().undo_name());
        world.undo().undo();
        take_it();
        for (int i = 0; i < 3; ++i) drag_frame(in_view(0.25f, 0.25f), true);
        check(world.stepping(), "dragged once more");
        for (int i = 0; i < 3; ++i) drag_frame({1400.0f, 880.0f}, true);
        drag_frame({1400.0f, 880.0f}, false);
        drag_frame({1400.0f, 880.0f}, false);
        game.take(world);
        check(!world.stepping() && world.scene(tile)->size() == before_drag && game.places("SHAPES/house.s").size() == houses, "let go outside: nothing is left");
        ui::clear_game_view();
        bridge.ground_under = nullptr;
        frame.edit_camera.valid = false;

        objects.update({.frame = nullptr, .bridge = &bridge, .project = nullptr});
        // (With no route open: what to do.)
        check(!objects.open_asked("Prefabs/house.prefab.json5"), "no route: none opens");
        check(!objects.open_prefab("Prefabs/house.prefab.json5", std::nullopt, error)
                  && error == tr("A prefab opens in the project's route: open the route first (the button over the Edit picture)."),
              "said: " + error);
        ImGui::DestroyContext();
    }

    sick_inside(work);
    held_files(work);
    one_file(work);
    regrouped(work);
    of_a_group_off(work);
    where_it_is_open(work);
    odd_scenes(work);
    many(work);

    fs::remove_all(work, ec);
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "editor prefabs: ok\n";
    return 0;
}
