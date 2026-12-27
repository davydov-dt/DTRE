// A car as a tree of its parts (docs/car-editor.md): from files of the
// test's own, what the tree holds and where it is, a ray's hit, the search;
// a broken car and one with no models still have a tree. With the test
// installation: every engine's tree and some wagons' - none crashes, each
// part is under one before it, the files' hashes are as they were - and how
// long they take.

#include "car_test_files.hpp"
#include "test_temp.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/car_tree.hpp>
#include <openrts/editor/consist.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/simulation/stock_rules.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

namespace editor = openrts::editor;
namespace formats = openrts::formats;
namespace fs = std::filesystem;
using Kind = editor::CarPartKind;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

using openrts::tests::write;

std::map<std::string, std::string> tree_of(const fs::path& root) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) continue;
        std::ifstream input(entry.path(), std::ios::binary);
        out[openrts::core::path_text(entry.path())] = std::string(std::istreambuf_iterator<char>(input), {});
    }
    return out;
}

// Under one before it, its parent knows it; every node a part names is there.
bool sound(const editor::CarTree& tree, const std::string& name) {
    bool good = !tree.parts.empty() && tree.parts.front().parent == -1;
    std::set<std::string> keys;
    for (std::size_t i = 0; i < tree.parts.size() && good; ++i) {
        const auto& part = tree.parts[i];
        good = keys.insert(part.key).second;
        if (!good) check(false, name + ": two parts of the key " + part.key);
        if (i > 0) {
            good = good && part.parent >= 0 && static_cast<std::size_t>(part.parent) < i;
            const auto& up = good ? tree.parts[static_cast<std::size_t>(part.parent)].children : tree.parts.front().children;
            good = good && std::count(up.begin(), up.end(), static_cast<std::int32_t>(i)) == 1;
        }
        if (part.model >= 0) {
            good = good && static_cast<std::size_t>(part.model) < tree.models.size();
            for (const auto node : part.nodes) good = good && node >= 0 && static_cast<std::size_t>(node) < tree.models[static_cast<std::size_t>(part.model)].nodes.size();
        }
        good = good && !part.name.empty();
        if (!good) std::cerr << name << ": part " << i << " (" << part.key << ", \"" << part.name << "\") is not as meant\n";
    }
    return good;
}

void own_files() {
    const auto root = openrts::tests::test_temp_folder("openrts_car_tree_test");
    std::error_code error;
    fs::remove_all(root, error);
    const auto set = root / "TRAINS" / "TRAINSET" / "Loco";
    openrts::tests::write_loco(set);
    write(set / "none.wag", "Wagon ( none Type ( Freight ) WagonShape ( gone.s ) Size ( 3m 4m 14m ) Mass ( 22t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) FreightAnim ( coal.s 1 1 ) )");
    write(set / "passenger.wag", "Wagon ( passenger Type ( Carriage ) WagonShape ( gone.s ) Size ( 3m 4m 24m ) Mass ( 52t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) FreightAnim ( shadow.s 1 1 ) )");
    write(set / "carrier.wag", "Wagon ( carrier Type ( Freight ) WagonShape ( gone.s ) Size ( 3m 4m 14m ) Mass ( 22t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) FreightAnim ( loco.s 1 1 )\n"
                                "Lights ( 1 Light ( Type ( 0 ) States ( 1 State ( 1 LightColour ( ffffffff ) Position ( 0 2 7 ) Radius ( 0.2 ) ) ) ) ) )");
    write(set / "bad.wag", "Wagon ( ");
    write(set / "broken.s", "SIMISA@@@@@@@@@@JINX0s1t______\nshape ( nonsense");
    write(set / "broken.wag", "Wagon ( broken Type ( Freight ) WagonShape ( broken.s ) Size ( 3m 4m 14m ) Mass ( 22t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) )");
    const auto before = tree_of(root);
    openrts::core::Vfs vfs;
    vfs.mount_directory(root);
    vfs.build_index();

    const auto read = [&](const char* name, const bool engine) {
        return editor::read_car_tree(vfs, {.folder = "Loco", .name = name, .engine = engine}, formats::load_wagon(vfs, "Loco", name, engine));
    };
    const auto tree = read("loco", true);
    check(tree.ok() && sound(tree, "loco"), "the locomotive has a tree: " + tree.error);
    for (const auto& model : tree.models) check(model.ok(), model.path.str() + ": " + model.error);
    const auto part = [&](const char* key) -> const editor::CarPart* {
        const auto index = tree.find(key);
        check(index >= 0, std::string("there is a part ") + key);
        return index >= 0 ? &tree.parts[static_cast<std::size_t>(index)] : nullptr;
    };
    const auto under = [&](const char* key, const char* above) {
        const auto index = tree.find(key), up = tree.find(above);
        auto at = index;
        while (at >= 0 && at != up) at = tree.parts[static_cast<std::size_t>(at)].parent;
        check(index >= 0 && up >= 0 && at == up, std::string(key) + " is under " + above);
    };
    if (const auto* car = part("car")) check(car->name == "Loco 1" && car->note == "loco.eng", "the root is the car: " + car->name);
    for (const char* key : {"body", "lamp:0", "lamp:1", "coupler:0", "coupler:1", "cab", "control:3", "control:4", "control:4#2", "control:5", "door:1", "instrument:7", "chair:0"}) (void)part(key);
    under("axle:wheels11", "bogie:bogie1");
    under("axle:wheels22", "bogie:bogie2");
    under("object:0", "coupler:1");
    under("door:1", "door:0");
    under("control:3", "cab");
    if (const auto* bogie = part("bogie:bogie1")) check(bogie->nodes.size() == 3 && std::abs(bogie->low[2] - 3.0f) < 1e-3f && std::abs(bogie->high[2] - 6.0f) < 1e-3f, "a bogie with its wheel sets, where it stands");
    if (const auto* pantograph = part("pantograph:1")) check(pantograph->nodes.size() == 2 && pantograph->low[1] > 3.9f, "a pantograph's nodes up on the roof: " + std::to_string(pantograph->nodes.size()) + ", " + std::to_string(pantograph->low[1]));
    if (const auto* control = part("control:3")) {
        // The cab is turned round in its car: x and z the other way.
        check(control->name == "Brake valve" && control->inside && std::abs(control->low[0] + 0.4f) < 1e-3f && control->low[2] < -1.0f, "a control of the turned cab");
        std::string positions;
        for (const auto& [name, value] : control->facts)
            if (value.find('\n') != std::string::npos) positions = value;
        check(positions == "0 — Release\n1 — Running place\n2 — 3\n3 — Lap\n5 — Emer [gency]", "its positions as they are called: " + positions);
    }
    check(tree.cab() >= 0 && tree.models[static_cast<std::size_t>(tree.cab())].turned && tree.seat && std::abs((*tree.seat)[2] + 0.4f) < 1e-4f && std::abs((*tree.seat)[1] - 2.41f) < 1e-4f, "where the eye sits");

    // A ray from the left at the door, then with the body not shown.
    std::vector<bool> shown(tree.models.size(), true);
    const auto hit = editor::hit_car(tree, {-20.0f, 1.8f, 6.5f}, {1.0f, 0.0f, 0.0f}, shown);
    check(hit && hit->model == 0 && std::abs(hit->distance - 18.6f) < 1e-3f, "the ray meets the door first: " + std::to_string(hit ? hit->distance : -1.0f));
    if (hit) check(tree.parts[static_cast<std::size_t>(tree.part_of(hit->model, hit->node))].key == "door:0", "and it is the door");
    shown[0] = false;
    const auto inside = editor::hit_car(tree, {-20.0f, 1.3f, -1.1f}, {1.0f, 0.0f, 0.0f}, shown);
    check(inside && inside->model == tree.cab(), "the cab behind the body not shown");
    check(!editor::hit_car(tree, {-20.0f, 50.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, shown), "past everything");

    // A part the car's data place, moved: at once as if read there, its
    // triangles, its box and its group's with it.
    {
        const editor::StockItem item{.folder = "Loco", .name = "carrier"};
        auto car = formats::load_wagon(vfs, item.folder, item.name, false);
        check(car.ok() && car.freight_shape == "loco.s", "a car with a second model: " + car.error);
        auto moved = editor::read_car_tree(vfs, item, car);
        check(!editor::stand_parts(moved, car), "where it was: nothing moves");
        car.freight_place = {1.0f, 2.0f, -3.0f, 90.0f, 0.0f, 0.0f};
        car.lights.front().states.front().position = {0.0f, 5.0f, 6.0f};
        check(editor::part_place(car, "load") == car.freight_place && editor::part_place(car, "lamp:0")->y == 5.0f && !editor::part_place(car, "lamp:1") && !editor::part_place(car, "body"), "the places of its parts");
        const auto there = editor::read_car_tree(vfs, item, car);
        check(editor::stand_parts(moved, car) && !editor::stand_parts(moved, car), "it moves once");
        const auto near = [](const std::array<float, 3>& a, const std::array<float, 3>& b) { return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) < 1e-3f; };
        bool same = moved.parts.size() == there.parts.size();
        for (std::size_t i = 0; same && i < there.parts.size(); ++i) {
            const auto &a = moved.parts[i], &b = there.parts[i];
            if (a.key != b.key || a.placed() != b.placed() || (a.placed() && !(near(a.low, b.low) && near(a.high, b.high)))) same = false, std::cerr << "another box: " << b.key << '\n';
        }
        check(same, "every box as if it were read there");
        const std::vector<bool> all(moved.models.size(), true);
        // Its door, turned to the right by the quarter turn: (6.5, 1.8, 1.4) from its place.
        const auto hit = editor::hit_car(moved, {7.5f, 3.8f, 20.0f}, {0.0f, 0.0f, -1.0f}, all);
        const auto same_hit = editor::hit_car(there, {7.5f, 3.8f, 20.0f}, {0.0f, 0.0f, -1.0f}, all);
        check(hit && same_hit && hit->model == 1 && hit->node == same_hit->node && std::abs(hit->distance - same_hit->distance) < 1e-3f && std::abs(hit->distance - 21.6f) < 1e-3f,
              "a ray meets it there: " + std::to_string(hit ? hit->distance : -1.0f));
    }

    // The points: a group of their own, each with its model where it stands,
    // by its node, or a mark there; moved at once as if read there.
    {
        using Attach = formats::CarAttach;
        const editor::StockItem item{.folder = "Loco", .name = "loco", .engine = true};
        auto car = formats::load_wagon(vfs, item.folder, item.name, true);
        const auto bare = editor::read_car_tree(vfs, item, car);
        const auto group = bare.find("car/points");
        check(group > 0 && bare.parts[static_cast<std::size_t>(group)].children.empty(), "no points: their group is there for the first one");
        car.attached = {{.name = "Post", .place = {1.0f, 2.0f, 3.0f}, .model = "loco.s"},
                        {.name = "On a bogie", .place = {0.0f, 1.0f, 0.0f, 90.0f}, .node = "bogie1", .model = "CAB/cab.s", .shown = Attach::Shown::inside},
                        {.name = "Bare", .place = {0.0f, 5.0f, 0.0f}},
                        {.name = "Lost", .place = {0.0f, 6.0f, 0.0f}, .node = "NOWHERE", .model = "nothing.s"}};
        auto now = editor::read_car_tree(vfs, item, car);
        check(sound(now, "with points") && now.parts[static_cast<std::size_t>(now.find("car/points"))].children.size() == 4, "four points");
        const auto part = [&](const editor::CarTree& in, const char* key) -> const editor::CarPart& { return in.parts[static_cast<std::size_t>(in.find(key))]; };
        const auto model = [&](const char* key) -> const editor::CarModel& { return now.models[static_cast<std::size_t>(part(now, key).model)]; };
        check(part(now, "attach:post").kind == Kind::point && model("attach:post").ok() && model("attach:post").seen == Attach::Shown::always && part(now, "attach:post").children.empty(), "a point with its model, whole");
        // The loco's door (-1.4, 1.3, 6) and the bogie's own square (0, 0.5, 4).
        check(std::abs(part(now, "attach:post").low[0] + 0.4f) < 1e-3f && std::abs(part(now, "attach:post").low[1] - 2.0f) < 1e-3f, "its box where the point is");
        const auto on_bogie = now.frame_of("BOGIE1");
        check(std::abs(on_bogie[3].y - 0.5f) < 1e-4f && std::abs(on_bogie[3].z - 4.0f) < 1e-4f && now.frame_of("") == glm::mat4{1.0f} && now.frame_of("no such") == glm::mat4{1.0f}, "what a point on a node stands by");
        check(model("attach:on a bogie").ok() && model("attach:on a bogie").seen == Attach::Shown::inside && std::abs(model("attach:on a bogie").stands[3].y - 1.5f) < 1e-4f && std::abs(model("attach:on a bogie").stands[3].z - 4.0f) < 1e-4f, "one on a bogie, by it");
        check(part(now, "attach:bare").model < 0 && part(now, "attach:bare").placed() && std::abs(part(now, "attach:bare").low[1] - 4.88f) < 1e-3f, "one with no model has a mark's box");
        const auto told = [&](const char* key, const char* what) {
            const auto& facts = part(now, key).facts;
            return std::any_of(facts.begin(), facts.end(), [&](const auto& fact) { return fact.first == what; });
        };
        check(!model("attach:lost").ok() && part(now, "attach:lost").placed() && told("attach:lost", "Not shown") && told("attach:lost", "Moves with") && !told("attach:post", "Moves with"), "neither its model nor its node: both said, it stands on the car");
        check(!editor::stand_parts(now, car), "where they were: nothing moves");
        car.attached[0].place = {-1.0f, 2.0f, 3.0f, 0.0f, 0.0f, 30.0f};
        car.attached[1].place = {0.5f, 1.0f, 0.0f, 45.0f};
        car.attached[2].place.y = 4.0f;
        check(editor::stand_parts(now, car) && !editor::stand_parts(now, car), "they move once");
        const auto there = editor::read_car_tree(vfs, item, car);
        bool same = now.parts.size() == there.parts.size();
        for (std::size_t i = 0; same && i < there.parts.size(); ++i)
            for (int k = 0; k < 3; ++k)
                if (there.parts[i].placed() && (std::abs(now.parts[i].low[k] - there.parts[i].low[k]) > 1e-3f || std::abs(now.parts[i].high[k] - there.parts[i].high[k]) > 1e-3f)) same = false, std::cerr << "another box: " << there.parts[i].key << '\n';
        check(same, "every box as if it were read there");
    }

    if (failures > 0) return; // the rest asks for what was not found
    const auto found = editor::find_parts(tree, "BRAKE valve");
    const auto shown_count = std::count(found.begin(), found.end(), true);
    check(found[static_cast<std::size_t>(tree.find("control:3"))] && found[static_cast<std::size_t>(tree.find("cab"))] && found[0] && !found[static_cast<std::size_t>(tree.find("body"))] && shown_count == 4,
          "a search: what it found and what that stands under: " + std::to_string(shown_count));
    check(editor::find_parts(tree, " ") == std::vector<bool>(tree.parts.size(), true), "no search: everything");

    const auto none = read("none", false);
    check(none.ok() && sound(none, "none") && !none.models.front().ok() && none.find("load") >= 0 && none.cab() < 0 && !none.seat, "a car whose models are not there still has a tree");
    check(none.parts[static_cast<std::size_t>(none.find("load"))].name == "Its own load", "a freight car's is a load");
    const auto passenger = read("passenger", false);
    check(passenger.ok() && passenger.find("load") >= 0 && passenger.parts[static_cast<std::size_t>(passenger.find("load"))].name == "An additional model", "another car's is one more model");
    const auto broken = read("broken", false);
    check(broken.ok() && sound(broken, "broken") && !broken.models.front().ok(), "a broken model is said");
    check(!read("bad", false).ok(), "a car not read");
    check(tree_of(root) == before, "the files are as they were");
    fs::remove_all(root, error);
}

// `whole`: every engine's (minutes); else every twelfth.
int installation(const fs::path& root, const bool whole) {
    openrts::core::Vfs vfs;
    auto config = openrts::core::load_installation_config(root);
    config.folders = {"TRAINS", "GLOBAL"};
    openrts::core::mount_installation(vfs, root, config);
    const auto rules = openrts::simulation::StockRules::of(vfs);
    std::map<Kind, std::size_t> kinds;
    std::size_t engines = 0, wagons = 0, seen = 0, different = 0, parts = 0, most = 0, cabs = 0, bare = 0, near_side = 0, far_side = 0;
    std::map<std::string, std::size_t> errors;
    std::string biggest, slowest;
    double all = 0.0, longest = 0.0;
    std::vector<double> times;
    std::set<std::string> shapes;
    for (const auto& item : editor::list_stock(vfs)) {
        // The engines whose models were not read yet, every 40th wagon.
        if (!item.engine && ++seen % (whole ? 40 : 480) != 0) continue;
        const auto car = formats::load_wagon(vfs, item.folder, item.name, item.engine, rules);
        if (!car.ok()) continue;
        if (!shapes.insert(openrts::core::fold_case(item.folder + "/" + car.shape + "|" + (car.engine ? car.engine->cabin : car.interior))).second) continue;
        if (item.engine && !whole && ++different % 12 != 0) continue;
        const auto began = std::chrono::steady_clock::now();
        const auto tree = editor::read_car_tree(vfs, item, car);
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        const auto name = item.folder + "/" + item.name;
        times.push_back(ms);
        all += ms;
        if (ms > longest) longest = ms, slowest = name;
        ++(item.engine ? engines : wagons);
        if (!tree.ok() || !sound(tree, name)) {
            check(false, name + ": " + tree.error);
            continue;
        }
        parts += tree.parts.size();
        if (tree.parts.size() > most) most = tree.parts.size(), biggest = name;
        cabs += tree.cab() >= 0 ? 1 : 0;
        for (const auto& part : tree.parts) ++kinds[part.kind];
        for (const auto& model : tree.models)
            if (!model.ok()) ++errors[model.error.substr(0, model.error.find(':'))];
        // From beside the car its near side is met, not the far one's back.
        const std::vector<bool> body{true};
        for (const float z : {-3.0f, 0.0f, 3.0f})
            for (const float side : {-1.0f, 1.0f})
                if (const auto hit = editor::hit_car(tree, {side * 11.5f, 2.0f, z}, {-side, 0.0f, 0.0f}, body)) ++(hit->distance < 11.5f ? near_side : far_side);
        if (tree.find("bogie:bogie1") < 0 && tree.find("axle:wheels1") < 0 && tree.find("axle:wheels11") < 0) ++bare;
    }
    std::sort(times.begin(), times.end());
    check(engines > (whole ? 1200 : 100), "the installation's engines are read");
    std::cout << "a ray from beside: the near side " << near_side << ", the far one " << far_side << '\n';
    check(near_side > 20 * far_side, "a car's faces look outwards");
    if (times.empty()) return 1;
    std::cout << engines << " engines and " << wagons << " wagons of different models: " << parts / times.size() << " parts each, " << most << " at most (" << biggest << "); " << cabs << " with a cab or a salon, " << bare
              << " with no running gear named\n"
              << all / static_cast<double>(times.size()) << " ms each, " << times[times.size() / 2] << " the middle one, " << times[times.size() * 95 / 100] << " at 95 %, " << longest << " the longest (" << slowest << ")\n";
    for (const auto& [kind, count] : kinds) std::cout << "  kind " << static_cast<int>(kind) << ": " << count << '\n';
    for (const auto& [text, count] : errors) std::cout << "  " << text << ": " << count << '\n';
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    if (argc >= 2) return installation(openrts::core::utf8_path(argv[1]), argc >= 3 && std::string_view(argv[2]) == "all");
    own_files();
    if (failures == 0) std::cout << "a car's tree: all as meant\n";
    return failures == 0 ? 0 : 1;
}
