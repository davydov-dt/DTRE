// The map editor's live world (docs/editor.md 3.1, editor/world.hpp): a
// small project built into a route, the World over it; its steps through the
// undo and back, an edit of several objects at once, copy and paste into
// another tile, a light (a Light component as the object's lamp), a model's
// lamps (shared by its placements, saved into its .openrts), a root
// that left its tile moving into that tile's scene, the changes the game's
// streamer gets, the scenes saved.

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <string>
#include <vector>

#include <imgui.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/shape_override.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/ui/text.hpp>

#include "objects.hpp"

using namespace openrts;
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

// The last change of the object `uid` in tile (x, z), if any.
const editor::PlacementChange* change_of(const std::vector<editor::PlacementChange>& changes, const std::int32_t x, const std::int32_t z,
                                         const std::uint32_t uid) {
    const editor::PlacementChange* found = nullptr;
    for (const auto& c : changes)
        if (c.tile_x == x && c.tile_z == z && c.uid == uid) found = &c;
    return found;
}

// A tool's call as an AI client sends it; its answer's first text.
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

std::uint32_t uid_of(editor::World& world, const editor::ObjectKey& key) {
    const auto* object = world.find(key);
    const auto* link = object ? object->get<scene::MstsLink>() : nullptr;
    return link ? link->uid : 0;
}

} // namespace

int main() {
    const auto work = fs::temp_directory_path() / "openrts-editor-world-test";
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string error;
    const auto made = project::create_project(work / "p", "World", "World_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return 1;
    write(made->content() / "World_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( World_test ) )\n");
    const auto out = work / "out" / "World_test";
    const auto built = project::build_project(*made, {.output = out, .jobs = 2, .version = "test"});
    check(built.ok(), "the project builds: " + built.error);

    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/World_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/World_test"));
    check(content && content->kind() == assets::RouteContent::Kind::openrts, "the built route is openRTS's");

    editor::World world;
    check(world.attach(*made, content, error) && world.active(), "the world attaches to the project's route: " + error);
    (void)world.take_changes();

    // A model placed: one step, one change for the streamer.
    const auto a = world.create_model("SHAPES/a.s", {.tile_x = 0, .tile_z = 0, .position = {10.0, 0.0, 20.0}}, "A", error);
    check(a.has_value(), "a model placed: " + error);
    if (!a) return 1;
    const auto uid_a = uid_of(world, *a);
    check(uid_a != 0, "it has a UiD in its tile");
    auto changes = world.take_changes();
    const auto* placed = change_of(changes, 0, 0, uid_a);
    check(placed && placed->placement && placed->placement->shape_file == fs::path("SHAPES/a.s") && placed->placement->position.x == 10.0f,
          "the streamer gets the placement");
    check(world.undo().size() == 1 && world.undo().can_undo(), "one step on the stack");

    // Moved: a step; undone and redone, the streamer told each time.
    world.touch(*a);
    auto pose = *world.route_pose(*a);
    pose.position.x = 15.0;
    world.set_route_pose(*a, pose);
    check(world.commit("Move"), "the move is a step");
    changes = world.take_changes();
    placed = change_of(changes, 0, 0, uid_a);
    check(placed && placed->placement && placed->placement->position.x == 15.0f, "moved: the new place");
    check(world.undo().undo_name() == "Move", "the step's name");
    world.undo().undo();
    check(world.route_pose(*a)->position.x == 10.0, "undone: back where it was");
    changes = world.take_changes();
    placed = change_of(changes, 0, 0, uid_a);
    check(placed && placed->placement && placed->placement->position.x == 10.0f, "undone: the streamer told");
    world.undo().redo();
    check(world.route_pose(*a)->position.x == 15.0, "redone");
    (void)world.take_changes();

    // A duplicate: its own UiD; then both scaled in one step.
    const auto copies = world.duplicate(std::vector{*a});
    check(copies.size() == 1, "duplicated");
    if (copies.size() != 1) return 1;
    const auto b = copies[0];
    check(uid_of(world, b) != 0 && uid_of(world, b) != uid_a, "the duplicate has a UiD of its own");
    for (const auto& key : {*a, b}) {
        world.touch(key);
        world.find(key)->transform().scale = glm::vec3{2.0f};
        world.changed(key.scene);
    }
    check(world.commit("Scale"), "the edit of two objects is one step");
    world.undo().undo();
    check(world.find(*a)->transform().scale.x == 1.0f && world.find(b)->transform().scale.x == 1.0f, "one undo: both back");
    world.undo().redo();
    check(world.find(*a)->transform().scale.x == 2.0f && world.find(b)->transform().scale.x == 2.0f, "one redo: both again");
    (void)world.take_changes();

    // Copied and pasted into another tile: new ids, that tile's UiDs.
    const auto text = world.copy(std::vector{*a});
    check(!text.empty(), "copied as text");
    const auto pasted = world.paste(text, editor::RoutePose{.tile_x = 1, .tile_z = 0, .position = {-500.0, 0.0, 0.0}}, error);
    check(pasted.size() == 1 && pasted[0].scene == editor::SceneKey::tile(1, 0) && pasted[0].id != a->id, "pasted into tile (1, 0): " + error);
    if (pasted.size() == 1) {
        const auto* link = world.find(pasted[0])->get<scene::MstsLink>();
        check(link && link->tile_x == 1 && link->tile_z == 0 && link->uid != 0, "its link is its new tile's");
        check(world.route_pose(pasted[0])->position.x == -500.0, "where it was pasted");
        changes = world.take_changes();
        check(change_of(changes, 1, 0, link ? link->uid : 0) != nullptr, "the streamer gets the other tile's object");
    }

    // A light under the model: its lamp in the placement, a UiD of its own.
    const auto lamp = world.create_empty({}, "Lamp", *a);
    check(lamp.has_value(), "an empty object under the model");
    if (lamp) {
        world.touch(*lamp);
        auto& light = world.find(*lamp)->add<scene::Light>();
        light.range = 20.0f;
        light.half_angle = 45.0f;
        light.colour = glm::vec3{1.0f, 0.5f, 0.0f};
        world.find(*lamp)->transform().position = {0.0, 2.0, 0.0};
        world.changed(lamp->scene);
        check(world.commit("Make a light"), "the light is a step");
        const auto uid_lamp = uid_of(world, *lamp);
        check(uid_lamp != 0 && uid_lamp != uid_a && uid_lamp != uid_of(world, b), "the light has a UiD of its own");
        changes = world.take_changes();
        placed = change_of(changes, 0, 0, uid_lamp);
        check(placed && placed->placement && placed->placement->shape_file.empty() && placed->placement->lights.size() == 1, "its placement: a lamp, no model");
        if (placed && placed->placement && placed->placement->lights.size() == 1) {
            const auto& l = placed->placement->lights[0];
            check(l.flags.find("light_cone") != std::string::npos && l.flags.find("running") != std::string::npos, "a cone, always lit");
            check(std::abs(l.points_to[2] - 20.0f) < 1e-4f && std::abs(l.radius[0] - 20.0f) < 1e-3f, "its reach and its spread (45 degrees)");
            check(l.colour == 0xFFFF8000u, "its colour");
            // Under the model (x 15, scale 2): two metres up the model's axis, doubled.
            check(std::abs(placed->placement->position.x - 15.0f) < 1e-4f && std::abs(placed->placement->position.y - 4.0f) < 1e-4f,
                  "placed with its parent's pose");
        }
        world.undo().undo();
        changes = world.take_changes();
        placed = change_of(changes, 0, 0, uid_lamp);
        check(placed && (!placed->placement || placed->placement->lights.empty()), "the light undone: the lamp gone");
        world.undo().redo();
        (void)world.take_changes();
    }

    // A root moved out of its tile: into that tile's scene, its id kept.
    world.touch(b);
    pose = *world.route_pose(b);
    pose.position.x = 1110.0;
    world.set_route_pose(b, pose);
    world.commit("Move far");
    const auto moved = world.moved().find(b);
    check(moved != world.moved().end() && moved->second.scene == editor::SceneKey::tile(1, 0) && moved->second.id == b.id,
          "moved into tile (1, 0), the same id");
    if (moved != world.moved().end()) {
        const auto there = world.route_pose(moved->second);
        check(there && there->tile_x == 1 && std::abs(there->position.x - (1110.0 - 2048.0)) < 1e-6, "in that tile's metres");
    }
    world.undo().undo();
    check(world.find(b) && world.route_pose(b)->position.x == 15.0, "undone: back in its tile");

    // Deleted and back.
    world.destroy(std::vector{*a});
    check(!world.find(*a), "deleted");
    changes = world.take_changes();
    placed = change_of(changes, 0, 0, uid_a);
    check(placed && !placed->placement, "the streamer: gone");
    world.undo().undo();
    check(world.find(*a) && world.find(*a)->get<scene::Model>(), "undone: back with its model");

    // The order among the parent's too: a group made of some, some
    // deleted, one moved in the hierarchy, undone and done again.
    {
        std::vector<editor::ObjectKey> row;
        for (int i = 0; i < 6; ++i)
            if (const auto made_one = world.create_model("SHAPES/a.s", {.tile_x = 5, .tile_z = 5, .position = {10.0 * i, 0.0, 0.0}}, std::to_string(i), error))
                row.push_back(*made_one);
        check(row.size() == 6, "a row of six: " + error);
        const auto order = [&] {
            std::string names;
            for (const auto& key : row)
                if (const auto* any = world.find(key)) {
                    for (const auto* root : any->scene().roots()) names += root->name + (root->children().empty() ? "" : "(" + std::to_string(root->children().size()) + ")") + " ";
                    break;
                }
            return names;
        };
        const auto both_ways = [&](const std::string& what) {
            const auto done = order();
            world.undo().undo();
            check(order() == "0 1 2 3 4 5 ", what + ", undone: " + order());
            world.undo().redo();
            check(order() == done, what + ", done again: " + order() + "for " + done);
            world.undo().undo();
            check(order() == "0 1 2 3 4 5 ", what + ", undone again: " + order());
        };
        check(order() == "0 1 2 3 4 5 ", "in the order they were made: " + order());
        check(world.group(std::vector{row[0], row[1], row[3]}, "G").has_value(), "three of them a group");
        both_ways("a group");
        world.destroy(std::vector{row[4], row[1], row[2]});
        both_ways("three deleted");
        check(world.set_parent(row[4], std::nullopt, 1), "one put second");
        both_ways("one moved up");
        check(world.set_parent(row[0], row[5], 0), "one under another");
        both_ways("one under another");
        for (std::size_t i = 0; i < row.size(); ++i) world.undo().undo();
        (void)world.take_changes();
    }

    // The names: a track's length where it was given none, or an old one
    // named by its undo step, in either language; a group's count.
    {
        const auto track_key = editor::SceneKey::track_scene();
        const auto track = world.make_object(track_key, "");
        check(track.has_value(), "a track made");
        if (track) {
            auto* object = world.find(*track);
            object->add<track::TrackAlignment>().points = {{.position = {0.0, 0.0}}, {.position = {300.0, 400.0}}};
            const auto length = ui::trf("Track, %.0f m", 500.0);
            check(editor::World::label(*object) == length, "named by its length: " + editor::World::label(*object));
            for (const char* name : {"Draw track", "Нарисовать путь", "Track beside", "Путь рядом", "formula"}) {
                object->name = name;
                check(editor::World::own_name(*object).empty() && editor::World::label(*object) == length, std::string("a step's name is none: ") + name);
            }
            check(editor::World::track_label(object, 0) == length, "an item's line names no path of a drawn track");
            object->name = "Draw track 2";
            check(editor::World::own_name(*object) == "Draw track 2" && editor::World::label(*object) == "Draw track 2", "a name given stays");
            object->get<track::TrackAlignment>()->points.back().position = {600.0, 800.0};
            object->name.clear();
            check(editor::World::label(*object) == ui::trf("Track, %.0f m", 1000.0), "its length again when it changed: " + editor::World::label(*object));
            world.cancel();
        }
        check(!editor::World::track_label(nullptr, 3).empty(), "a track that is gone");
        const editor::RoutePose at{.tile_x = 6, .tile_z = 6};
        const auto one = world.create_model("SHAPES/a.s", at, "one", error), two = world.create_model("SHAPES/a.s", at, "two", error);
        const auto group = one && two ? world.group(std::vector{*one, *two}) : std::nullopt;
        check(group && world.find(*group)->name.empty() && editor::World::label(*world.find(*group)) == ui::trf("Group, objects: %zu", std::size_t{2}),
              "a group with no name");
        if (group) {
            auto* object = world.find(*group);
            object->name = "Сгруппировать";
            check(editor::World::own_name(*object).empty(), "a group named by its step has none");
            object->name.clear();
            world.choose_none();
            world.choose_all(editor::SceneKey::tile(6, 6));
            check(world.choice().size() == 3, "all of a tile chosen: " + std::to_string(world.choice().size()));
            world.choose_none();
            for (int i = 0; i < 3; ++i) world.undo().undo();
        }
        (void)world.take_changes();
    }

    // Saved: the changed scenes written, read back by the next World.
    check(!world.unsaved().empty(), "unsaved scenes");
    check(world.save(error), "saved: " + error);
    check(world.unsaved().empty() && fs::exists(world.file_of(editor::SceneKey::tile(0, 0))) && fs::exists(world.file_of(editor::SceneKey::tile(1, 0))),
          "the tiles' scenes written");
    {
        editor::World again;
        check(again.attach(*made, content, error), "attaches again");
        auto* tile = again.scene(editor::SceneKey::tile(0, 0));
        std::size_t lights = 0, models = 0;
        if (tile)
            for (const auto* object : tile->ordered()) {
                if (object->get<scene::Light>()) ++lights;
                if (object->get<scene::Model>()) ++models;
            }
        check(models == 2 && lights == 1, "read back: two models and the light (" + std::to_string(models) + ", " + std::to_string(lights) + ")");
    }
    world.detach();

    // A model's lamps (docs/editor.md 3.1): children made by the editor,
    // shared by the model's placements, written into its .openrts.
    {
        formats::ShapeLight side{.position = {1.0f, 5.0f, 0.0f}, .points_to = {3.0f, 4.0f, 1.0f}, .colour = 0xFF20A0FFu, .name = "Side"};
        side.attenuation = {2.0f, 0.25f, 0.5f};
        {
            scene::Scene scratch;
            auto& o = scratch.create("lamp");
            assets::set_model_lamp(o, side, 1);
            const auto back = assets::model_lamp_light(o);
            bool same = back.colour == side.colour && back.name == side.name && back.attenuation == side.attenuation;
            for (int k = 0; k < 3; ++k)
                same = same && std::abs(back.position[k] - side.position[k]) < 1e-5f && std::abs(back.points_to[k] - side.points_to[k]) < 1e-4f;
            check(same, "a lamp as an object and back: the same lamp");
        }
        const std::vector<formats::ShapeLight> two{formats::ShapeLight{.position = {0.0f, 5.0f, 0.0f}, .points_to = {0.0f, 0.0f, 0.0f}, .colour = 0xFFFF0000u},
                                                   side};
        editor::World lit;
        std::vector<formats::ShapeLight> shown;
        int sunk = 0;
        lit.set_lamps(
            [&](const std::string& model) -> std::optional<editor::LampSource> {
                if (model == "SHAPES/lamp.s") return editor::LampSource{.shape = "ROUTES/World_test/SHAPES/lamp.s", .lights = two};
                if (model == "SHAPES/far.s") return editor::LampSource{.shape = "GLOBAL/SHAPES/far.s", .lights = two};
                return std::nullopt;
            },
            [&](const std::string& shape, const std::vector<formats::ShapeLight>& lights) {
                if (shape == "ROUTES/World_test/SHAPES/lamp.s") shown = lights, ++sunk;
            });
        check(lit.attach(*made, content, error), "attaches for the lamps");
        const auto p = lit.create_model("SHAPES/lamp.s", {.tile_x = 0, .tile_z = 0, .position = {50.0, 0.0, 50.0}}, "P", error);
        const auto q = lit.create_model("SHAPES/lamp.s", {.tile_x = 0, .tile_z = 0, .position = {60.0, 0.0, 50.0}}, "Q", error);
        const auto far = lit.create_model("SHAPES/far.s", {.tile_x = 0, .tile_z = 0, .position = {70.0, 0.0, 50.0}}, "F", error);
        check(p && q && far, "lamp models placed");
        if (!p || !q || !far) return 1;
        const auto lamps_of = [&](const editor::ObjectKey& key) {
            std::vector<editor::ObjectKey> out;
            for (const auto* child : lit.find(key)->children())
                if (const auto* m = child->get<scene::ModelLamp>()) {
                    if (out.size() <= m->index) out.resize(m->index + 1);
                    out[m->index] = {key.scene, child->id()};
                }
            return out;
        };
        check(lamps_of(*p).size() == 2 && lamps_of(*q).size() == 2, "each placement shows the model's two lamps");
        check(lit.model_lamp(lamps_of(*p)[0]) && !lit.model_lamp(*p), "a lamp is the model's, the model not");
        check(!lit.why_fixed(lamps_of(*far)[0]).empty(), "a lamp of a model outside the project is not edited here");
        check(lit.why_fixed(lamps_of(*p)[0]).empty(), "one of the project's model is");
        check(!lit.set_parent(lamps_of(*p)[0], std::nullopt, 0), "a lamp keeps its model");
        check(lit.save(error), "saved: " + error);

        // One lamp recoloured: the model's at every placement, the game's,
        // the scene left saved (the lamp is not in it).
        const auto first = lamps_of(*p)[0];
        lit.touch(first);
        lit.find(first)->get<scene::ModelLamp>()->colour = {0.0f, 1.0f, 0.0f};
        lit.changed(first.scene);
        check(lit.commit("Recolour"), "a lamp's change is a step");
        const auto colour_q = [&] { return lit.find(lamps_of(*q)[0])->get<scene::ModelLamp>()->colour; };
        check(colour_q() == glm::vec3(0.0f, 1.0f, 0.0f), "the other placement's lamp too");
        check(sunk > 0 && shown.size() == 2 && shown[0].colour == 0xFF00FF00u, "the game gets the model's lamps");
        check(lit.unsaved().empty() && lit.unsaved_models().size() == 1, "the model unsaved, the scene not");
        lit.undo().undo();
        check(colour_q() == glm::vec3(1.0f, 0.0f, 0.0f) && shown[0].colour == 0xFFFF0000u, "undone everywhere");
        lit.undo().redo();
        check(colour_q() == glm::vec3(0.0f, 1.0f, 0.0f), "redone");

        // Deleted: the model loses it; duplicated: gains one.
        lit.destroy(std::vector{lamps_of(*q)[1]});
        check(lamps_of(*p).size() == 1 && lamps_of(*q).size() == 1 && shown.size() == 1, "a lamp deleted: gone from every placement");
        const auto copy = lit.duplicate(std::vector{lamps_of(*q)[0]});
        check(copy.size() == 1 && lamps_of(*p).size() == 2 && shown.size() == 2, "a lamp duplicated: one more at every placement");
        lit.undo().undo();
        lit.undo().undo();
        check(lamps_of(*p).size() == 2 && shown.size() == 2 && shown[1].name == "Side", "both undone: the lamps as they were");
        // A model deleted with its lamp chosen: the model goes, the lamp
        // stays the model's.
        const auto r = lit.create_model("SHAPES/lamp.s", {.tile_x = 0, .tile_z = 0, .position = {80.0, 0.0, 50.0}}, "R", error);
        check(r.has_value(), "a third placement");
        if (r) lit.destroy(std::vector{*r, lamps_of(*r)[0]});
        check(r && !lit.find(*r) && shown.size() == 2 && lamps_of(*p).size() == 2, "deleted with its lamp: the model's lamps stay");

        check(lit.save(error), "saved with the lamps: " + error);
        std::ifstream file(made->content() / "SHAPES" / "lamp.s.openrts", std::ios::binary);
        const auto over = formats::parse_shape_override(std::string((std::istreambuf_iterator<char>(file)), {}));
        check(over.lights && over.lights->size() == 2 && (*over.lights)[0].colour == 0xFF00FF00u && (*over.lights)[1].name == "Side",
              "the model's .openrts in the project's Content has its lamps");
        check(lit.unsaved_models().empty(), "nothing left unsaved");
        std::ifstream scene_file(made->scenes() / "tiles" / "0_0.scene.json5", std::ios::binary);
        const std::string scene_text((std::istreambuf_iterator<char>(scene_file)), {});
        check(!scene_text.empty() && scene_text.find("ModelLamp") == std::string::npos, "the scene does not hold the lamps");
        lit.detach();
    }

    // The MCP's object tools (as an AI client calls them): one made, read,
    // undone as one step.
    {
        ImGui::CreateContext();
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        editor::ObjectsEditor objects;
        objects.add_tools(endpoint);
        editor::FrameState frame;
        frame.route_content = content;
        const editor::Bridge bridge;
        objects.update({.frame = &frame, .bridge = &bridge, .project = &*made});
        check(objects.active(), "the objects editor attaches");
        bool failed = true;
        const auto created = call_tool(endpoint, "object_create", R"({"model":"SHAPES/c.s","name":"C","tile_x":0,"tile_z":0,"x":100,"y":5,"z":-50})", &failed);
        check(!failed, "object_create: " + created);
        const auto described = core::json5::parse(created);
        const auto* id = described.ok() ? described.value->find("id") : nullptr;
        check(id && id->is_number(), "it answers the object");
        if (id && id->is_number()) {
            const editor::ObjectKey key{editor::SceneKey::tile(0, 0), static_cast<scene::ObjectId>(id->number)};
            check(objects.world().find(key) != nullptr && objects.world().route_pose(key)->position.x == 100.0, "made where asked");
            check(objects.world().undo().undo_name() == std::string("MCP: ") + ui::tr("Place a model"), "one step, named: " + objects.world().undo().undo_name());
            const auto read = call_tool(endpoint, "object_read", R"({"tile_x":0,"tile_z":0,"id":)" + std::to_string(key.id) + "}", &failed);
            check(!failed && read.find("SHAPES/c.s") != std::string::npos, "object_read: its model");
            call_tool(endpoint, "object_create", R"({"model":"SHAPES/c.s","tile_x":0,"tile_z":0,"x":1})", &failed);
            check(failed, "object_create without z refused");
            // Lists and structures, whole, as object_read shows them.
            const auto set = call_tool(endpoint, "object_set",
                                       R"({"tile_x":0,"tile_z":0,"id":)" + std::to_string(key.id)
                                           + R"(,"add_component":"MstsSpeedPost","component":"MstsSpeedPost","fields":{"digit_texture":"digits.ace",)"
                                             R"("signs":[{"x":1,"y":2,"z":3,"turn":0.5},{"x":-1}],"text_size":[0.3,0.2,0],"none":1}})",
                                       &failed);
            const auto* post = objects.world().find(key)->get<assets::MstsSpeedPost>();
            check(!failed && post && post->digit_texture == "digits.ace" && post->signs.size() == 2 && post->signs[0].y == 2.0f && post->signs[1].x == -1.0f
                      && post->text_size[0] == 0.3f && set.find("no member none") != std::string::npos,
                  "object_set: a list of structures, an array of numbers: " + set);
            const auto wrong = call_tool(endpoint, "object_set",
                                         R"({"tile_x":0,"tile_z":0,"id":)" + std::to_string(key.id) + R"(,"component":"MstsSpeedPost","fields":{"signs":7}})", &failed);
            check(!failed && wrong.find("signs") != std::string::npos && objects.world().find(key)->get<assets::MstsSpeedPost>()->signs.size() == 2,
                  "a number where a list goes: said, the list as it was: " + wrong);
            call_tool(endpoint, "objects_history", R"({"action":"undo"})", &failed);
            check(objects.world().find(key) && !objects.world().find(key)->get<assets::MstsSpeedPost>(), "and undone, one step");
            call_tool(endpoint, "objects_history", R"({"action":"undo"})", &failed);
            check(!failed && objects.world().find(key) == nullptr, "objects_history undo: gone");
            call_tool(endpoint, "objects_history", R"({"action":"redo"})", &failed);
            check(!failed && objects.world().find(key) != nullptr, "and redo: back");
        }
        objects.update({.frame = nullptr, .bridge = &bridge, .project = nullptr});
        ImGui::DestroyContext();
    }
    fs::remove_all(work, ec);
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "editor world: ok\n";
    return 0;
}
