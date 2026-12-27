// Prefabs (docs/scene.md, "Prefabs"): a scene used as an object of another.
// The copies' parts made of the prefab and never written, their overrides,
// a prefab in a prefab, one inside itself refused (and one too deep, too
// large, or named in no UTF-8), one file by several spellings, objects of a
// prefab regrouped under a copy's own places, the prefab's changes
// reaching the copies; the route built with plain objects; 2000 copies.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>

#include <openrts/assets/container.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene_file.hpp>
#include "test_temp.hpp"

using namespace openrts;
namespace fs = std::filesystem;
namespace json5 = core::json5;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::size_t times(const std::string& text, const std::string& part) {
    std::size_t n = 0;
    for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++n;
    return n;
}

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

const scene::Registry& registry() { return assets::world_registry(); }

std::unique_ptr<scene::Scene> scene_of(const std::string& text) {
    auto loaded = scene::load_scene(text, registry());
    check(loaded.ok() && loaded.warnings.empty(), "a scene loads: " + loaded.error + (loaded.warnings.empty() ? "" : loaded.warnings.front()));
    return loaded.ok() ? std::move(loaded.scene) : std::make_unique<scene::Scene>();
}

// The prefabs of a test, by their paths.
struct Files {
    std::map<std::string, std::unique_ptr<scene::Scene>> scenes;
    scene::PrefabLibrary library{registry(), [this](const std::string& path) -> scene::PrefabLibrary::Source {
                                     const auto it = scenes.find(path);
                                     if (it == scenes.end()) return {.missing = true};
                                     if (!it->second) return {.error = "line 3, column 1: ',' expected"};
                                     return {.scene = it->second.get()};
                                 }};
    scene::PrefabGet get = [this](const std::string& path) { return library.get(path); };
};

// A platform: a base with a lamp on it, and a bench beside.
constexpr const char* platform_text = R"(// openRTS scene
{
  format: "openrts.scene",
  version: 1,
  objects: [
    { id: 10, name: "Base", components: [
        { type: "Transform", position: [0, 0.5, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
        { type: "Model", file: "SHAPES/base.s" },
        { type: "MstsObject", kind: "static", static_flags: 0, collide_flags: 0, other: [] },
    ]},
    { id: 11, name: "Lamp", parent: 10, components: [
        { type: "Transform", position: [2, 3, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
        { type: "Light", colour: [1, 0.9, 0.7], intensity: 1, range: 25, half_angle: 30, kind: "sphere" },
    ]},
    { id: 12, name: "Bench", components: [
        { type: "Transform", position: [-4, 0, 1], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
        { type: "Model", file: "SHAPES/bench.s" },
        { type: "MstsObject", kind: "static", static_flags: 0, collide_flags: 0, other: [] },
    ]},
  ],
}
)";

// A tile's scene with one copy, a quarter turn at (100, 5, -20).
constexpr const char* tile_text = R"(// openRTS scene
{
  format: "openrts.scene",
  version: 1,
  objects: [
    { id: 500, name: "Platform", components: [
        { type: "Transform", position: [100, 5, -20], rotation: [0, 0.70710677, 0, 0.70710677], scale: [1, 1, 1] },
        { type: "Prefab", prefab: "Prefabs/platform.prefab.json5" },
    ]},
    { id: 501, name: "Tree", components: [
        { type: "Transform", position: [1, 2, 3], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
        { type: "Model", file: "SHAPES/tree.s" },
        { type: "MstsLink", tile_x: 0, tile_z: 0, uid: 7 },
        { type: "MstsObject", kind: "static", static_flags: 0, collide_flags: 0, other: [] },
    ]},
  ],
}
)";

scene::Object* part_of(scene::Scene& s, const scene::ObjectId copy, const std::vector<scene::ObjectId>& object) {
    for (auto* o : s.ordered())
        if (const auto* part = o->get<scene::PrefabPart>(); part && part->copy == copy && part->object == object) return o;
    return nullptr;
}

bool close_to(const glm::dvec3& a, const glm::dvec3& b, const double e = 1e-5) { return glm::length(a - b) < e; }

void copies() {
    Files files;
    files.scenes["Prefabs/platform.prefab.json5"] = scene_of(platform_text);
    auto tile = scene_of(tile_text);
    check(scene::save_scene(*tile) == tile_text, "a scene with a copy read and written the same");
    auto expanded = scene::expand_prefabs(*tile, files.get, registry());
    check(expanded.problems.empty() && expanded.made.size() == 3 && expanded.gone == 0 && tile->size() == 5, "its three parts made");
    check(scene::save_scene(*tile) == tile_text, "and not written:\n" + scene::save_scene(*tile));
    auto* copy = tile->find(500);
    auto* base = part_of(*tile, 500, {10});
    auto* lamp = part_of(*tile, 500, {11});
    auto* bench = part_of(*tile, 500, {12});
    check(base && lamp && bench && base->parent() == copy && lamp->parent() == base && bench->parent() == copy && copy->children()[0] == base
              && copy->children()[1] == bench,
          "each under its own, in the prefab's order");
    if (!base || !lamp || !bench) return;
    check(base->name == "Base" && lamp->get<scene::Light>() && lamp->get<scene::Light>()->range == 25.0f && bench->get<scene::Model>()->file.path == "SHAPES/bench.s",
          "with what the prefab's objects have");
    // A quarter turn about the vertical takes +X to -Z: (2, 3.5, 0) and (-4, 0, 1).
    const auto lamp_place = scene::world_pose(*lamp).position;
    check(close_to(lamp_place, {100.0, 8.5, -22.0}), "a part's place with its copy's: " + std::to_string(lamp_place.x) + " " + std::to_string(lamp_place.y) + " " +
                                                     std::to_string(lamp_place.z));
    check(close_to(scene::world_pose(*bench).position, {101.0, 5.0, -16.0}), "and the bench's");
    check(scene::prefab_copy(*lamp) == copy && scene::prefab_copy(*copy) == copy && !scene::prefab_copy(*tile->find(501)), "whose part an object is");
    check(scene::derived(*lamp) && !scene::derived(*copy), "the parts are derived, the copy is not");

    // The same ids at the next reading; made once.
    auto again = scene_of(tile_text);
    check(scene::expand_prefabs(*again, files.get, registry()).made.size() == 3 && again->find(lamp->id()) && again->find(lamp->id())->name == "Lamp",
          "the same ids at every reading");
    expanded = scene::expand_prefabs(*again, files.get, registry());
    check(expanded.made.empty() && expanded.gone == 0, "made again: nothing to do");

    // Copied and pasted: the copy alone, its parts made of the prefab again.
    const scene::Object* one[] = {again->find(500)};
    const auto list = scene::objects_to_json5(one);
    check(list.find("objects")->items.size() == 1, "a copy's parts are not copied");
    const auto pasted = scene::paste_objects(*again, list, registry(), nullptr);
    scene::expand_prefabs(*again, files.get, registry());
    check(pasted.roots.size() == 1 && pasted.roots.front()->children().size() == 2 && again->size() == 9, "pasted: a second copy with its own parts");

    // The prefab changed: the lamp's reach, the bench gone, a bin added.
    auto& platform = *files.scenes["Prefabs/platform.prefab.json5"];
    platform.find(11)->get<scene::Light>()->range = 40.0f;
    platform.destroy(*platform.find(12));
    auto& bin = platform.create("Bin", platform.find(10), 13);
    bin.add<scene::Model>().file.path = "SHAPES/bin.s";
    files.library.changed("prefabs\\Platform.prefab.json5");
    expanded = scene::expand_prefabs(*again, files.get, registry());
    check(expanded.made.size() == 4 && expanded.gone == 2 && again->size() == 9, "the prefab changed: two copies' lamps again, bins made, benches gone (" +
                                                                               std::to_string(expanded.made.size()) + ", " + std::to_string(expanded.gone) + ")");
    for (const auto id : {scene::ObjectId{500}, pasted.roots.front()->id()}) {
        auto* part = part_of(*again, id, {11});
        auto* made = part_of(*again, id, {13});
        check(part && part->get<scene::Light>()->range == 40.0f && made && made->name == "Bin" && !part_of(*again, id, {12}), "every copy follows");
    }

    // A copy's own children stay after its parts.
    auto& own = again->create("Own", again->find(500));
    platform.create("Post", nullptr, 14);
    files.library.changed("Prefabs/platform.prefab.json5");
    scene::expand_prefabs(*again, files.get, registry());
    const auto children = again->find(500)->children();
    check(children.size() == 3 && children[0]->name == "Base" && children[1]->name == "Post" && children[2] == &own, "the parts first, the copy's own children after");
    check(contains(scene::save_scene(*again), "name: \"Own\", parent: 500"), "which are written");
}

void overrides() {
    Files files;
    files.scenes["Prefabs/platform.prefab.json5"] = scene_of(platform_text);
    const std::string text = R"(// openRTS scene
{
  format: "openrts.scene",
  version: 1,
  objects: [
    { id: 500, name: "Platform", components: [
        { type: "Transform", position: [0, 0, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
        {
          type: "Prefab",
          prefab: "Prefabs/platform.prefab.json5",
          overrides: [
            { object: 11, component: "Light", field: "range", value: 60 },
            { object: 12, field: "name", value: "Скамья" },
            { object: 12, field: "active", value: false },
            { object: 10, component: "EditorState", value: { hidden: false, locked: true, note: "a" } },
            { object: 12, component: "Model", value: null },
            { object: 12, component: "Forest", field: "population", value: 3 },
            { object: 99, component: "Light", field: "range", value: 1 },
            { object: 11, component: "Light", field: "range", value: 5, when: "night" },
          ],
        },
    ]},
  ],
}
)";
    auto tile = scene_of(text);
    check(scene::save_scene(*tile) == text, "overrides written an entry a line:\n" + scene::save_scene(*tile));
    const auto expanded = scene::expand_prefabs(*tile, files.get, registry());
    check(expanded.problems.empty(), "no problem");
    auto* lamp = part_of(*tile, 500, {11});
    auto* bench = part_of(*tile, 500, {12});
    auto* base = part_of(*tile, 500, {10});
    check(lamp && lamp->get<scene::Light>()->range == 60.0f && lamp->get<scene::Light>()->intensity == 1.0f, "a field over the prefab's, the others its own");
    check(bench && bench->name == "Скамья" && !bench->active && !bench->get<scene::Model>(), "a name, active, a component taken off");
    check(base && base->get<scene::EditorState>() && base->get<scene::EditorState>()->locked, "a component put on");
    const auto read = scene::overrides_of(*tile->find(500)->get<scene::Prefab>());
    check(read.size() == 8 && read[7].kept && !read[6].kept, "an entry of a newer build's kept as it is");
    if (!lamp || !bench) return;

    // The prefab's lamp changed: this copy keeps its reach, takes the rest.
    files.scenes["Prefabs/platform.prefab.json5"]->find(11)->get<scene::Light>()->range = 33.0f;
    files.scenes["Prefabs/platform.prefab.json5"]->find(11)->get<scene::Light>()->intensity = 0.25f;
    files.library.changed("Prefabs/platform.prefab.json5");
    scene::expand_prefabs(*tile, files.get, registry());
    lamp = part_of(*tile, 500, {11});
    check(lamp->get<scene::Light>()->range == 60.0f && lamp->get<scene::Light>()->intensity == 0.25f, "the prefab changed: the override stays, the rest follows");
    check(scene::save_scene(*tile) == text, "nothing else written");

    // Parts edited: what differs becomes the copy's overrides.
    check(!scene::keep_part_changes(*lamp, files.get) && scene::save_scene(*tile) == text, "nothing edited: nothing changes");
    lamp->get<scene::Light>()->range = 33.0f;
    check(scene::keep_part_changes(*lamp, files.get), "the reach back to the prefab's");
    check(!contains(scene::save_scene(*tile), "value: 60"), "no longer an override");
    check(contains(scene::save_scene(*tile), "value: 5, when: \"night\"") && contains(scene::save_scene(*tile), "field: \"population\", value: 3"),
          "what it does not know, or does nothing now, stays");
    scene::set_world_pose(*lamp, {{2.0 + 3e-8, 3.5, 1.5}, glm::normalize(glm::quat(1.0f, 1e-7f, 0.0f, 0.0f)), glm::vec3(1.0f)});
    check(scene::keep_part_changes(*lamp, files.get), "a part moved");
    auto now = scene::overrides_of(*tile->find(500)->get<scene::Prefab>());
    const auto moved = std::find_if(now.begin(), now.end(), [](const auto& o) { return o.component == "Transform"; });
    check(moved != now.end() && moved->field == "position" && std::count_if(now.begin(), now.end(), [](const auto& o) { return o.component == "Transform"; }) == 1,
          "its place alone is an override, a turn's last bits are not");
    lamp->add<scene::EditorState>();
    check(!scene::keep_part_changes(*lamp, files.get), "marks with none set are no change");
    lamp->add<scene::Model>().file.path = "SHAPES/post.s";
    lamp->remove(*lamp->get<scene::Light>());
    check(scene::keep_part_changes(*lamp, files.get), "a component put on, one taken off");
    now = scene::overrides_of(*tile->find(500)->get<scene::Prefab>());
    check(std::any_of(now.begin(), now.end(), [](const auto& o) { return o.component == "Model" && o.object == std::vector<scene::ObjectId>{11} && o.field.empty() && o.value.is_object(); })
              && std::any_of(now.begin(), now.end(), [](const auto& o) { return o.component == "Light" && o.field.empty() && o.value.is_null(); }),
          "both overrides");
    const auto saved = scene::save_scene(*tile);
    auto back = scene_of(saved);
    scene::expand_prefabs(*back, files.get, registry());
    auto* read_lamp = part_of(*back, 500, {11});
    check(read_lamp && !read_lamp->get<scene::Light>() && read_lamp->get<scene::Model>() && read_lamp->get<scene::Model>()->file.path == "SHAPES/post.s"
              && close_to(read_lamp->transform().position, {2.0, 3.0, 1.5}, 1e-4),
          "read back the same");
    check(scene::save_scene(*back) == saved, "and written the same");
}

void nested() {
    Files files;
    files.scenes["Prefabs/platform.prefab.json5"] = scene_of(platform_text);
    // A station of two platforms, the second one's lamp weaker.
    files.scenes["Prefabs/station.prefab.json5"] = scene_of(R"({ format: "openrts.scene", version: 1, objects: [
      { id: 20, name: "Hall", components: [ { type: "Model", file: "SHAPES/hall.s" }, { type: "MstsObject", kind: "static" } ] },
      { id: 21, name: "West", components: [ { type: "Transform", position: [0, 0, 50] }, { type: "Prefab", prefab: "Prefabs/platform.prefab.json5" } ] },
      { id: 22, name: "East", components: [ { type: "Transform", position: [0, 0, 90] }, { type: "Prefab", prefab: "Prefabs/platform.prefab.json5", overrides: [
          { object: 11, component: "Light", field: "intensity", value: 0.5 },
          { object: 11, component: "Light", field: "range", value: 10 },
      ] } ] },
    ] })");
    auto tile = scene_of(R"({ format: "openrts.scene", version: 1, objects: [
      { id: 500, name: "Station", components: [ { type: "Transform", position: [1000, 0, 0] }, { type: "Prefab", prefab: "Prefabs/station.prefab.json5", overrides: [
          { object: [22, 11], component: "Light", field: "range", value: 12.5 },
          { object: 21, field: "name", value: "Ours" },
      ] } ] },
    ] })");
    const auto expanded = scene::expand_prefabs(*tile, files.get, registry());
    check(expanded.problems.empty() && tile->size() == 1 + 3 + 3 + 3, "a prefab of prefabs: all of their objects (" + std::to_string(tile->size()) + ")");
    auto* west = part_of(*tile, 500, {21});
    auto* west_lamp = part_of(*tile, 500, {21, 11});
    auto* east_lamp = part_of(*tile, 500, {22, 11});
    check(west && west->name == "Ours" && west->get<scene::Prefab>() && west_lamp && east_lamp, "the copies inside, their parts");
    if (!west || !west_lamp || !east_lamp) return;
    check(west_lamp->get<scene::Light>()->intensity == 1.0f && west_lamp->get<scene::Light>()->range == 25.0f, "one as its prefab has it");
    check(east_lamp->get<scene::Light>()->intensity == 0.5f && east_lamp->get<scene::Light>()->range == 12.5f, "the other with the station's change, and this copy's over it");
    check(close_to(scene::world_pose(*east_lamp).position, {1002.0, 3.5, 90.0}), "placed through both");
    check(scene::prefab_copy(*east_lamp) == tile->find(500), "all parts of the outer copy");

    // The inner prefab changed: through the station into the tile.
    files.scenes["Prefabs/platform.prefab.json5"]->find(11)->get<scene::Light>()->colour = {0.0f, 1.0f, 0.0f};
    files.library.changed("Prefabs/platform.prefab.json5");
    const auto again = scene::expand_prefabs(*tile, files.get, registry());
    check(again.made.size() == 2 && part_of(*tile, 500, {21, 11})->get<scene::Light>()->colour.y == 1.0f && part_of(*tile, 500, {22, 11})->get<scene::Light>()->range == 12.5f,
          "the inner prefab's change reaches both lamps (" + std::to_string(again.made.size()) + ")");

    // An inner part edited: an override through both.
    east_lamp = part_of(*tile, 500, {22, 11});
    east_lamp->get<scene::Light>()->intensity = 0.75f;
    check(scene::keep_part_changes(*east_lamp, files.get), "an inner part edited");
    check(contains(scene::save_scene(*tile), "{ object: [22, 11], component: \"Light\", field: \"intensity\", value: 0.75 }"), "written by the way to it");

    // Its parts as objects of their own: the platforms still copies of
    // theirs, with the station's changes and this copy's.
    const auto parts = tile->find(500)->children();
    const std::vector<const scene::Object*> chosen(parts.begin(), parts.end());
    const auto apart = scene::plain_objects(chosen, files.get, registry());
    check(apart->size() == 3 && !contains(scene::save_scene(*apart), "PrefabPart"), "the hall and two platforms (" + std::to_string(apart->size()) + ")");
    std::map<std::string, scene::Object*> by_name;
    for (auto* o : apart->ordered()) by_name[o->name] = o;
    auto* ours = by_name["Ours"];
    auto* east = by_name["East"];
    check(ours && east && ours->get<scene::Prefab>() && east->get<scene::Prefab>() && by_name["Hall"] && !by_name["Hall"]->get<scene::Prefab>(), "copies of the platform");
    if (!ours || !east || !ours->get<scene::Prefab>() || !east->get<scene::Prefab>()) return;
    check(scene::overrides_of(*ours->get<scene::Prefab>()).empty() && scene::overrides_of(*east->get<scene::Prefab>()).size() == 2,
          "one as its prefab, the other with two changes:\n" + scene::save_scene(*apart));
    check(scene::expand_prefabs(*apart, files.get, registry()).made.size() == 6, "their parts made of the platform");
    for (const auto& [inside, of] : {std::pair{ours, scene::ObjectId{21}}, std::pair{east, scene::ObjectId{22}}}) {
        const auto* lamp = part_of(*apart, inside->id(), {11});
        const auto* was = part_of(*tile, 500, {of, 11});
        check(lamp && was && lamp->get<scene::Light>()->range == was->get<scene::Light>()->range && lamp->get<scene::Light>()->intensity == was->get<scene::Light>()->intensity
                  && close_to(scene::world_pose(*lamp).position, scene::world_pose(*was).position),
              "each lamp as it was, where it was");
    }

    // Applied to the prefab: the station's own copy has it.
    auto* copy = tile->find(500)->get<scene::Prefab>();
    auto& station = *files.scenes["Prefabs/station.prefab.json5"];
    std::vector<scene::ObjectId> told;
    const auto left = scene::apply_to_prefab(station, scene::overrides_of(*copy), registry(), [&](scene::Object& o) { told.push_back(o.id()); });
    check(left.empty() && std::set<scene::ObjectId>(told.begin(), told.end()) == std::set<scene::ObjectId>{21, 22}, "applied: all of them, the objects told of");
    check(station.find(21)->name == "Ours", "a name into the prefab's object");
    const auto inner = scene::overrides_of(*station.find(22)->get<scene::Prefab>());
    check(inner.size() == 2 && std::any_of(inner.begin(), inner.end(), [](const auto& o) { return o.field == "range" && o.value.number == 12.5; })
              && std::any_of(inner.begin(), inner.end(), [](const auto& o) { return o.field == "intensity" && o.value.number == 0.75; }),
          "a prefab's inside it: its copy's overrides there");
    scene::set_overrides(*copy, left);
    files.library.changed("Prefabs/station.prefab.json5");
    scene::expand_prefabs(*tile, files.get, registry());
    check(!contains(scene::save_scene(*tile), "overrides") && part_of(*tile, 500, {22, 11})->get<scene::Light>()->range == 12.5f
              && part_of(*tile, 500, {22, 11})->get<scene::Light>()->intensity == 0.75f,
          "the copy the same with no overrides left");
}

void refused() {
    Files files;
    files.scenes["Prefabs/a.prefab.json5"] = scene_of(R"({ format: "openrts.scene", version: 1, objects: [
      { id: 1, name: "A", components: [] },
      { id: 2, name: "B in A", components: [ { type: "Prefab", prefab: "Prefabs/b.prefab.json5" } ] } ] })");
    files.scenes["Prefabs/b.prefab.json5"] = scene_of(R"({ format: "openrts.scene", version: 1, objects: [
      { id: 3, name: "A in B", components: [ { type: "Prefab", prefab: "prefabs/A.prefab.json5" } ] } ] })");
    files.scenes["Prefabs/broken.prefab.json5"] = nullptr;
    auto tile = scene_of(R"({ format: "openrts.scene", version: 1, objects: [
      { id: 500, name: "Loop", components: [ { type: "Prefab", prefab: "Prefabs/a.prefab.json5", overrides: [ { object: 1, field: "name", value: "x" } ] } ] },
      { id: 501, name: "Gone", components: [ { type: "Prefab", prefab: "Prefabs/none.prefab.json5", overrides: [ { object: 1, field: "name", value: "y" } ] } ] },
      { id: 502, name: "Bad", components: [ { type: "Prefab", prefab: "Prefabs/broken.prefab.json5" } ] },
      { id: 503, name: "Gone too", components: [ { type: "Prefab", prefab: "Prefabs/none.prefab.json5" } ] },
    ] })");
    const auto before = scene::save_scene(*tile);
    const auto expanded = scene::expand_prefabs(*tile, files.get, registry());
    check(expanded.problems.size() == 3, "three problems, each once (" + std::to_string(expanded.problems.size()) + ")");
    if (expanded.problems.size() != 3) return;
    check(expanded.problems[0].kind == scene::PrefabProblem::Kind::loop
              && contains(scene::prefab_problem_text(expanded.problems[0]), "is inside itself: Prefabs/a.prefab.json5 > Prefabs/b.prefab.json5 > prefabs/A.prefab.json5"),
          "a loop with its way: " + scene::prefab_problem_text(expanded.problems[0]));
    check(expanded.problems[1].kind == scene::PrefabProblem::Kind::missing && contains(scene::prefab_problem_text(expanded.problems[1]), "none.prefab.json5 is not in Content"),
          "a prefab not there");
    check(expanded.problems[2].kind == scene::PrefabProblem::Kind::broken && contains(scene::prefab_problem_text(expanded.problems[2]), "line 3"), "one that does not read");
    check(scene::save_scene(*tile) == before, "the copies and their overrides stay as they were");
    check(part_of(*tile, 500, {1}) && part_of(*tile, 500, {1})->name == "x" && part_of(*tile, 500, {2, 3}), "of a loop what is before it is there");
    // The file is back: the copies whole again.
    files.scenes["Prefabs/none.prefab.json5"] = scene_of(R"({ format: "openrts.scene", version: 1, objects: [ { id: 1, name: "Back", components: [] } ] })");
    files.library.changed("Prefabs/none.prefab.json5");
    scene::expand_prefabs(*tile, files.get, registry());
    check(part_of(*tile, 501, {1}) && part_of(*tile, 501, {1})->name == "y" && part_of(*tile, 503, {1})->name == "Back", "the file there again: its copies with their overrides");
}

// One file by several spellings is one prefab; a name that leaves Content or
// is no file's is none.
void spellings() {
    const std::string q = "Prefabs/q.prefab.json5";
    for (const std::string name : {"Prefabs//q.prefab.json5", "Prefabs/./q.prefab.json5", "./Prefabs/q.prefab.json5", ".\\prefabs\\\\Q.PREFAB.json5"})
        check(scene::prefab_key(name) == "prefabs/q.prefab.json5" && scene::prefab_file(name), "one file: " + name + " -> " + scene::prefab_key(name));
    check(scene::prefab_path(".\\Prefabs//Q.prefab.json5") == "Prefabs/Q.prefab.json5" && scene::prefab_path(q) == q, "its letters stay: " + scene::prefab_path(".\\Prefabs//Q.prefab.json5"));
    for (const std::string name : {"../q.prefab.json5", "Prefabs/../q.prefab.json5", "/Prefabs/q.prefab.json5", "//server/q.prefab.json5", "C:/q.prefab.json5", "Prefabs/\xEF\xF0.prefab.json5"})
        check(!scene::prefab_file(name) && scene::prefab_key(name) != scene::prefab_key(q), "no prefab's file");
    check(scene::prefab_file("Prefabs/Дом.prefab.json5") && scene::prefab_file("Prefabs/\xF0\x9F\x9A\x82.prefab.json5"), "letters of any alphabet");
    // In a library: made once, changed under one name, changed under all.
    Files files;
    int read = 0;
    files.scenes["Prefabs/q.prefab.json5"] = scene_of(R"({ format: "openrts.scene", version: 1, objects: [ { id: 1, name: "Q", components: [] } ] })");
    scene::PrefabLibrary library(registry(), [&](const std::string&) -> scene::PrefabLibrary::Source {
        ++read;
        return {.scene = files.scenes.begin()->second.get()};
    });
    (void)library.get(q);
    (void)library.get("Prefabs//q.prefab.json5");
    check(read == 1, "read once (" + std::to_string(read) + ")");
    library.changed("prefabs/./Q.prefab.json5");
    (void)library.get(q);
    check(read == 2, "and again when it changed (" + std::to_string(read) + ")");
}

// Prefabs one inside another and the objects of one have a limit: past it no
// copy is made and why is said, whichever was asked for first.
void limits() {
    const auto named = [](const int n) { return "Prefabs/" + std::to_string(n) + ".prefab.json5"; };
    const auto copies_of = [&](const std::string& path, const int count) {
        auto s = std::make_unique<scene::Scene>();
        for (int i = 0; i < count; ++i) {
            auto& object = s->create("o");
            if (!path.empty()) object.add<scene::Prefab>().file.path = path;
        }
        return s;
    };
    using Kind = scene::PrefabProblem::Kind;
    const auto wrong = [](const scene::PrefabObjects& objects, const Kind kind) {
        return objects.problems.size() == 1 && objects.problems[0].kind == kind && objects.parts.empty();
    };
    for (const bool inner_first : {false, true}) {
        Files files;
        constexpr int all = 400;
        files.scenes[named(1)] = copies_of({}, 1);
        for (int n = 2; n <= all; ++n) files.scenes[named(n)] = copies_of(named(n - 1), 1);
        if (inner_first)
            for (int n = 1; n <= scene::prefab_depth_limit; ++n) (void)files.library.get(named(n));
        const auto last = files.library.get(named(scene::prefab_depth_limit)), past = files.library.get(named(scene::prefab_depth_limit + 1)),
                   far = files.library.get(named(all));
        check(last->problems.empty() && last->parts.size() == static_cast<std::size_t>(scene::prefab_depth_limit) && last->depth == scene::prefab_depth_limit,
              "as deep as may be: " + std::to_string(last->parts.size()));
        check(wrong(*past, Kind::deep) && wrong(*far, Kind::deep), "deeper: no copy, and why");
        check(contains(scene::prefab_problem_text(far->problems[0]), named(all) + " has more than 32 prefabs one inside another"), scene::prefab_problem_text(far->problems[0]));
        // One in the middle made shallow: those over it whole again.
        files.scenes[named(20)] = copies_of({}, 1);
        files.library.changed(named(20));
        check(files.library.get(named(scene::prefab_depth_limit + 1))->problems.empty(), "one inside changed: whole again");
    }
    // Ten copies in each of seven: ten million objects not made.
    {
        Files files;
        files.scenes[named(1)] = copies_of({}, 10);
        for (int n = 2; n <= 7; ++n) files.scenes[named(n)] = copies_of(named(n - 1), 10);
        const auto four = files.library.get(named(4)), five = files.library.get(named(5)), seven = files.library.get(named(7));
        check(four->problems.empty() && four->parts.size() == 11110, "four levels of ten: " + std::to_string(four->parts.size()));
        check(wrong(*five, Kind::large) && contains(scene::prefab_problem_text(five->problems[0]), named(5) + " has more than 100000 objects"), "five: too many");
        check(seven->problems.size() == 1 && seven->problems[0].kind == Kind::large && seven->parts.size() < 200, "those over it: without its copies, and why");
        check(!files.library.get(named(4))->parts.empty(), "those under it as they were");
    }
    // A ring of them, eight copies of the next in each: the way round is
    // walked once, not eight times at every one.
    {
        Files files;
        constexpr int ring = 14;
        for (int n = 1; n <= ring; ++n) files.scenes[named(n)] = copies_of(named(n % ring + 1), 8);
        int read = 0;
        scene::PrefabLibrary library(registry(), [&](const std::string& path) -> scene::PrefabLibrary::Source {
            ++read;
            return {.scene = files.scenes.at(path).get()};
        });
        const auto round = library.get(named(1));
        check(!round->problems.empty() && round->parts.size() <= scene::prefab_parts_limit && read <= ring, "a ring: it ends, each read once (" + std::to_string(read) + ")");
        for (int n = 1; n <= ring; ++n) files.scenes[named(n)] = copies_of(named(n % ring + 1), n < 4 ? 8 : 1);
        library.clear();
        const auto whole = library.get(named(1));
        check(whole->problems.size() == 1 && whole->problems[0].kind == Kind::loop, "and told once: " + std::to_string(whole->problems.size()));
    }
    // A name that is no UTF-8 is a prefab that does not read, not one asked for.
    {
        bool asked = false;
        scene::PrefabLibrary library(registry(), [&](const std::string&) -> scene::PrefabLibrary::Source {
            asked = true;
            return {.missing = true};
        });
        const auto objects = library.get("Prefabs/\xEF\xF0\xE5.prefab.json5");
        check(!asked && wrong(*objects, Kind::broken) && scene::prefab_problem_text(objects->problems[0]) == "the prefab Prefabs/???.prefab.json5 does not read: its name is not UTF-8",
              "a name that is no UTF-8");
        check(scene::prefab_shown("Prefabs/Дом\xD0.prefab.json5") == "Prefabs/Дом?.prefab.json5", "told with its other letters");
    }
}

// An override the prefab has the same by now is still this copy's own when
// something else of the part is changed; set back by hand, it goes.
void kept_overrides() {
    const std::string path = "Prefabs/platform.prefab.json5";
    Files files;
    files.scenes[path] = scene_of(platform_text);
    auto tile = scene_of(tile_text);
    const auto remake = [&] { (void)scene::expand_prefab(*tile->find(500), files.get, registry()); };
    const auto changes = [&] { return scene::overrides_of(*tile->find(500)->get<scene::Prefab>()); };
    // (Written and read again: 0.3 is no float.)
    const auto read_again = [&] {
        tile = scene_of(scene::save_scene(*tile));
        remake();
    };
    const auto edit = [&](const auto& what) {
        auto* lamp = part_of(*tile, 500, {11});
        check(lamp != nullptr, "the lamp");
        if (!lamp) return;
        what(*lamp->get<scene::Light>(), *lamp);
        (void)scene::keep_part_changes(*lamp, files.get);
        lamp->get<scene::PrefabPart>()->made = 0;
        remake();
    };
    const auto in_prefab = [&](const float intensity) {
        files.scenes[path]->find(11)->get<scene::Light>()->intensity = intensity;
        files.library.changed(path);
        remake();
    };
    const auto intensity = [&] {
        const auto* lamp = part_of(*tile, 500, {11});
        return lamp ? lamp->get<scene::Light>()->intensity : -1.0f;
    };
    remake();
    edit([](scene::Light& light, scene::Object&) { light.intensity = 0.3f; });
    read_again();
    in_prefab(0.3f);
    check(changes().size() == 1, "its own, though the prefab has the same now");
    edit([](scene::Light& light, scene::Object& lamp) {
        light.range = 60.0f;
        lamp.name = "Mine";
    });
    check(changes().size() == 3, "another field changed: " + std::to_string(changes().size()));
    in_prefab(2.0f);
    check(intensity() == 0.3f, "the prefab changed once more: this copy keeps its own (" + std::to_string(intensity()) + ")");
    edit([](scene::Light& light, scene::Object& lamp) {
        light.intensity = 2.0f;
        lamp.name = "Lamp";
    });
    const auto left = changes();
    check(left.size() == 1 && left[0].field == "range", "set back by hand: no longer its own (" + std::to_string(left.size()) + ")");
    in_prefab(3.0f);
    check(intensity() == 3.0f, "it follows the prefab again");
    // The same for a component the copy has put on, and one it has taken
    // off: the prefab does so too, then changes it.
    const auto touch = [&](const scene::ObjectId id, const auto& what) {
        auto* part = part_of(*tile, 500, {id});
        what(*part);
        (void)scene::keep_part_changes(*part, files.get);
        part->get<scene::PrefabPart>()->made = 0;
        remake();
    };
    const auto light_of = [&](const scene::ObjectId id) { return part_of(*tile, 500, {id})->get<scene::Light>(); };
    const auto light = [](const float value) { return [value](scene::Object& object) { object.add<scene::Light>().intensity = value; }; };
    const auto edit_prefab = [&](const scene::ObjectId id, const auto& what) {
        what(*files.scenes[path]->find(id));
        files.library.changed(path);
        remake();
    };
    const auto no_light = [](scene::Object& object) { object.remove(*object.get<scene::Light>()); };
    const auto nothing = [](scene::Object&) {};
    touch(12, light(0.8f));
    read_again();
    edit_prefab(12, light(0.8f));
    touch(12, nothing);
    edit_prefab(12, light(5.0f));
    check(light_of(12) && light_of(12)->intensity == 0.8f, "a lamp of its own, the prefab has one there too: its own stays");
    touch(12, nothing);
    touch(12, [](scene::Object& object) { object.get<scene::Light>()->range = 7.0f; });
    edit_prefab(12, light(0.8f));
    edit_prefab(12, light(6.0f));
    check(light_of(12)->intensity == 0.8f && light_of(12)->range == 7.0f, "changed: still its own whole");
    touch(12, [](scene::Object& object) {
        object.get<scene::Light>()->intensity = 6.0f;
        object.get<scene::Light>()->range = 25.0f;
    });
    edit_prefab(12, light(8.0f));
    check(light_of(12)->intensity == 8.0f, "set as the prefab's by hand: it follows the prefab");
    touch(11, no_light);
    edit_prefab(11, no_light);
    touch(11, nothing);
    edit_prefab(11, light(1.0f));
    check(!light_of(11), "taken off here, and in the prefab, and put on there again: not here");
}

// The prefab's objects put under other parents: a part the copy has a place
// of its own for stays where it is.
void regrouped() {
    const std::string path = "Prefabs/platform.prefab.json5";
    Files files;
    files.scenes[path] = scene_of(platform_text);
    auto tile = scene_of(tile_text);
    auto& copy = *tile->find(500);
    (void)scene::expand_prefab(copy, files.get, registry());
    const auto move = [&](const scene::ObjectId id, const glm::dvec3& by, const float turn) {
        auto* part = part_of(*tile, 500, {id});
        part->transform().position += by;
        part->transform().rotation = part->transform().rotation * glm::angleAxis(turn, glm::vec3{0.0f, 1.0f, 0.0f});
        check(scene::keep_part_changes(*part, files.get), "a place of its own");
    };
    move(12, {0.0, 0.0, 1.0}, 0.25f); // the bench a metre away and turned, the base under it moved too
    move(10, {0.0, 0.5, 0.0}, 0.0f);
    const auto bench = scene::world_pose(*part_of(*tile, 500, {12})), lamp = scene::world_pose(*part_of(*tile, 500, {11}));
    const auto was = files.get(path);
    // The bench under the base, turned and half as large there.
    auto& prefab = *files.scenes[path];
    auto* base = prefab.find(10);
    auto* own = prefab.find(12);
    const auto pose = scene::world_pose(*own);
    check(prefab.set_parent(*own, base, 0), "under the base");
    scene::set_world_pose(*own, pose);
    files.library.changed(path);
    const std::vector<scene::ObjectId> moved{12};
    check(!scene::keep_part_places(*copy.get<scene::Prefab>(), *was, *files.get(path), "Prefabs/other.prefab.json5", moved, registry()), "another prefab's object of that id: not it");
    check(scene::keep_part_places(*copy.get<scene::Prefab>(), *was, *files.get(path), path, moved, registry()), "its place made anew");
    check(!scene::keep_part_places(*copy.get<scene::Prefab>(), *files.get(path), *files.get(path), path, moved, registry()), "and once");
    (void)scene::expand_prefab(copy, files.get, registry());
    const auto* there = part_of(*tile, 500, {12});
    const auto now = there ? scene::world_pose(*there) : scene::Pose{};
    check(there && there->parent() == part_of(*tile, 500, {10}) && close_to(now.position, bench.position) && std::abs(glm::dot(now.rotation, bench.rotation)) > 0.999999f,
          "the bench stands where it stood: " + std::to_string(now.position.x) + ", " + std::to_string(now.position.y) + ", " + std::to_string(now.position.z));
    check(close_to(scene::world_pose(*part_of(*tile, 500, {11})).position, lamp.position), "the lamp too");
}

std::size_t count(const project::BuildReport& r, project::SourceState::State state) {
    return static_cast<std::size_t>(std::count_if(r.sources.begin(), r.sources.end(), [&](const auto& s) { return s.state == state; }));
}

const project::SourceState* source(const project::BuildReport& r, const std::string& name) {
    const auto it = std::find_if(r.sources.begin(), r.sources.end(), [&](const auto& s) { return project::shown_name(s.source) == name; });
    return it == r.sources.end() ? nullptr : &*it;
}

void builds(const fs::path& work) {
    std::string error;
    const auto p = *project::create_project(work / "p", "World", "Prefab_test", error);
    write(p.content() / "Prefab_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Prefab_test ) )\n");
    write(p.content() / "Prefabs" / "platform.prefab.json5", platform_text);
    write(p.scenes() / "tiles" / assets::tile_scene_name(0, 0), tile_text);
    write(p.scenes() / "tiles" / assets::tile_scene_name(1, 0), scene::save_scene(scene::Scene()));
    project::BuildOptions options;
    options.output = work / "ROUTES_OPENRTS" / "Prefab_test";
    auto r = project::build_project(p, options);
    check(r.ok() && count(r, project::SourceState::State::built) == 3, "a project with a prefab built: " + r.error + (r.failed ? r.sources.front().message : std::string()));
    const auto* prefab = source(r, "Prefabs/platform.prefab.json5");
    check(prefab && prefab->outputs.empty() && !fs::exists(options.output / "Prefabs"), "the prefab itself is not in the route");
    const auto placements = [&] {
        core::Vfs vfs;
        vfs.mount_directory(options.output, {.mount_point = *core::VirtualPath::parse("ROUTES/Prefab_test")});
        vfs.build_index();
        const auto route = assets::RouteContent::open(vfs, *core::VirtualPath::parse("ROUTES/Prefab_test"));
        const auto tile = route->world_tile(0, 0);
        return tile ? tile->objects : std::vector<formats::WorldObjectPlacement>{};
    };
    auto objects = placements();
    check(objects.size() == 4, "the game has the tree and the platform's three (" + std::to_string(objects.size()) + ")");
    std::set<std::uint32_t> uids;
    for (const auto& o : objects) uids.insert(o.uid);
    check(uids.size() == 4 && uids.contains(7) && std::count_if(uids.begin(), uids.end(), [](const auto uid) { return uid >= assets::prefab_uid_base; }) == 3,
          "each with a UiD of its own");
    const auto lamp = std::find_if(objects.begin(), objects.end(), [](const auto& o) { return !o.lights.empty(); });
    check(lamp != objects.end() && close_to({lamp->position.x, lamp->position.y, lamp->position.z}, {100.0, 8.5, -22.0}), "at its place in the tile");
    const auto text = read(options.output / "Scenes" / "tiles" / (assets::tile_scene_name(0, 0) + ".orc"));
    const auto container = assets::read_container(text, error);
    check(container && !contains(container->find(assets::fourcc("SCEN"))->bytes, "Prefab"), "nothing of a prefab in the built scene");
    // As the editor has them.
    {
        Files files;
        files.scenes["Prefabs/platform.prefab.json5"] = scene_of(platform_text);
        auto tile = scene_of(tile_text);
        scene::expand_prefabs(*tile, files.get, registry());
        assets::link_prefab_parts(*tile, 0, 0);
        const auto here = assets::scene_to_world_tile(*tile, 0, 0);
        bool same = here.objects.size() == objects.size();
        for (std::size_t i = 0; same && i < here.objects.size(); ++i) same = here.objects[i].uid == objects[i].uid && assets::same_placement(here.objects[i], objects[i]);
        check(same, "the editor's placements are the built route's, UiD by UiD");
    }

    r = project::build_project(p, options);
    check(r.ok() && r.built == 0 && r.skipped == 4, "nothing changed: everything skipped (" + std::to_string(r.built) + " built)");
    // The prefab changed, told by the watcher: its scenes built again, no other.
    auto changed = scene_of(platform_text);
    changed->find(11)->get<scene::Light>()->range = 77.0f;
    write(p.content() / "Prefabs" / "platform.prefab.json5", scene::save_scene(*changed));
    options.only = {{project::Root::content, "Prefabs/platform.prefab.json5"}};
    r = project::build_project(p, options);
    check(r.ok() && r.built == 2 && source(r, "Scenes/tiles/0_0.scene.json5") && source(r, "Scenes/tiles/0_0.scene.json5")->state == project::SourceState::State::built
              && source(r, "Scenes/tiles/1_0.scene.json5")->state == project::SourceState::State::skipped,
          "the prefab changed: the tile using it built again (" + std::to_string(r.built) + ")");
    options.only.clear();
    check(project::build_project(p, options).built == 0, "and nothing after it");
    // Inside itself: refused, the last output stays.
    const auto orc = options.output / "Scenes" / "tiles" / (assets::tile_scene_name(0, 0) + ".orc");
    const auto last = read(orc);
    write(p.content() / "Prefabs" / "platform.prefab.json5", R"({ format: "openrts.scene", version: 1, objects: [
      { id: 1, name: "Me", components: [ { type: "Prefab", prefab: "Prefabs/platform.prefab.json5" } ] } ] })");
    options.only = {{project::Root::content, "Prefabs"}};
    r = project::build_project(p, options);
    check(r.failed == 2 && source(r, "Scenes/tiles/0_0.scene.json5") && contains(source(r, "Scenes/tiles/0_0.scene.json5")->message, "is inside itself")
              && contains(source(r, "Prefabs/platform.prefab.json5")->message, "is inside itself") && read(orc) == last,
          "a prefab inside itself: told, the last output kept (" + std::to_string(r.failed) + ")");
    // Gone: told too.
    fs::remove(p.content() / "Prefabs" / "platform.prefab.json5");
    options.only = {{project::Root::content, "Prefabs/platform.prefab.json5"}};
    r = project::build_project(p, options);
    check(r.failed == 1 && contains(source(r, "Scenes/tiles/0_0.scene.json5")->message, "is not in Content") && read(orc) == last, "a prefab gone: told, the last output kept");
}

// Prefabs a build may not trip over: a name in no UTF-8, hundreds one inside
// another. The scenes with them fail and say so, the others are built. And a
// name spelled otherwise is the same file.
void odd_builds(const fs::path& work) {
    std::string error;
    const auto p = *project::create_project(work / "odd", "Odd", "Odd_test", error);
    write(p.content() / "Odd_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Odd_test ) )\n");
    const auto copy_of = [](const std::string& path) {
        return "{ format: \"openrts.scene\", version: 1, objects: [ { id: 5, name: \"Copy\", components: [ { type: \"Prefab\", prefab: \"" + path + "\" } ] } ] }";
    };
    const auto tile = [&](const int x) { return p.scenes() / "tiles" / assets::tile_scene_name(x, 0); };
    write(p.content() / "Prefabs" / "platform.prefab.json5", platform_text);
    write(p.content() / "Prefabs" / "0.prefab.json5", platform_text);
    constexpr int all = 300;
    for (int n = 1; n <= all; ++n) write(p.content() / "Prefabs" / (std::to_string(n) + ".prefab.json5"), copy_of("Prefabs/" + std::to_string(n - 1) + ".prefab.json5"));
    write(tile(0), copy_of("Prefabs/\xEF\xF0\xE5.prefab.json5"));
    write(tile(1), copy_of("Prefabs/" + std::to_string(all) + ".prefab.json5"));
    write(tile(2), copy_of("Prefabs//platform.prefab.json5"));
    project::BuildOptions options;
    options.output = work / "ROUTES_OPENRTS" / "Odd_test";
    auto r = project::build_project(p, options);
    const auto told = [&](const int x, const std::string& what) {
        const auto* s = source(r, "Scenes/tiles/" + assets::tile_scene_name(x, 0));
        return s && s->state == project::SourceState::State::failed && contains(s->message, what);
    };
    check(r.error.empty() && told(0, "its name is not UTF-8"), "a name in no UTF-8: told");
    check(told(1, "300.prefab.json5 has more than 32 prefabs one inside another"), "hundreds one inside another: told");
    const auto* spelled = source(r, "Scenes/tiles/2_0.scene.json5");
    check(spelled && spelled->state == project::SourceState::State::built, "a name spelled otherwise: built" + (spelled ? ": " + spelled->message : std::string()));
    write(p.content() / "Prefabs" / "platform.prefab.json5", copy_of("Prefabs/0.prefab.json5"));
    options.only = {{project::Root::content, "Prefabs/platform.prefab.json5"}};
    r = project::build_project(p, options);
    spelled = source(r, "Scenes/tiles/2_0.scene.json5");
    check(spelled && spelled->state == project::SourceState::State::built, "and again when its prefab changed");
}

// A prefab in another one, the changed file (or its folder, or all of
// Content) told by the watcher: the scenes that show it at any depth are
// built again, those without it are not; one that was not there is taken.
void partial_builds(const fs::path& work) {
    std::string error;
    const auto p = *project::create_project(work / "part", "World", "Part_test", error);
    write(p.content() / "Part_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Part_test ) )\n");
    const auto inner = p.content() / "Prefabs" / "Small" / "lamp.prefab.json5", outer = p.content() / "Prefabs" / "yard.prefab.json5", late = p.content() / "Later" / "tree.prefab.json5";
    const auto lamp_at = [&](const fs::path& file, const double x) {
        scene::Scene s;
        auto& o = s.create("Lamp", nullptr, 11);
        o.transform().position.x = x;
        o.add<scene::Model>().file.path = "lamp.s";
        o.add<assets::MstsObject>();
        write(file, scene::save_scene(s));
    };
    const auto with_copy = [&](const fs::path& file, const char* prefab) {
        scene::Scene s;
        if (prefab) s.create("Copy", nullptr, 22).add<scene::Prefab>().file.path = prefab;
        write(file, scene::save_scene(s));
    };
    lamp_at(inner, 1.0);
    with_copy(outer, "Prefabs/Small/lamp.prefab.json5");
    with_copy(p.scenes() / "tiles" / assets::tile_scene_name(0, 0), "Prefabs/yard.prefab.json5");
    with_copy(p.scenes() / "tiles" / assets::tile_scene_name(1, 0), nullptr);
    with_copy(p.scenes() / "tiles" / assets::tile_scene_name(2, 0), "Later/tree.prefab.json5");
    project::BuildOptions options;
    options.output = work / "ROUTES_OPENRTS" / "Part_test";
    const auto x_in = [&](const int tile_x) {
        core::Vfs vfs;
        vfs.mount_directory(options.output, {.mount_point = *core::VirtualPath::parse("ROUTES/Part_test")});
        vfs.build_index();
        const auto route = assets::RouteContent::open(vfs, *core::VirtualPath::parse("ROUTES/Part_test"));
        const auto tile = route ? route->world_tile(tile_x, 0) : nullptr;
        return tile && tile->objects.size() == 1 ? static_cast<double>(tile->objects.front().position.x) : -1.0;
    };
    const auto state = [&](const project::BuildReport& r, const char* name) {
        const auto* s = source(r, name);
        return s ? std::optional(s->state) : std::nullopt;
    };
    using State = project::SourceState::State;
    auto r = project::build_project(p, options);
    check(r.failed == 1 && state(r, "Scenes/tiles/2_0.scene.json5") == State::failed && x_in(0) == 1.0, "the first build: one scene's prefab is not there (" + std::to_string(r.failed) + ")");
    double x = 1.0;
    for (const std::string named : {"Prefabs/Small/lamp.prefab.json5", "Prefabs/Small", "Prefabs", ""}) {
        lamp_at(inner, x += 1.0);
        options.only = {{project::Root::content, named}};
        r = project::build_project(p, options);
        check(state(r, "Scenes/tiles/0_0.scene.json5") == State::built && state(r, "Scenes/tiles/1_0.scene.json5") != State::built && x_in(0) == x,
              "the inner prefab changed, told \"" + named + "\": the tile has it at " + std::to_string(x_in(0)));
    }
    // One that was not there: its scene, failed before, is built.
    lamp_at(late, 7.0);
    options.only = {{project::Root::content, "Later/tree.prefab.json5"}};
    r = project::build_project(p, options);
    check(r.failed == 0 && state(r, "Scenes/tiles/2_0.scene.json5") == State::built && x_in(2) == 7.0, "the prefab is there now: its scene is built (" + std::to_string(r.failed) + ")");
    // Another file: no scene is looked at.
    write(p.content() / "Notes" / "a.txt", "a");
    options.only = {{project::Root::content, "Notes/a.txt"}};
    r = project::build_project(p, options);
    check(!source(r, "Scenes/tiles/0_0.scene.json5") && !source(r, "Prefabs/yard.prefab.json5"), "another file: the prefabs' scenes are left alone");
}

// 2000 copies of a prefab of 10 objects: a tile read, its parts made.
void many() {
    Files files;
    auto prefab = std::make_unique<scene::Scene>();
    for (int i = 0; i < 10; ++i) {
        auto& o = prefab->create("Part " + std::to_string(i), nullptr, static_cast<scene::ObjectId>(100 + i));
        o.transform().position = {i * 1.5, 0.0, 0.0};
        o.add<scene::Model>().file.path = "SHAPES/part" + std::to_string(i) + ".s";
        o.add<assets::MstsObject>();
        if (i == 0) o.add<scene::Light>();
    }
    files.scenes["Prefabs/ten.prefab.json5"] = std::move(prefab);
    scene::Scene made;
    for (int i = 0; i < 2000; ++i) {
        auto& o = made.create("Copy " + std::to_string(i));
        o.transform().position = {(i % 50) * 20.0 - 500.0, 0.0, (i / 50) * 20.0 - 400.0};
        o.add<scene::Prefab>().file.path = "Prefabs/ten.prefab.json5";
    }
    const auto text = scene::save_scene(made);
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto ms = [](const auto a, const auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto t0 = now();
    auto tile = scene_of(text);
    const auto t1 = now();
    const auto expanded = scene::expand_prefabs(*tile, files.get, registry());
    const auto t2 = now();
    assets::link_prefab_parts(*tile, 0, 0);
    const auto t3 = now();
    const auto world = assets::scene_to_world_tile(*tile, 0, 0);
    const auto t4 = now();
    files.scenes["Prefabs/ten.prefab.json5"]->find(103)->transform().position.y = 2.0;
    files.library.changed("Prefabs/ten.prefab.json5");
    const auto t5 = now();
    const auto again = scene::expand_prefabs(*tile, files.get, registry());
    const auto t6 = now();
    std::cout << "2000 copies of 10 objects: " << text.size() / 1024 << " KiB read in " << ms(t0, t1) << " ms, 20000 parts made in " << ms(t1, t2) << " ms, their UiDs "
              << ms(t2, t3) << " ms, the tile's placements " << ms(t3, t4) << " ms; one object of the prefab changed: " << ms(t5, t6) << " ms\n";
    check(expanded.made.size() == 20000 && tile->size() == 22000 && world.objects.size() == 20000, "all made");
    check(again.made.size() == 2000 && again.gone == 0, "one object of the prefab changed: that part of each copy made again (" + std::to_string(again.made.size()) + ")");
    std::set<std::uint32_t> uids;
    for (const auto& o : world.objects) uids.insert(o.uid);
    check(uids.size() == 20000, "each a UiD of its own");
    check(times(scene::save_scene(*tile), "\n") < 2000 * 5 + 20, "the file holds the copies alone");
}

} // namespace

int main() {
    const auto work = tests::test_temp_folder("openrts-prefab-test");
    std::error_code ec;
    fs::remove_all(work, ec);
    copies();
    overrides();
    nested();
    refused();
    spellings();
    limits();
    kept_overrides();
    regrouped();
    builds(work);
    odd_builds(work);
    partial_builds(work);
    many();
    fs::remove_all(work, ec);
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "prefabs: OK\n";
    return 0;
}
