// Moving and renaming a project's files (docs/editor.md, "Moving assets"):
// the references follow, what is MSTS's is listed and not touched, the move
// taken back returns every file byte for byte, a failure in the middle and
// a program killed midway leave nothing half done, a file moved by hand
// has its references led to the new place. Models of other programs: an OBJ
// with its .mtl, an FBX with its images, built as before after a move.

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#endif

#include <openrts/assets/scatter.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/move.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/ui/text.hpp>

#include "model_files.hpp"
#include "test_temp.hpp"

using namespace openrts;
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

// Every file and folder of the project with its bytes.
std::map<std::string, std::string> picture_of(const fs::path& root) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(root))
        out[utf8(entry.path().lexically_relative(root))] = entry.is_regular_file() ? read(entry.path()) : "(folder)";
    return out;
}

void expect_same(const std::map<std::string, std::string>& was, const fs::path& root, const std::string& when) {
    const auto now = picture_of(root);
    for (const auto& [name, bytes] : was) {
        const auto it = now.find(name);
        if (it == now.end()) check(false, when + ": " + name + " is gone");
        else check(it->second == bytes, when + ": " + name + " is not as it was:\n" + it->second + "\nwas\n" + bytes);
    }
    for (const auto& [name, bytes] : now)
        check(was.contains(name) || name.starts_with("Library"), when + ": " + name + " is new");
}

std::string shape(const std::string& image) {
    return formats::utf16_file_bytes("SIMISA@@@@@@@@@@JINX0s1t______\n\nshape (\n\tshape_header ( 00000000 00000000 )\n\tvolumes ( 0 )\n\tshader_names ( 1 named_shader ( TexDiff ) )\n"
           "\ttexture_filter_names ( 1 named_filter_mode ( MipLinear ) )\n\tpoints ( 0 )\n\tuv_points ( 0 )\n\tnormals ( 0 )\n\tsort_vectors ( 0 )\n"
           "\tcolours ( 0 )\n\tmatrices ( 0 )\n\timages ( 1 image ( \"" + image + "\" ) )\n\ttextures ( 0 )\n)\n");
}

const std::string scene_name = "tiles/w-006085+014945.scene.json5";
const std::string scatter_name = "-6085_14945.scatter.json5";

project::Project make_project(const fs::path& root) {
    std::error_code ec;
    fs::remove_all(root, ec);
    std::string error;
    auto made = project::create_project(root, "Перенос", "Move", error);
    check(made.has_value(), "the project: " + error);
    auto p = *made;
    const auto c = p.content();
    write(c / "SHAPES" / path("Дом 1.s"), shape("wall.ace"));
    write(c / "SHAPES" / path("Дом 1.sd"), "SIMISA@@@@@@@@@@JINX0t1t______\nshape ( \"Дом 1.s\" ESD_Detail_Level ( 0 ) )\n");
    write(c / "SHAPES" / path("Дом 1.s.material.json5"),
          "// Материал дома, \"wall.png\" не здесь\r\n{ format: \"openrts-shape-material/1\", primitives: [\r\n"
          "  { match: { image: \"wall.ace\" }, orm: { texture: '..\\\\TEXTURES\\\\wall_orm.png', uv: 1 } },\r\n] }\r\n");
    write(c / "TEXTURES" / "wall.ace", "ace1");
    write(c / "TEXTURES" / "SNOW" / "wall.ace", "ace1 in the snow");
    write(c / "TEXTURES" / "wall.material.json5", "{ format: \"openrts-material/1\",   normal: 'wall_n.png' } // хвост");
    write(c / "TEXTURES" / "wall_n.png", "png normal");
    write(c / "TEXTURES" / "wall_orm.png", "png orm");
    write(c / "Models" / "bench" / "bench.gltf",
          "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":4,\"uri\":\"bench.bin\"}],\"images\":[{\"uri\":\"../%D0%94%D1%83%D0%B1.png\"}]}");
    write(c / "Models" / "bench" / "bench.bin", "bin!");
    write(c / "Models" / path("Дуб.png"), "png oak");
    write(c / "WORLD" / "w-006085+014945.w",
          formats::utf16_file_bytes("SIMISA@@@@@@@@@@JINX0w0t______\nTr_Worldfile (\n\tStatic (\n\t\tUiD ( 17 )\n\t\tFileName ( \"дом 1.S\" )\n\t)\n)\n"));
    scene::Scene s;
    s.create("Дом у пути").add<scene::Model>().file.path = "дом 1.s"; // another case
    s.create("Второй").add<scene::Model>().file.path = "Дом 1.s";
    s.create("bench").add<scene::Model>().file.path = "models\\BENCH\\bench.gltf"; // the other slash
    s.create("a GLOBAL one").add<scene::Model>().file.path = "pole.s";
    auto text = scene::save_scene(s);
    text.insert(text.find('\n') + 1, "// рукой: 'дом 1.s' остаётся в примечании\n");
    write(p.scenes() / path(scene_name), text);
    // Planted by the brush, then the file touched by hand: the house, the bench
    // under another case and slash, the game's own, the house once more.
    write(p.scatter() / scatter_name,
          "// посажено: \"дом 1.s\"\r\n{ format: \"openrts-scatter\", version: 1, tile: [-6085, 14945],\r\n"
          "  models: [ \"дом 1.s\", 'models\\\\BENCH\\\\bench.gltf', \"pole.s\",\r\n    \"Дом 1.s\" ],\r\n"
          "  instances: [ [1,0,1,2,3,0], [2,1,1,2,9,0], [3,2,8,2,3,0,1.5], [4,3,-4,2,3,0] ] }\r\n");
    return p;
}

project::MoveOptions options() {
    project::MoveOptions o;
    o.in_game = [](const core::VirtualPath& at) { return at.key() == "global/shapes/pole.s"; };
    return o;
}

std::string files_of(const project::MovePlan& plan) {
    std::vector<std::string> names;
    for (const auto& m : plan.files) names.push_back(m.from + " > " + m.to);
    std::sort(names.begin(), names.end());
    std::string out;
    for (const auto& n : names) out += n + "\n";
    return out;
}

std::string changed_of(const project::MovePlan& plan) {
    std::vector<std::string> names;
    for (const auto& c : plan.changes) names.push_back(project::shown_name(c.file) + " " + std::to_string(c.references));
    std::sort(names.begin(), names.end());
    std::string out;
    for (const auto& n : names) out += n + "\n";
    return out;
}

void expect(const std::string& got, const std::string& wanted, const std::string& what) {
    check(got == wanted, what + ":\n" + got + "\nwanted\n" + wanted);
}

// Every reference leads where it led, in the files of now.
void expect_leads(const project::Project& p, const std::map<std::string, std::string>& wanted) {
    project::ScanOptions scan;
    scan.in_game = options().in_game;
    const auto all = project::References::scan(p, scan);
    check(all != nullptr, "scanned");
    if (!all) return;
    for (const auto& [use, target] : wanted) {
        const auto bar = use.find('|');
        const auto text = use.substr(bar + 1);
        const auto file = project::source_named(use.substr(0, bar));
        bool found = false;
        for (const auto& need : all->needs(file))
            if (need.reference->text == text) {
                found = true;
                check(need.found->path == target, use + " leads to " + need.found->path + ", not " + target);
            }
        std::string has;
        for (const auto& need : all->needs(file)) has += " " + need.reference->text;
        check(found, use + ": no such reference; it has" + has);
    }
}

void move_checks(const fs::path& work) {
    const auto p = make_project(work / path("Перенос с пробелом"));
    const auto was = picture_of(p.root);
    const std::string scene = "Scenes/" + scene_name, planted = "Scatter/" + scatter_name;

    // The shape into another folder under another name.
    auto plan = project::plan_move(p, {{"shapes/ДОМ 1.s", "Models/Старые дома/Дом №1.s"}}, options());
    check(plan.ok(), "planned: " + plan.error);
    expect_same(was, p.root, "a plan writes nothing");
    expect(files_of(plan),
           "SHAPES/Дом 1.s > Models/Старые дома/Дом №1.s\n"
           "SHAPES/Дом 1.s.material.json5 > Models/Старые дома/Дом №1.s.material.json5\n"
           "SHAPES/Дом 1.sd > Models/Старые дома/Дом №1.sd\n",
           "what goes");
    check(plan.asked == 1, "one of them asked for");
    expect(changed_of(plan), "Models/Старые дома/Дом №1.s.material.json5 1\n" + planted + " 2\n" + scene + " 2\n", "what is rewritten");
    check(plan.left.size() == 1 && project::shown_name(plan.left[0].file) == "WORLD/w-006085+014945.w" && plan.left[0].object == 17 && plan.left[0].leads_now == "SHAPES/Дом 1.s"
              && plan.left[0].leads_after.empty(),
          "the .w is listed: " + std::to_string(plan.left.size()));
    std::string error;
    check(project::apply_move(p, plan, error), "moved: " + error);
    check(!fs::exists(p.library() / "move"), "no journal left");
    expect_leads(p, {{scene + "|Models/Старые дома/Дом №1.s", "Models/Старые дома/Дом №1.s"},
                     {scene + "|models\\BENCH\\bench.gltf", "Models/bench/bench.gltf"},
                     {scene + "|pole.s", "GLOBAL/SHAPES/pole.s"},
                     {planted + "|Models/Старые дома/Дом №1.s", "Models/Старые дома/Дом №1.s"},
                     {planted + "|models\\BENCH\\bench.gltf", "Models/bench/bench.gltf"},
                     {planted + "|pole.s", "GLOBAL/SHAPES/pole.s"},
                     {"Models/Старые дома/Дом №1.s.material.json5|..\\..\\TEXTURES\\wall_orm.png", "TEXTURES/wall_orm.png"},
                     {"Models/Старые дома/Дом №1.s|wall.ace", "TEXTURES/wall.ace"}});
    check(read(p.scenes() / path(scene_name)).find("// рукой: 'дом 1.s' остаётся в примечании\n") != std::string::npos, "a comment stays as it is");
    check(read(p.content() / "WORLD" / "w-006085+014945.w") == was.at("Content/WORLD/w-006085+014945.w"), "the .w is not touched");
    // The planting: its models' names alone, each at its number; so it reads.
    const auto trees = assets::parse_scatter_tile(read(p.scatter() / scatter_name), scatter_name);
    check(trees.ok() && trees.models == std::vector<std::string>{"Models/Старые дома/Дом №1.s", "models\\BENCH\\bench.gltf", "pole.s", "Models/Старые дома/Дом №1.s"}
              && trees.instances.size() == 4,
          "the planting's models: " + trees.error + read(p.scatter() / scatter_name));
    check(read(p.scatter() / scatter_name).starts_with("// посажено: \"дом 1.s\"\r\n{ format: \"openrts-scatter\", version: 1, tile: [-6085, 14945],\r\n  models: ["), "the rest to the letter");

    // Back, forth and back: byte for byte.
    const auto moved = picture_of(p.root);
    const auto back = project::plan_back(p, plan);
    check(back.ok() && project::apply_move(p, back, error), "back: " + back.error + error);
    expect_same(was, p.root, "taken back");
    const auto again = project::plan_back(p, back);
    check(again.ok() && project::apply_move(p, again, error), "again: " + again.error + error);
    expect_same(moved, p.root, "done again");
    // A file saved since: its references go back, the rest stays.
    const auto material = p.content() / path("Models/Старые дома/Дом №1.s.material.json5");
    auto edited = read(material);
    edited.insert(0, "// новое\n");
    write(material, edited);
    const auto late = project::plan_back(p, again);
    check(late.ok() && project::apply_move(p, late, error), "back after an edit: " + late.error + error);
    auto wanted = was;
    wanted["Content/SHAPES/Дом 1.s.material.json5"].insert(0, "// новое\n");
    expect_same(wanted, p.root, "taken back after an edit");
}

void more_checks(const fs::path& work) {
    std::string error;
    {
        // An image: its material and its snowy variant with it; the shape's image name is MSTS's.
        const auto p = make_project(work / "image");
        const auto was = picture_of(p.root);
        const auto plan = project::plan_move(p, {{"TEXTURES/wall.ace", "TEXTURES/Дома/стена.ace"}}, options());
        expect(files_of(plan),
               "TEXTURES/SNOW/wall.ace > TEXTURES/Дома/SNOW/стена.ace\nTEXTURES/wall.ace > TEXTURES/Дома/стена.ace\n"
               "TEXTURES/wall.material.json5 > TEXTURES/Дома/стена.material.json5\n",
               "an image goes with");
        check(plan.left.size() == 1 && project::shown_name(plan.left[0].file) == "SHAPES/Дом 1.s", "the shape's own image name is listed: " + std::to_string(plan.left.size()));
        check(project::apply_move(p, plan, error), "moved: " + error);
        expect_leads(p, {{"TEXTURES/Дома/стена.material.json5|../wall_n.png", "TEXTURES/wall_n.png"}});
        const auto back = project::plan_back(p, plan);
        check(project::apply_move(p, back, error), "back: " + error);
        expect_same(was, p.root, "the image taken back");
    }
    {
        // Two images of one material: it stays, and is said to.
        const auto p = make_project(work / "shared");
        write(p.content() / "TEXTURES" / "wall.png", "png");
        const auto plan = project::plan_move(p, {{"TEXTURES/wall.ace", "TEXTURES/old/wall.ace"}}, options());
        check(plan.ok() && files_of(plan).find("material") == std::string::npos && !plan.warnings.empty(), "a shared material stays: " + files_of(plan));
    }
    {
        // A whole folder; what is relative inside it stays as written.
        const auto p = make_project(work / "folder");
        const auto was = picture_of(p.root);
        const auto plan = project::plan_move(p, {{"models", "Модели/мебель"}}, options());
        check(plan.files.size() == 3, "the folder's files: " + files_of(plan));
        expect(changed_of(plan), "Scatter/" + scatter_name + " 1\nScenes/" + scene_name + " 1\n", "only the scene and the planting are rewritten");
        check(project::apply_move(p, plan, error), "moved: " + error);
        check(!fs::exists(p.content() / "Models"), "the empty folder goes");
        expect_leads(p, {{"Scenes/" + scene_name + "|Модели\\мебель\\bench\\bench.gltf", "Модели/мебель/bench/bench.gltf"}});
        check(project::apply_move(p, project::plan_back(p, plan), error), "back: " + error);
        expect_same(was, p.root, "the folder taken back");
    }
    {
        // A glTF with its own buffer; another case of the same name; two names exchanged.
        const auto p = make_project(work / "names");
        auto plan = project::plan_move(p, {{"Models/bench/bench.gltf", "Models/seat.gltf"}}, options());
        expect(files_of(plan), "Models/bench/bench.bin > Models/bench.bin\nModels/bench/bench.gltf > Models/seat.gltf\n", "the buffer goes along");
        check(project::apply_move(p, plan, error), "moved: " + error);
        expect_leads(p, {{"Models/seat.gltf|Дуб.png", "Models/Дуб.png"}, {"Models/seat.gltf|bench.bin", "Models/bench.bin"}});
        const auto was = picture_of(p.root);
        plan = project::plan_move(p, {{"TEXTURES/wall_n.png", "TEXTURES/Wall_N.png"}}, options());
        check(plan.ok() && plan.changes.empty() && project::apply_move(p, plan, error), "another case: " + plan.error + error);
        check(picture_of(p.root).contains("Content/TEXTURES/Wall_N.png"), "the new case is on the disk");
        check(project::apply_move(p, project::plan_back(p, plan), error), "back: " + error);
        expect_same(was, p.root, "the case taken back");
        plan = project::plan_move(p, {{"TEXTURES/wall_n.png", "TEXTURES/wall_orm.png"}, {"TEXTURES/wall_orm.png", "TEXTURES/wall_n.png"}}, options());
        check(plan.ok() && project::apply_move(p, plan, error), "exchanged: " + plan.error + error);
        check(read(p.content() / "TEXTURES" / "wall_orm.png") == "png normal", "one in the other's place");
        expect_leads(p, {{"TEXTURES/wall.material.json5|wall_orm.png", "TEXTURES/wall_orm.png"}});
        check(project::apply_move(p, project::plan_back(p, plan), error), "back: " + error);
        expect_same(was, p.root, "the exchange taken back");
    }
    {
        // Refused, with nothing done.
        const auto p = make_project(work / "refused");
        const auto was = picture_of(p.root);
        const std::vector<std::pair<project::FileMove, std::string>> bad{
            {{"TEXTURES/wall.ace", "TEXTURES/wall_n.ace.png"}, "another extension"}, {{"TEXTURES/wall_n.png", "TEXTURES/wall_orm.png"}, "a name taken"},
            {{"TEXTURES/wall_n.png", "TEXTURES/WALL_ORM.PNG"}, "a name taken, another case"}, {{"TEXTURES/wall_n.png", "../wall_n.png"}, "out of Content"},
            {{"TEXTURES/wall_n.png", "TEXTURES/../../x.png"}, "out of Content by a way round"}, {{"TEXTURES/wall_n.png", "C:/x.png"}, "a disk"},
            {{"TEXTURES/wall_n.png", "/x.png"}, "from the disk's root"}, {{"TEXTURES/wall_n.png", "TEXTURES/a?.png"}, "a letter Windows refuses"},
            {{"TEXTURES/wall_n.png", "TEXTURES/nul.png"}, "a name Windows keeps"}, {{"TEXTURES/wall_n.png", "TEXTURES/COM1.png"}, "a port's name"},
            {{"TEXTURES/wall_n.png", "TEXTURES/lpt9 .a.png"}, "a port's name with a blank and more after it"}, {{"TEXTURES/wall_n.png", "TEXTURES/com\xC2\xB2.png"}, "com and a raised 2"},
            {{"TEXTURES/wall_n.png", "Aux/x.png"}, "a folder of such a name"}, {{"TEXTURES/wall_n.png", "TEXTURES/ .png"}, "a blank first"},
            {{"TEXTURES/wall_n.png", "Scenes/x.png"}, "the scenes' folder"}, {{"TEXTURES/wall_n.png", "scatter/x.png"}, "the planting's folder"},
            {{"Models", "Scenes"}, "a whole folder called as the scenes' one"}, {{"Models", "terrain"}, "a whole folder called as the ground's one"},
            {{"Scatter/" + scatter_name, "x.scatter.json5"}, "a planting tile"}, {{"TEXTURES/none.png", "TEXTURES/x.png"}, "no such file"},
            {{"Scenes/" + scene_name, "x.scene.json5"}, "a scene"}, {{"Models", "Models/in/itself"}, "a folder into itself"},
            {{"TEXTURES/wall_n.png", "TEXTURES/wall_n.png"}, "the same name"}, {{"TEXTURES/wall_n.png", "TEXTURES/wall.ace/x.png"}, "a file for a folder"}};
        for (const auto& [move, what] : bad) {
            const auto plan = project::plan_move(p, {move}, options());
            check(!plan.ok(), what + ": refused");
            check(!project::apply_move(p, plan, error) && !error.empty(), what + ": not done");
        }
        expect_same(was, p.root, "refused");
        // The project's shape in the place of the installation's.
        const auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "SHAPES/pole.s"}}, options());
        check(plan.ok() && plan.warnings.size() == 1, "a name of the game's: said " + std::to_string(plan.warnings.size()));
    }
}

// Built with nothing missing: the models' warnings of their images.
std::string built_without(const project::Project& p, const fs::path& output) {
    const auto report = project::build_project(p, {.output = output, .jobs = 2, .version = "test"});
    std::string out = report.error;
    for (const auto& s : report.sources)
        if (s.state == project::SourceState::State::failed || s.message.find("texture") != std::string::npos || s.message.find("not beside") != std::string::npos)
            out += project::shown_name(s.source) + ": " + s.message + "\n";
    return out;
}

// Models of other programs, the names in their own texts rewritten too.
void model_checks(const fs::path& work) {
    const auto png = model_files::plain_png();
    const std::string scene = "Scenes/" + scene_name;
    const auto make = [&](const std::string& name) {
        std::error_code ec;
        fs::remove_all(work / name, ec);
        std::string error;
        const auto p = *project::create_project(work / name, "Модели", "Models", error);
        const auto m = p.content() / "Models";
        write(m / path("Вагон 1.obj"), "# units: metres\r\nmtllib Вагон 1.mtl\r\nv 0 0 0\r\nv 1 0 0\r\nv 0 1 0\r\nvt 0 0\r\nusemtl Кузов\r\nf 1/1 2/1 3/1\r\n");
        write(m / path("Вагон 1.mtl"), "# карты\r\nnewmtl Кузов\r\nmap_Kd -s 2 2 1 Краска кузова.png\r\nnorm ..\\Общее\\грязь n.png\r\nmap_Pr C:\\work\\rough.png\r\n");
        write(m / path("Вагон 1.obj.import.json5"), "{ unit: \"m\" }");
        write(m / path("Краска кузова.png"), png);
        write(m / "textures" / "rough.png", png);
        write(p.content() / path("Общее") / path("грязь n.png"), png);
        write(m / "bogie.fbx", model_files::binary_fbx(model_files::make_fbx({.carried = false, .image = "oak.png"})));
        write(m / "maps" / "oak.png", png);
        scene::Scene s;
        s.create("wagon").add<scene::Model>().file.path = "Models/Вагон 1.obj";
        s.create("bogie").add<scene::Model>().file.path = "Models/bogie.fbx";
        write(p.scenes() / path(scene_name), scene::save_scene(s));
        return p;
    };
    std::string error;
    const auto there_and_back = [&](const project::Project& p, const project::MovePlan& plan, const std::string& what, const std::map<std::string, std::string>& leads) {
        auto was = picture_of(p.root);
        std::erase_if(was, [](const auto& f) { return f.first.starts_with("Library"); }); // the builds' own
        check(plan.ok() && project::apply_move(p, plan, error), what + ": " + plan.error + error);
        expect_leads(p, leads);
        const auto missing = built_without(p, work / "models-built");
        check(missing.empty(), what + ": built after it: " + missing);
        const auto back = project::plan_back(p, plan);
        check(back.ok() && project::apply_move(p, back, error), what + ", back: " + back.error + error);
        expect_same(was, p.root, what + " taken back");
    };
    const auto p = make("models");
    check(built_without(p, work / "models-built").empty(), "it builds as it is: " + built_without(p, work / "models-built"));

    // An OBJ under another name in another folder: its .mtl and settings go
    // along, the images stay and the .mtl leads to them; a path that leads
    // there still is as it was, another machine's is a good one now.
    auto plan = project::plan_move(p, {{"Models/Вагон 1.obj", "Подвижной состав/Вагон 2.obj"}}, options());
    expect(files_of(plan),
           "Models/Вагон 1.mtl > Подвижной состав/Вагон 2.mtl\nModels/Вагон 1.obj > Подвижной состав/Вагон 2.obj\n"
           "Models/Вагон 1.obj.import.json5 > Подвижной состав/Вагон 2.obj.import.json5\n",
           "what goes with an OBJ");
    expect(changed_of(plan), scene + " 1\nПодвижной состав/Вагон 2.mtl 2\nПодвижной состав/Вагон 2.obj 1\n", "what is rewritten for an OBJ");
    check(plan.left.empty() && plan.warnings.empty(), "nothing left of an OBJ");
    there_and_back(p, plan, "an OBJ moved",
                   {{"Подвижной состав/Вагон 2.obj|Вагон 2.mtl", "Подвижной состав/Вагон 2.mtl"},
                    {"Подвижной состав/Вагон 2.mtl|../Models/Краска кузова.png", "Models/Краска кузова.png"},
                    {"Подвижной состав/Вагон 2.mtl|..\\Общее\\грязь n.png", "Общее/грязь n.png"},
                    {"Подвижной состав/Вагон 2.mtl|..\\Models\\textures\\rough.png", "Models/textures/rough.png"},
                    {scene + "|Подвижной состав/Вагон 2.obj", "Подвижной состав/Вагон 2.obj"}});

    // Its image and its .mtl renamed by themselves.
    plan = project::plan_move(p, {{"Models/Краска кузова.png", "Models/textures/новая краска.png"}}, options());
    expect(changed_of(plan), "Models/Вагон 1.mtl 1\n", "an image's name is in the .mtl");
    there_and_back(p, plan, "an OBJ's image renamed", {{"Models/Вагон 1.mtl|textures/новая краска.png", "Models/textures/новая краска.png"}});
    plan = project::plan_move(p, {{"Models/Вагон 1.mtl", "Models/материалы/кузов.mtl"}}, options());
    expect(changed_of(plan), "Models/Вагон 1.obj 1\nModels/материалы/кузов.mtl 2\n", "an .mtl's name is in the OBJ");
    check(plan.warnings.empty(), "it names its .mtl: joined still");
    there_and_back(p, plan, "an .mtl moved",
                   {{"Models/Вагон 1.obj|материалы/кузов.mtl", "Models/материалы/кузов.mtl"}, {"Models/материалы/кузов.mtl|../Краска кузова.png", "Models/Краска кузова.png"}});

    // A material that finds the part by its image follows the name in the .mtl.
    const auto by_image = p.content() / "Models" / path("Вагон 1.obj.material.json5");
    write(by_image, "{ format: \"openrts-shape-material/1\", primitives: [ { match: { image: \"Краска кузова.png\" }, roughness: 0.4 } ] }\n");
    plan = project::plan_move(p, {{"Models/Краска кузова.png", "Models/textures/новая краска.png"}}, options());
    expect(changed_of(plan), "Models/Вагон 1.mtl 1\nModels/Вагон 1.obj.material.json5 1\n", "an image's name is in the model's material too");
    there_and_back(p, plan, "an image a material names", {{"Models/Вагон 1.mtl|textures/новая краска.png", "Models/textures/новая краска.png"}});
    check(plan.ok() && read(by_image).find("Краска кузова.png") != std::string::npos, "the match is taken back too");
    fs::remove(by_image);

    // An FBX's names cannot be rewritten: its own images go along and lie as they did.
    plan = project::plan_move(p, {{"Models/bogie.fbx", "Подвижной состав/тележка.fbx"}}, options());
    expect(files_of(plan), "Models/bogie.fbx > Подвижной состав/тележка.fbx\nModels/maps/oak.png > Подвижной состав/maps/oak.png\n", "what goes with an FBX");
    check(plan.left.empty(), "nothing left of an FBX");
    there_and_back(p, plan, "an FBX moved",
                   {{"Подвижной состав/тележка.fbx|maps/oak.png", "Подвижной состав/maps/oak.png"}, {scene + "|Подвижной состав/тележка.fbx", "Подвижной состав/тележка.fbx"}});
    plan = project::plan_move(p, {{"Models/bogie.fbx", "Models/тележка.fbx"}}, options());
    expect(files_of(plan), "Models/bogie.fbx > Models/тележка.fbx\n", "renamed where it is: its images stay");
    there_and_back(p, plan, "an FBX renamed", {{"Models/тележка.fbx|maps/oak.png", "Models/maps/oak.png"}});
    plan = project::plan_move(p, {{"Models/maps/oak.png", "Models/maps/дуб.png"}}, options());
    check(plan.ok() && plan.left.size() == 1 && plan.left[0].file == project::Source{project::Root::content, "Models/bogie.fbx"} && plan.left[0].leads_after.empty(), "an FBX that will lose its image is listed");
    write(p.content() / "Models" / "other.fbx", read(p.content() / "Models" / "bogie.fbx"));
    plan = project::plan_move(p, {{"Models/bogie.fbx", "Подвижной состав/bogie.fbx"}}, options());
    check(plan.ok() && plan.files.size() == 1 && plan.left.size() == 1, "an image two of them have stays, and that is listed: " + files_of(plan));

    // A folder called after the FBX goes with it by its new name.
    const auto q = make("unpacked");
    fs::rename(q.content() / "Models" / "maps", q.content() / "Models" / "bogie.fbm");
    plan = project::plan_move(q, {{"Models/bogie.fbx", "New/truck.fbx"}}, options());
    expect(files_of(plan), "Models/bogie.fbm/oak.png > New/truck.fbm/oak.png\nModels/bogie.fbx > New/truck.fbx\n", "its .fbm");
    there_and_back(q, plan, "an FBX with its .fbm", {{"New/truck.fbx|maps/oak.png", "New/truck.fbm/oak.png"}});

    // A shared material into another folder: the models' files lead to it, it to its map.
    const auto shared = "{ format: \"openrts-shape-material/1\", primitives: [ { match: { name: \"Кузов\" }, material: '../Материалы/Сталь.material.json5' } ] }\n";
    const auto r = make("shared");
    write(r.content() / "Models" / path("Вагон 1.obj.material.json5"), shared);
    write(r.content() / "Models" / "bogie.fbx.material.json5", shared);
    write(r.content() / path("Материалы") / path("Сталь.material.json5"), "{ format: \"openrts-material/1\", normal: \"../Общее/грязь n.png\" }");
    const auto was = picture_of(r.root);
    plan = project::plan_move(r, {{"Материалы/Сталь.material.json5", "Материалы/металл/steel.material.json5"}}, options());
    expect(changed_of(plan), "Models/bogie.fbx.material.json5 1\nModels/Вагон 1.obj.material.json5 1\nМатериалы/металл/steel.material.json5 1\n", "what a shared material's move rewrites");
    check(plan.ok() && project::apply_move(r, plan, error), "a shared material moved: " + plan.error + error);
    expect_leads(r, {{"Models/bogie.fbx.material.json5|../Материалы/металл/steel.material.json5", "Материалы/металл/steel.material.json5"},
                     {"Материалы/металл/steel.material.json5|../../Общее/грязь n.png", "Общее/грязь n.png"}});
    const auto back = project::plan_back(r, plan);
    check(back.ok() && project::apply_move(r, back, error), "and back: " + back.error + error);
    expect_same(was, r.root, "a shared material moved and taken back");

    // The OBJ and its .mtl moved by hand: the scene alone is led there.
    fs::create_directories(q.content() / "New");
    for (const char* tail : {".obj", ".mtl", ".obj.import.json5"})
        fs::rename(q.content() / "Models" / path(std::string("Вагон 1") + tail), q.content() / "New" / path(std::string("Вагон 1") + tail));
    auto how = options();
    how.files_there = true;
    plan = project::plan_move(q, {{"Models/Вагон 1.obj", "New/Вагон 1.obj"}, {"Models/Вагон 1.mtl", "New/Вагон 1.mtl"}}, how);
    expect(changed_of(plan), "New/Вагон 1.mtl 2\n" + scene + " 1\n", "moved by hand: the .mtl leads to its images again");
    check(plan.ok() && project::apply_move(q, plan, error), "led there: " + plan.error + error);
    const auto missing = built_without(q, work / "models-built");
    check(missing.empty(), "built after a move by hand: " + missing);
}

// A failure in the middle; a program killed there.
void failure_checks(const fs::path& work) {
    const auto p = make_project(work / "failure");
    std::string error;
    auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "New/house.s"}, {"Models", "Other"}}, options());
    check(plan.ok(), "planned: " + plan.error);
    // The place of the new folder taken meanwhile: the last files cannot go.
    write(p.content() / "Other", "a file here");
    auto was = picture_of(p.root);
    check(!project::apply_move(p, plan, error) && !error.empty(), "it fails in the middle");
    expect_same(was, p.root, "a failure in the middle");
    check(!fs::exists(p.library() / "move"), "no journal left after a failure");
    fs::remove(p.content() / "Other");
#ifdef _WIN32
    // A file another program holds: the references written before it are put back.
    was = picture_of(p.root);
    {
        std::ifstream held(p.content() / "Models" / "bench" / "bench.bin", std::ios::binary);
        check(!project::apply_move(p, plan, error), "a file held by another program");
    }
    expect_same(was, p.root, "a file held");
    {
        std::ifstream held(p.scenes() / path(scene_name), std::ios::binary);
        check(!project::apply_move(p, plan, error), "a scene held by another program");
    }
    expect_same(was, p.root, "a scene held");
#endif
    // A file changed since the plan.
    const auto written = p.scenes() / path(scene_name);
    const auto text = read(written);
    write(written, text + " ");
    was = picture_of(p.root);
    check(!project::apply_move(p, plan, error), "changed since the plan: refused");
    expect_same(was, p.root, "changed since the plan");
    write(written, text);

    // Killed midway: the scene written, one file gone to its new name, one aside.
    was = picture_of(p.root);
    const auto journal = p.library() / "move";
    const auto scene = p.scenes() / path(scene_name);
    const auto change = std::find_if(plan.changes.begin(), plan.changes.end(), [](const auto& c) { return c.file.root == project::Root::scenes; });
    check(change != plan.changes.end(), "the scene is changed");
    if (change == plan.changes.end()) return;
    write(journal / "0.before", change->before);
    write(journal / "0.after", change->after);
    write(journal / "journal.json5", "{ format: \"openrts-move/1\", files: [ { from: \"SHAPES/Дом 1.s\", to: \"New/house.s\" }, { from: \"SHAPES/Дом 1.sd\", to: \"New/house.sd\" } ],\n"
                                     "  changes: [ { file: \"Scenes/" + scene_name + "\", bytes: \"0\" } ] }\n");
    write(scene, change->after);
    fs::create_directories(p.content() / "New");
    fs::rename(p.content() / "SHAPES" / path("Дом 1.s"), p.content() / "New" / "house.s");
    fs::rename(p.content() / "SHAPES" / path("Дом 1.sd"), p.content() / "SHAPES" / path("Дом 1.sd.tmp-move-1"));
    check(!project::recover_move(p).empty(), "said that it was put back");
    fs::remove(p.content() / "New"); // an empty folder of it may stay
    expect_same(was, p.root, "killed midway");
    check(!fs::exists(journal) && project::recover_move(p).empty(), "nothing to do the next time");
    // And it can be done after that.
    check(project::apply_move(p, plan, error), "done after all: " + error);
    check(project::apply_move(p, project::plan_back(p, plan), error), "and back: " + error);
    expect_same(was, p.root, "after all of it");
}

// Killed after every step in turn, and once more while it is being put back:
// the project is as before the move or as after it, never between.
void killed_checks(const fs::path& work) {
    const int failed_before = failures;
    struct Killed {};
    const auto p = make_project(work / "killed");
    write(p.content() / "SHAPES" / "second.s", shape("wall.ace"));
    const auto sources_now = [&] { // the folders aside: an empty new one may stay
        auto all = picture_of(p.root);
        std::erase_if(all, [](const auto& f) { return f.second == "(folder)" || f.first.starts_with("Library"); });
        return all;
    };
    const auto killed_after = [&](const int steps, const std::function<void()>& what) {
        int n = 0;
        project::on_move_step([&, steps] {
            if (++n == steps) throw Killed{};
        });
        bool killed = false;
        try {
            what();
        } catch (const Killed&) {
            killed = true;
        }
        project::on_move_step({});
        return killed;
    };
    const std::vector<std::pair<std::string, std::vector<project::FileMove>>> moves = {
        {"a plain move", {{"SHAPES/Дом 1.s", "New/house.s"}}},
        {"names exchanged", {{"SHAPES/Дом 1.s", "SHAPES/second.s"}, {"SHAPES/second.s", "SHAPES/Дом 1.s"}}},
        {"another case", {{"SHAPES/Дом 1.s", "SHAPES/дом 1.S"}}},
    };
    for (const auto& [what, move] : moves) {
        const auto was = sources_now();
        const auto plan = project::plan_move(p, move, options());
        check(plan.ok(), what + ": planned: " + plan.error);
        std::string error;
        check(project::apply_move(p, plan, error), what + ": done: " + error);
        const auto after = sources_now();
        check(after != was, what + ": something changed");
        const auto back = project::plan_back(p, plan);
        check(back.ok() && project::apply_move(p, back, error), what + ": back: " + back.error + error);
        check(sources_now() == was, what + ": as before");
        int points = 0, whole = 0;
        for (int step = 1; step < 200; ++step) {
            for (int again = 0; again < 200; ++again) { // killed in the recovery too; 0: not
                const bool killed = killed_after(step, [&] { (void)project::apply_move(p, plan, error); });
                const auto where = what + ", killed after step " + std::to_string(step) + " and " + std::to_string(again);
                bool killed_again = false;
                if (killed && again > 0) killed_again = killed_after(again, [&] { (void)project::recover_move(p); });
                (void)project::recover_move(p);
                const auto now = sources_now();
                check(now == was || now == after, where + ": neither before nor after");
                check(!fs::exists(p.library() / "move"), where + ": the journal is left");
                ++points;
                if (now == after) {
                    ++whole;
                    const auto undo = project::plan_back(p, plan);
                    check(undo.ok() && project::apply_move(p, undo, error), where + ": back: " + undo.error + error);
                }
                check(sources_now() == was, where + ": as before");
                if (failures > failed_before + 5) return;
                if (!killed) step = 1000; // it ran to its end
                if (!killed || (again > 0 && !killed_again)) break;
            }
        }
        check(points > 10 && whole > 0 && whole < points, what + ": killed in many places");
        std::cout << what << ": killed in " << points << " places, " << whole << " after its end\n";
    }
#ifdef _WIN32
    // The journal held by another program when the move ends: over all the same.
    {
        const auto was = sources_now();
        const auto plan = project::plan_move(p, moves[0].second, options());
        std::string error;
        std::optional<std::ifstream> held;
        project::on_move_step([&] {
            if (!held && fs::exists(p.library() / "move" / "journal.json5")) held.emplace(p.library() / "move" / "journal.json5", std::ios::binary);
        });
        check(project::apply_move(p, plan, error), "the journal held: " + error);
        project::on_move_step({});
        const auto after = sources_now();
        check(held && fs::exists(p.library() / "move" / "journal.json5"), "it was held");
        held.reset();
        check(project::recover_move(p).empty() && sources_now() == after, "a finished move is not put back");
        check(!fs::exists(p.library() / "move"), "its journal goes the next time");
        check(project::apply_move(p, project::plan_back(p, plan), error) && sources_now() == was, "back: " + error);
    }
    // It fails and cannot be put back: another move does not lose what was.
    {
        const auto was = sources_now();
        const auto plan = project::plan_move(p, moves[0].second, options());
        std::string error;
        std::optional<std::ifstream> held;
        int n = 0;
        project::on_move_step([&] {
            // The scene is written: held, and the way of the first file barred.
            if (held || read(p.scenes() / path(scene_name)) == was.at("Scenes/" + scene_name)) return;
            held.emplace(p.scenes() / path(scene_name), std::ios::binary);
            write(p.content() / "New", "a file here");
            ++n;
        });
        check(!project::apply_move(p, plan, error) && n == 1, "it fails: " + error);
        project::on_move_step({});
        check(fs::exists(p.library() / "move" / "journal.json5"), "the journal stays");
        held.reset();
        fs::remove(p.content() / "New");
        check(!project::apply_move(p, plan, error) && !error.empty(), "the one before is put back first");
        check(sources_now() == was, "as before both");
        check(project::apply_move(p, plan, error), "then it can be done: " + error);
        check(project::apply_move(p, project::plan_back(p, plan), error) && sources_now() == was, "back: " + error);
    }
#endif
    // Edited between the crash and the opening: that file is left, and named.
    {
        const auto plan = project::plan_move(p, moves[0].second, options());
        std::string error;
        const auto scene = p.scenes() / path(scene_name);
        const auto text = read(scene);
        for (int step = 1; read(scene) == text && step < 50; ++step) {
            (void)project::recover_move(p);
            check(killed_after(step, [&] { (void)project::apply_move(p, plan, error); }), "killed");
        }
        write(scene, read(scene) + "// mine\n");
        const auto mine = read(scene);
        const auto said = project::recover_move(p);
        check(said.find(scene_name) != std::string::npos, "named: " + said);
        check(read(scene) == mine && fs::exists(p.content() / "SHAPES" / path("Дом 1.s")), "the edit is kept");
    }
}

// Files moved by hand: only the references change.
void by_hand_checks(const fs::path& work) {
    const auto p = make_project(work / "by hand");
    fs::create_directories(p.content() / path("Новое"));
    fs::rename(p.content() / "SHAPES" / path("Дом 1.s"), p.content() / path("Новое/Дом 1.s"));
    fs::rename(p.content() / "Models" / "bench" / "bench.gltf", p.content() / path("Новое/скамья.gltf"));
    const auto was = picture_of(p.root);
    auto how = options();
    how.files_there = true;
    const auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "Новое/Дом 1.s"}, {"Models/bench/bench.gltf", "Новое/скамья.gltf"}}, how);
    check(plan.ok(), "planned: " + plan.error);
    expect(changed_of(plan), "Scatter/" + scatter_name + " 3\nScenes/" + scene_name + " 3\nНовое/скамья.gltf 2\n", "the references only");
    check(plan.left.size() == 1 && project::shown_name(plan.left[0].file) == "WORLD/w-006085+014945.w", "the .w is listed");
    std::string error;
    check(project::apply_move(p, plan, error), "done: " + error);
    expect_leads(p, {{"Scenes/" + scene_name + "|Новое/Дом 1.s", "Новое/Дом 1.s"},
                     {"Scenes/" + scene_name + "|Новое\\скамья.gltf", "Новое/скамья.gltf"},
                     {"Новое/скамья.gltf|../Models/bench/bench.bin", "Models/bench/bench.bin"},
                     {"Новое/скамья.gltf|../Models/Дуб.png", "Models/Дуб.png"}});
    const auto back = project::plan_back(p, plan);
    check(back.ok() && project::apply_move(p, back, error), "back: " + back.error + error);
    expect_same(was, p.root, "the references taken back, the files where the hand put them");
    check(!project::plan_move(p, {{"SHAPES/Дом 1.s", "Новое/нет.s"}}, how).ok(), "no file at the new place: refused");
}

std::string moved_of(const project::BuildReport& report) {
    std::string out;
    for (const auto& m : report.moved) {
        out += m.from + " >";
        for (const auto& to : m.to) out += " " + to;
        out += "\n";
    }
    return out;
}

// A file moved in Explorer: the build knows it by its bytes and says so;
// nothing changes till it is agreed to.
void outside_checks(const fs::path& work) {
    const auto p = make_project(work / "outside");
    project::BuildOptions build{.output = work / "outside-built", .jobs = 2, .version = "test"};
    auto report = project::build_project(p, build);
    check(report.error.empty() && report.moved.empty(), "nothing moved at first: " + report.error + moved_of(report));

    // Moved and renamed: known. A new file with other bytes: not taken for it.
    fs::create_directories(p.content() / path("Новые дома"));
    fs::rename(p.content() / "SHAPES" / path("Дом 1.s"), p.content() / path("Новые дома/Дом №1.s"));
    write(p.content() / "SHAPES" / "other.s", shape("other.ace"));
    const auto was = picture_of(p.content());
    report = project::build_project(p, build);
    expect(moved_of(report), "SHAPES/Дом 1.s > Новые дома/Дом №1.s\n", "found by its bytes");
    expect_same(was, p.content(), "the build changes no source");
    project::ScanOptions scan;
    scan.in_game = options().in_game;
    auto all = project::References::scan(p, scan);
    auto lost = project::lost_files(*all, {"SHAPES/Дом 1.s", "TEXTURES/never was.ace"});
    check(lost.size() == 1 && lost[0].file == "SHAPES/Дом 1.s" && lost[0].references == 4 && lost[0].left == 1,
          "who still names it: " + (lost.empty() ? std::string("none") : std::to_string(lost[0].references) + " " + std::to_string(lost[0].left)));
    // Said again by the next builds, a partial one, one into another folder.
    build.only = {{project::Root::content, "SHAPES/other.s"}};
    check(moved_of(project::build_project(p, build)) == moved_of(report), "a partial build says it too");
    build.only.clear();
    auto elsewhere = build;
    elsewhere.output = work / "outside-built-2";
    check(moved_of(project::build_project(p, elsewhere)) == moved_of(report), "another output folder: known all the same");

    // Two of the same bytes: both named, neither chosen.
    fs::copy_file(p.content() / path("Новые дома/Дом №1.s"), p.content() / path("Новые дома/Копия.s"));
    report = project::build_project(p, build);
    check(report.moved.size() == 1 && report.moved[0].to == std::vector<std::string>{"Новые дома/Дом №1.s", "Новые дома/Копия.s"}, "two the same: " + moved_of(report));

    // Agreed to: the references led there; then nobody names the old one.
    auto how = options();
    how.files_there = true;
    std::string error;
    const auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "Новые дома/Копия.s"}}, how);
    check(plan.ok() && project::apply_move(p, plan, error), "agreed to: " + plan.error + error);
    expect_leads(p, {{"Scenes/" + scene_name + "|Новые дома/Копия.s", "Новые дома/Копия.s"}});
    all = project::References::scan(p, scan);
    lost = project::lost_files(*all, {"SHAPES/Дом 1.s"});
    check(lost.size() == 1 && lost[0].references == 0 && lost[0].left == 1, "the .w's alone is left");

    // Back where it was: the old name no more said. The other one gone now:
    // not to the copy that lay beside it.
    fs::rename(p.content() / path("Новые дома/Дом №1.s"), p.content() / "SHAPES" / path("Дом 1.s"));
    report = project::build_project(p, build);
    expect(moved_of(report), "Новые дома/Дом №1.s > SHAPES/Дом 1.s\n", "it went back: the other way round");
    check(project::forget_gone(p, {"Новые дома/Дом №1.s"}), "forgotten");
    expect(moved_of(project::build_project(p, build)), "", "not said again");

    // A copy that was there all along is not where a deleted file went.
    const auto q = make_project(work / "copies");
    write(q.content() / "TEXTURES" / "copy.png", "png normal");
    build.output = work / "copies-built";
    (void)project::build_project(q, build);
    fs::remove(q.content() / "TEXTURES" / "wall_n.png");
    expect(moved_of(project::build_project(q, build)), "", "a copy there before");
    // The same of one made after the first build.
    write(q.content() / "Models" / "bench" / "later.bin", "bin!");
    (void)project::build_project(q, build);
    fs::rename(q.content() / "Models" / "bench" / "bench.bin", work / "bench.bin");
    expect(moved_of(project::build_project(q, build)), "", "a copy made later, there before");
    fs::rename(work / "bench.bin", q.content() / "Models" / "bench" / "bench.bin");
    // Copies of the same bytes made one: both old names lead there.
    fs::remove(q.content() / "TEXTURES" / "copy.png");
    write(q.content() / "TEXTURES" / "one.png", "png normal");
    report = project::build_project(q, build);
    expect(moved_of(report), "TEXTURES/copy.png > TEXTURES/one.png\nTEXTURES/wall_n.png > TEXTURES/one.png\n", "two gone, one new");
    const auto both = project::plan_move(q, {{"TEXTURES/copy.png", "TEXTURES/one.png"}, {"TEXTURES/wall_n.png", "TEXTURES/one.png"}}, how);
    check(both.ok() && project::apply_move(q, both, error), "both led there: " + both.error + error);
    expect_leads(q, {{"TEXTURES/wall.material.json5|one.png", "TEXTURES/one.png"}});
}

// 1. Content's own folders Scenes, Terrain and Scatter and its file project.json5 are
// Content's: a move of them leaves the project's own alone, and is taken back.
void own_folders_checks(const fs::path& work) {
    const auto p = make_project(work / "own folders");
    std::string error;
    const auto c = p.content();
    // The same names as the project's own have.
    write(c / "Scenes" / path(scene_name), "{ a look-alike }");
    write(c / "Scenes" / "route.scene.json5", "{ another }");
    write(c / "Scenes" / path("флаг.s"), shape("wall.ace"));
    write(c / "Terrain" / "0_0.terrain.json5", "a file of Content");
    write(c / "Scatter" / scatter_name, "a file of Content");
    write(c / "project.json5", "{ not: \"the project\" }");
    write(p.terrain() / "0_0.terrain.json5", "{ format: \"openrts.terrain\", layers: [ { material: \"Scenes/флаг.s\", tiling: 4 } ] }\n");
    check(project::write_route_scene(p, error), "its route scene: " + error);
    const auto text = read(p.scenes() / path(scene_name)), planted = read(p.scatter() / scatter_name);
    scene::Scene s;
    s.create("flag").add<scene::Model>().file.path = "Scenes/флаг.s";
    write(p.scenes() / "tiles" / "two.scene.json5", scene::save_scene(s));
    const auto was = picture_of(p.root);
    const auto own = [&](const std::string& when) { // the project's own files are there, their references aside
        check(read(p.scenes() / path(scene_name)) == text && fs::exists(p.scenes() / "route.scene.json5") && fs::exists(p.root / "project.json5")
                  && project::load_project(p.root, error) && fs::exists(p.terrain() / "0_0.terrain.json5") && read(p.scatter() / scatter_name) == planted,
              when + ": the project's own files: " + error);
    };
    const std::vector<std::tuple<std::string, std::string, std::string, std::string>> moves{
        {"Scenes", "Old", "Scenes/route.scene.json5 > Old/route.scene.json5\nScenes/" + scene_name + " > Old/" + scene_name + "\nScenes/флаг.s > Old/флаг.s\n",
         "Scenes/tiles/two.scene.json5 1\nTerrain/0_0.terrain.json5 1\n"},
        {"Terrain", "Ground", "Terrain/0_0.terrain.json5 > Ground/0_0.terrain.json5\n", ""},
        {"Scatter", "Forests", "Scatter/" + scatter_name + " > Forests/" + scatter_name + "\n", ""},
        {"project.json5", "notes.json5", "project.json5 > notes.json5\n", ""},
        {"Scenes/флаг.s", "SHAPES/флаг.s", "Scenes/флаг.s > SHAPES/флаг.s\n", "Scenes/tiles/two.scene.json5 1\nTerrain/0_0.terrain.json5 1\n"}};
    for (const auto& [from, to, files, changes] : moves) {
        const auto plan = project::plan_move(p, {{from, to}}, options());
        check(plan.ok(), from + ": planned: " + plan.error);
        expect(files_of(plan), files, from + ": what goes");
        expect(changed_of(plan), changes, from + ": what is rewritten");
        check(project::apply_move(p, plan, error), from + ": moved: " + error);
        own(from + " moved");
        check(fs::exists(c / path(to)) && !fs::exists(c / path(from)), from + ": Content's went");
        const auto moved = picture_of(p.root);
        const auto back = project::plan_back(p, plan);
        check(back.ok() && project::apply_move(p, back, error), from + ": back: " + back.error + error);
        expect_same(was, p.root, from + " taken back");
        const auto again = project::plan_back(p, back);
        check(again.ok() && project::apply_move(p, again, error), from + ": again: " + again.error + error);
        expect_same(moved, p.root, from + " done again");
        check(project::apply_move(p, project::plan_back(p, again), error), from + ": back once more: " + error);
        expect_same(was, p.root, from + " taken back once more");
        // Killed in the middle: the journal knows whose they are.
        struct Killed {};
        for (int step = 1; step < 20; ++step) {
            int n = 0;
            project::on_move_step([&] {
                if (++n == step) throw Killed{};
            });
            bool killed = false;
            try {
                (void)project::apply_move(p, plan, error);
            } catch (const Killed&) {
                killed = true;
            }
            project::on_move_step({});
            (void)project::recover_move(p);
            own(from + " killed after step " + std::to_string(step));
            if (fs::exists(c / path(plan.files.front().to))) { // an empty folder of it may stay
                const bool undone = project::apply_move(p, project::plan_back(p, plan), error);
                check(undone, from + ": back: " + error);
            }
            if (!killed) break;
        }
        fs::remove_all(c / path("Old")); // an empty folder of a killed one may stay
        fs::remove_all(c / path("Ground"));
        expect_same(was, p.root, from + " killed and put back");
    }
    // Into them no new name: they would be taken for the project's own.
    check(!project::plan_move(p, {{"SHAPES/Дом 1.s", "Scenes/x.s"}}, options()).ok(), "no new name in Content/Scenes");

    // Moved in Explorer: the build tells them apart too.
    project::BuildOptions build{.output = work / "own-folders-built", .jobs = 2, .version = "test"};
    (void)project::build_project(p, build);
    fs::rename(c / "Scenes" / path("флаг.s"), c / "SHAPES" / path("флаг.s"));
    fs::rename(p.scenes() / "tiles" / "two.scene.json5", p.scenes() / "tiles" / "three.scene.json5"); // a scene is no file to be led to
    const auto report = project::build_project(p, build);
    expect(moved_of(report), "Scenes/флаг.s > SHAPES/флаг.s\n", "Content's own Scenes, moved outside");
    auto how = options();
    how.files_there = true;
    const auto by_hand = picture_of(p.root);
    const auto fix = project::plan_move(p, {{"Scenes/флаг.s", "SHAPES/флаг.s"}}, how);
    expect(changed_of(fix), "Scenes/tiles/three.scene.json5 1\nTerrain/0_0.terrain.json5 1\n", "led there");
    check(fix.ok() && project::apply_move(p, fix, error), "led there: " + fix.error + error);
    own("led there");
    check(project::apply_move(p, project::plan_back(p, fix), error), "and back: " + error);
    expect_same(by_hand, p.root, "the lead taken back");
    check(project::forget_gone(p, {"Scenes/флаг.s"}) && moved_of(project::build_project(p, build)).empty(), "forgotten by its name");
}

// A folder made a link to another place (a junction needs no rights on
// Windows), taken away before anything is deleted.
struct Link {
    fs::path at;
    Link(const fs::path& where, const fs::path& to) : at(where) {
        fs::create_directories(at.parent_path());
        fs::create_directories(to);
#ifdef _WIN32
        auto text = L"cmd /c mklink /J \"" + fs::path(at).make_preferred().wstring() + L"\" \"" + fs::path(to).make_preferred().wstring() + L"\" >nul";
        check(_wsystem(text.c_str()) == 0, "a junction made: " + utf8(at));
#else
        fs::create_directory_symlink(to, at);
#endif
    }
    void drop() {
        std::error_code ec;
        if (!at.empty()) fs::remove(at, ec); // the link itself
        at.clear();
    }
    ~Link() { drop(); }
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;
};

// 2. Nothing goes out of the project through a link.
void link_checks(const fs::path& work) {
    const auto p = make_project(work / "links");
    const auto outside = work / "links outside";
    write(outside / "theirs.png", "not the project's");
    const auto theirs = picture_of(outside);
    std::string error;
    const auto refused = [&](const std::vector<project::FileMove>& moves, const std::string& link, const std::string& what) {
        const auto was = picture_of(p.root);
        const auto plan = project::plan_move(p, moves, options());
        check(!plan.ok() && plan.error.find(link) != std::string::npos, what + ": refused, the link named: " + plan.error);
        check(!project::apply_move(p, plan, error), what + ": not done");
        expect_same(was, p.root, what);
        expect_same(theirs, outside, what + ": the other place");
    };
    {
        Link link(p.content() / "Shared", outside);
        refused({{"TEXTURES/wall_n.png", "Shared/wall_n.png"}}, "Shared", "into a link");
        refused({{"TEXTURES/wall_n.png", "Shared/New/wall_n.png"}}, "Shared", "into a folder behind a link");
        refused({{"Models", "Shared/Models"}}, "Shared", "a folder into a link");
        refused({{"Shared", "Other"}}, "Shared is a link", "a link itself");
        check(!project::plan_move(p, {{"Shared/theirs.png", "TEXTURES/theirs.png"}}, options()).ok(), "out of a link");
        // Nobody looked behind it: said.
        const auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "SHAPES/x.s"}}, options());
        check(plan.ok() && plan.unread.size() == 1 && plan.unread[0].starts_with("Shared:"), "a link's references are not known: said");
    }
    {
        Link link(p.content() / "Models" / "Shared", outside);
        refused({{"Models", "Other"}}, "Models/Shared", "a folder with a link in it");
        const auto plan = project::plan_move(p, {{"Models/bench/bench.gltf", "Models/seat.gltf"}}, options());
        check(plan.ok(), "a file beside a link goes: " + plan.error);
    }
    // Made a link after the change was shown.
    const auto plan = project::plan_move(p, {{"TEXTURES/wall_n.png", "New/wall_n.png"}}, options());
    check(plan.ok(), "planned: " + plan.error);
    {
        Link link(p.content() / "New", outside);
        const auto was = picture_of(p.root);
        check(!project::apply_move(p, plan, error) && error.find("New") != std::string::npos, "a link made meanwhile: refused: " + error);
        expect_same(was, p.root, "a link made meanwhile");
        expect_same(theirs, outside, "a link made meanwhile: the other place");
    }
    // Killed, and then its folder made a link: nothing is taken from behind it.
    {
        struct Killed {};
        int n = 0;
        project::on_move_step([&] {
            if (++n == 2) throw Killed{}; // the material written, the image gone
        });
        try {
            (void)project::apply_move(p, plan, error);
        } catch (const Killed&) {
        }
        project::on_move_step({});
        check(fs::exists(p.content() / "New" / "wall_n.png"), "killed with the image gone");
        fs::rename(p.content() / "New", p.content() / "New kept");
        write(outside / "wall_n.png", "theirs of this name");
        {
            Link link(p.content() / "New", outside);
            const auto said = project::recover_move(p);
            check(said.find("New/wall_n.png") != std::string::npos, "not put back through a link, said: " + said);
            check(read(outside / "wall_n.png") == "theirs of this name", "the other place's file stays");
        }
        fs::remove(outside / "wall_n.png");
        fs::rename(p.content() / "New kept", p.content() / "New");
        check(!project::recover_move(p).empty() && fs::exists(p.content() / "TEXTURES" / "wall_n.png"), "put back when the link is gone");
        fs::remove(p.content() / "New");
    }
    // The whole Content elsewhere by the person's own link: as any project.
    {
        fs::rename(p.content(), work / "links content");
        Link link(p.content(), work / "links content");
        const auto was = picture_of(work / "links content");
        const auto there = project::plan_move(p, {{"SHAPES/Дом 1.s", "New/house.s"}}, options());
        check(there.ok() && project::apply_move(p, there, error), "Content itself a link: " + there.error + error);
        check(project::apply_move(p, project::plan_back(p, there), error), "and back: " + error);
        expect_same(was, work / "links content", "Content itself a link");
    }
}

#ifdef _WIN32
// 3. A folder Windows does not open by its path: nothing is moved half.
void unread_checks(const fs::path& work) {
    const auto p = make_project(work / "deep");
    // Made by the long names' own prefix, as another program would.
    const auto longer = [](const fs::path& at) { return fs::path(L"\\\\?\\" + fs::absolute(at).make_preferred().wstring()); };
    const auto deep = p.content() / "Models" / std::string(120, 'a') / std::string(120, 'b');
    check(CreateDirectoryW(longer(deep.parent_path()).c_str(), nullptr) && CreateDirectoryW(longer(deep).c_str(), nullptr), "a deep folder made");
    for (const char* name : {"one.png", "two.png"}) std::ofstream(longer(deep / name), std::ios::binary) << name;
    check(fs::exists(longer(deep / "one.png")), "its files too");
    std::string error;
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{{"Models", "Other"}, {"SHAPES/Дом 1.s", "SHAPES/x.s"}}) {
        const auto plan = project::plan_move(p, {{from, to}}, options());
        check(!plan.ok() && plan.error.find(std::string(120, 'b')) != std::string::npos, from + ": refused, the folder named: " + plan.error);
        check(!project::apply_move(p, plan, error), from + ": not done");
    }
    check(fs::exists(p.content() / "Models" / "bench" / "bench.gltf") && !fs::exists(p.content() / "Other") && fs::exists(longer(deep / "two.png")), "every file where it was");
    std::error_code ec;
    fs::remove_all(longer(deep.parent_path()), ec);
    check(project::plan_move(p, {{"Models", "Other"}}, options()).ok(), "without it the move is planned");
}
#endif

// A file that is there and does not open is nobody's to forget: nothing is
// planned, taken back or ended without it.
#ifdef _WIN32
struct Hold { // another program has the file for itself
    HANDLE handle;
    explicit Hold(const fs::path& file) : handle(CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {
        check(handle != INVALID_HANDLE_VALUE, "held: " + utf8(file));
    }
    ~Hold() { let_go(); }
    void let_go() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
};

void held_checks(const fs::path& work) {
    const auto p = make_project(work / "held");
    const auto file = p.scenes() / path(scene_name);
    const std::vector<project::FileMove> move{{"SHAPES/Дом 1.s", "New/house.s"}};
    std::string error;
    const auto was = picture_of(p.root);
    {
        const Hold hold(file);
        const auto plan = project::plan_move(p, move, options());
        check(!plan.ok() && plan.error.find(scene_name) != std::string::npos, "a scene held: not planned, named: " + plan.error);
    }
    { // for a moment: waited for
        Hold hold(file);
        std::jthread later([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            hold.let_go();
        });
        const auto plan = project::plan_move(p, move, options());
        check(plan.ok() && plan.changes.size() == 2, "held for a moment: planned: " + plan.error);
    }
    const auto plan = project::plan_move(p, move, options());
    { // the texts of the move before, looked into for a moment
        write(p.library() / "move" / "texts", "of the move before");
        Hold hold(p.library() / "move" / "texts");
        std::jthread later([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            hold.let_go();
        });
        check(plan.ok() && project::apply_move(p, plan, error), "moved: " + error);
    }
    const auto moved = picture_of(p.root);
    {
        const Hold hold(file);
        const auto back = project::plan_back(p, plan);
        check(!back.ok() && back.error.find(scene_name) != std::string::npos, "taken back with the scene held: refused, named: " + back.error);
        const bool undone = project::apply_move(p, back, error);
        check(!undone, "and not done");
    }
    expect_same(moved, p.root, "not taken back by half");
    check(project::apply_move(p, project::plan_back(p, plan), error), "taken back: " + error);
    expect_same(was, p.root, "taken back");
    // Killed after each step; the scene, or its copy in the journal, held when the project is opened.
    struct Killed {};
    for (const bool copy : {false, true})
        for (int step = 1; step < 12; ++step) {
            int n = 0;
            project::on_move_step([&] {
                if (++n == step) throw Killed{};
            });
            bool killed = false;
            try {
                (void)project::apply_move(p, plan, error);
            } catch (const Killed&) {
                killed = true;
            }
            project::on_move_step({});
            if (!killed || fs::exists(p.library() / "move" / "done")) { // over before it
                (void)project::recover_move(p);
                const bool undone = project::apply_move(p, project::plan_back(p, plan), error);
                check(undone, "back: " + error);
                break;
            }
            const auto where = std::string(copy ? "the copy" : "the scene") + " held, killed after step " + std::to_string(step);
            {
                const Hold hold(copy ? p.library() / "move" / "texts" : file);
                const auto told = project::recover_move(p);
                check(told.find(scene_name) != std::string::npos && fs::exists(p.library() / "move" / "journal.json5"), where + ": the journal waits, the scene named: " + told);
            }
            check(!project::recover_move(p).empty() && !fs::exists(p.library() / "move"), where + ": put back when it is let go");
            fs::remove(p.content() / "New");
            expect_same(was, p.root, where);
        }
}

// A name that is no text (half a letter): the file is told of, nothing falls.
void broken_name_checks(const fs::path& work) {
    const auto p = make_project(work / "broken name");
    const auto file = p.content() / "SHAPES" / (std::wstring(L"dam") + wchar_t{0xD83D} + L".s");
    std::ofstream(file, std::ios::binary) << "x";
    check(fs::exists(file), "a file of such a name");
    const auto references = project::References::scan(p, {});
    check(references && references->unread().size() == 1 && references->unread()[0].path.starts_with("SHAPES/dam") && !references->unread()[0].folder
              && references->content().has("SHAPES/Дом 1.s"),
          "read, that file named: " + (references && !references->unread().empty() ? references->unread()[0].path : std::string("no")));
    const auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "New/house.s"}}, options());
    check(!plan.ok() && plan.error.find("SHAPES/dam") != std::string::npos, "not planned, the file named: " + plan.error);
    const auto report = project::build_project(p, {.output = work / "broken-built", .jobs = 2, .version = "test"});
    const auto state = std::find_if(report.sources.begin(), report.sources.end(), [](const auto& s) { return s.source.path.starts_with("SHAPES/dam"); });
    check(report.error.empty() && state != report.sources.end() && state->state == project::SourceState::State::failed && !state->message.empty(), "the build names it: " + report.error);
    check(fs::exists(work / "broken-built" / "TEXTURES" / "wall.material.json5"), "and builds the others");
    fs::remove(file);
    check(project::plan_move(p, {{"SHAPES/Дом 1.s", "New/house.s"}}, options()).ok(), "without it the move is planned");
}
#endif

// A material dresses a model's parts by their images: a match follows the
// image's name in a glTF, and stays with a .s, which keeps the old one.
void match_checks(const fs::path& work) {
    const auto p = make_project(work / "match");
    const auto c = p.content();
    write(c / "Models" / "house" / "house.gltf",
          "{\"asset\":{\"version\":\"2.0\"},\"images\":[{\"uri\":\"../../TEXTURES/wall_n.png\"},{\"uri\":\"roof.png\"},{\"uri\":\"old/roof.png\"}]}");
    write(c / "Models" / "house" / "roof.png", "roof");
    write(c / "Models" / "house" / "old" / "roof.png", "old roof");
    write(c / "Models" / "house" / "house.gltf.material.json5",
          "{ format: \"openrts-shape-material/1\", primitives: [ { match: { image: 'Wall_N.png' }, roughness: 0.3 },\n"
          "  { match: { image: \"roof.png\" }, roughness: 0.4 }, { match: { image: \"house.gltf.image2.png\" }, roughness: 0.5 } ] }\n");
    std::string error;
    auto references = project::References::scan(p, {});
    const auto uses = references->used_by("TEXTURES/wall_n.png");
    check(std::any_of(uses.begin(), uses.end(), [](const auto& u) { return u.reference->what == "primitives[0].match.image"; }), "the match is one of its uses");
    const auto needs = references->needs({project::Root::content, "Models/house/house.gltf.material.json5"});
    check(needs.size() == 2, "an image the model carries itself is nothing lost: " + std::to_string(needs.size()));
    const auto was = picture_of(p.root);
    const std::string in = "Models/house/house.gltf.material.json5";
    const auto step = [&](const std::string& from, const std::string& to, const std::string& match, const std::size_t left) {
        const auto plan = project::plan_move(p, {{from, to}}, options());
        check(plan.ok() && project::apply_move(p, plan, error), from + ": moved: " + plan.error + error);
        const auto text = read(c / path(in));
        check(text.find(match) != std::string::npos, from + ": the match: " + text);
        const auto told = std::count_if(plan.left.begin(), plan.left.end(), [&](const auto& l) { return l.file.path == in; });
        check(static_cast<std::size_t>(told) == left, from + ": told: " + std::to_string(told));
        check(read(c / "SHAPES" / path("Дом 1.s.material.json5")).find("image: \"wall.ace\"") != std::string::npos, from + ": the .s keeps its name, so does its material");
        check(project::apply_move(p, project::plan_back(p, plan), error), from + ": back: " + error);
        expect_same(was, p.root, from + ": taken back");
    };
    step("TEXTURES/wall_n.png", "New/стена.png", "image: 'стена.png'", 0);
    step("TEXTURES/wall_n.png", "New/wall_n.png", "image: 'Wall_N.png'", 0); // the folder does not count
    step("Models/house/roof.png", "Models/house/top.png", "image: \"roof.png\"", 1); // of two of this name one: told
    step("TEXTURES/wall.ace", "TEXTURES/brick.ace", "image: 'Wall_N.png'", 0);
}

// Another case alone, of a file and of a folder: so it is on the disk too.
void case_checks(const fs::path& work) {
    const auto p = make_project(work / "case");
    const auto c = p.content();
    write(c / "Models" / "bench" / "deep" / "x.png", "x");
    std::string error;
    const auto was = picture_of(p.root);
    for (const auto& [from, to, file] : std::vector<std::tuple<std::string, std::string, std::string>>{
             {"Models", "models", "models/bench/bench.gltf"}, {"Models/bench", "MODELS/Bench", "Models/Bench/bench.gltf"}, {"TEXTURES/wall_n.png", "textures/Wall_N.png", "TEXTURES/Wall_N.png"}}) {
        const auto plan = project::plan_move(p, {{from, to}}, options());
        check(plan.ok() && project::apply_move(p, plan, error), from + " to " + to + ": " + plan.error + error);
        const auto now = picture_of(p.root);
        check(now.contains("Content/" + file), to + ": so on the disk");
        check(plan.changes.empty() || to != "models", to + ": the references lead there as they are");
        check(project::apply_move(p, project::plan_back(p, plan), error), to + ": back: " + error);
        expect_same(was, p.root, to + ": taken back");
        struct Killed {};
        for (int step = 1; step < 30; ++step) {
            int n = 0;
            project::on_move_step([&] {
                if (++n == step) throw Killed{};
            });
            bool killed = false;
            try {
                (void)project::apply_move(p, plan, error);
            } catch (const Killed&) {
                killed = true;
            }
            project::on_move_step({});
            (void)project::recover_move(p);
            if (picture_of(p.root).contains("Content/" + file)) {
                const bool undone = project::apply_move(p, project::plan_back(p, plan), error);
                check(undone, to + ": back: " + error);
            }
            expect_same(was, p.root, to + ": killed after step " + std::to_string(step));
            if (!killed) break;
        }
    }
    const auto same = project::plan_move(p, {{"TEXTURES/wall_n.png", "textures/wall_n.png"}}, options());
    check(!same.ok(), "a folder of other files keeps its name: it is there already");
}

// A file with more names than are shown: all go back, in a changed file too.
void many_names_checks(const fs::path& work) {
    const auto p = make_project(work / "many names");
    scene::Scene s;
    for (int i = 0; i < 150; ++i) {
        const auto name = "many/n" + std::to_string(i) + ".s";
        write(p.content() / path(name), "shape");
        s.create("n" + std::to_string(i)).add<scene::Model>().file.path = name;
    }
    const auto file = p.scenes() / "tiles" / "many.scene.json5";
    write(file, scene::save_scene(s));
    const auto text = read(file);
    std::string error;
    const auto plan = project::plan_move(p, {{"many", "Other"}}, options());
    check(plan.ok() && project::apply_move(p, plan, error), "moved: " + plan.error + error);
    check(read(file).find("many/") == std::string::npos, "all of them there");
    write(file, read(file) + "// changed since\n");
    check(project::apply_move(p, project::plan_back(p, plan), error), "back: " + error);
    check(read(file) == text + "// changed since\n", "all of them back");
}

// What is joined by the names alone: a season's variant takes its own
// material and settings; a file that lies at the new place, and one that
// comes beside another's, are told of. A name of another kind is refused.
void by_name_checks(const fs::path& work) {
    const auto p = make_project(work / "by name");
    const auto c = p.content();
    write(c / "TEXTURES" / "SNOW" / "wall.material.json5", "{ format: \"openrts-material/1\" }");
    write(c / "TEXTURES" / "SNOW" / "wall.ace.import.json5", "{ max_size: 512 }");
    write(c / "TEXTURES" / "brick.png", "png brick");
    write(c / "SHAPES" / "kiosk.s.openrts", "Comment ( another's )\n");
    write(c / "SHAPES" / "kiosk.sd", "another's");
    write(c / "Track" / "r50.trackpiece.json5", "{ format: \"openrts.trackpiece\", version: 1, piece: { name: \"r50\", model: \"pole.s\" } }");
    write(c / "Track" / "notes.json5", "{}");
    const auto was = picture_of(p.root);
    std::string error;
    const auto warned = [](const project::MovePlan& plan, const std::string& file, const std::string& of) {
        return std::count(plan.warnings.begin(), plan.warnings.end(), file + " will belong to " + of + " by its name");
    };
    // The variant's, back too.
    auto plan = project::plan_move(p, {{"TEXTURES/wall.ace", "TEXTURES/brick.ace"}}, options());
    expect(files_of(plan),
           "TEXTURES/SNOW/wall.ace > TEXTURES/SNOW/brick.ace\n"
           "TEXTURES/SNOW/wall.ace.import.json5 > TEXTURES/SNOW/brick.ace.import.json5\n"
           "TEXTURES/SNOW/wall.material.json5 > TEXTURES/SNOW/brick.material.json5\n"
           "TEXTURES/wall.ace > TEXTURES/brick.ace\n"
           "TEXTURES/wall.material.json5 > TEXTURES/brick.material.json5\n",
           "a variant's own go with it");
    check(plan.warnings.size() == 1 && warned(plan, "TEXTURES/brick.material.json5", "TEXTURES/brick.png") == 1, "another image gets its material: said");
    check(project::apply_move(p, plan, error) && project::apply_move(p, project::plan_back(p, plan), error), "there and back: " + error);
    expect_same(was, p.root, "a variant's own");
    // What waits at the new name.
    plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "Models/kiosk.s"}}, options());
    check(plan.ok() && plan.warnings.empty(), "none there: nothing said: " + std::to_string(plan.warnings.size()));
    fs::remove(c / "SHAPES" / path("Дом 1.sd"));
    plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "SHAPES/kiosk.s"}}, options());
    check(plan.ok() && plan.warnings.size() == 2 && warned(plan, "SHAPES/kiosk.s.openrts", "SHAPES/kiosk.s") == 1 && warned(plan, "SHAPES/kiosk.sd", "SHAPES/kiosk.s") == 1,
          "another's lamps and description there: said: " + plan.error + std::to_string(plan.warnings.size()));
    // Two extensions of openRTS's own texts.
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{{"Track/r50.trackpiece.json5", "Track/r65.json5"},
                                                                                   {"Track/r50.trackpiece.json5", "Track/r65.scene.json5"},
                                                                                   {"Track/notes.json5", "Track/notes.material.json5"}}) {
        plan = project::plan_move(p, {{from, to}}, options());
        check(!plan.ok() && plan.error.find(from.find("r50") != std::string::npos ? "stays .trackpiece.json5" : "stays .json5") != std::string::npos, from + " > " + to + ": refused: " + plan.error);
    }
    plan = project::plan_move(p, {{"Track/r50.trackpiece.json5", "Track/r65.new.TRACKPIECE.json5"}}, options());
    check(plan.ok(), "the same kind goes: " + plan.error);
}

// The warning about the game's file names how many files lose it.
void shadow_checks(const fs::path& work) {
    const auto p = make_project(work / "shadow");
    for (const auto* name : {"b", "c"}) {
        scene::Scene s;
        s.create("1").add<scene::Model>().file.path = "pole.s";
        s.create("2").add<scene::Model>().file.path = "POLE.s";
        write(p.scenes() / "tiles" / (std::string(name) + ".scene.json5"), scene::save_scene(s));
    }
    const auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "SHAPES/pole.s"}}, options());
    const auto wanted = "Scenes/tiles/b.scene.json5 and 3 more will show the project's SHAPES/pole.s instead of the game's GLOBAL/SHAPES/pole.s";
    std::string said;
    for (const auto& w : plan.warnings) said += w + "\n";
    check(plan.ok() && std::count(plan.warnings.begin(), plan.warnings.end(), wanted) == 1 && plan.warnings.size() == 1, "all of them counted: " + plan.error + said);
}

// The texts of a move done, on the disk: nothing of them in memory, the way
// back to the letter all the same; the disk refusing, by the places alone.
void texts_checks(const fs::path& work) {
    const auto p = make_project(work / "texts");
    const auto material = p.content() / "TEXTURES" / "wall.material.json5";
    write(material, "{ format: \"openrts-material/1\", normal: 'wall\\u005Fn.png' } // \xD0\x94, \"not the same way written\""); // an escape: only the text gives it back
    const auto was = picture_of(p.root);
    std::string error;
    const auto plan = project::plan_move(p, {{"TEXTURES/wall_n.png", "Models/n.png"}, {"SHAPES/Дом 1.s", "Models/x.s"}}, options());
    const auto left_in = [&] {
        std::size_t n = 0;
        for (const auto& entry : fs::directory_iterator(p.library())) n += utf8(entry.path().filename()).starts_with("undo-") ? 1U : 0U;
        return n;
    };
    check(plan.ok() && plan.changes.size() == 3 && project::apply_move(p, plan, error), "moved: " + plan.error + error);
    const auto moved = picture_of(p.root);
    {
        auto done = plan;
        project::MoveTexts texts;
        check(texts.take(p, done), "on the disk");
        check(std::all_of(done.changes.begin(), done.changes.end(), [](const auto& c) { return c.before.empty() && c.after.empty(); }), "none in memory");
#ifdef _WIN32
        check(left_in() == 1, "one file of them"); // elsewhere it has no name
#endif
        texts.give(done);
        for (std::size_t i = 0; i < done.changes.size(); ++i)
            check(done.changes[i].before == plan.changes[i].before && done.changes[i].after == plan.changes[i].after && done.changes[i].exact, "the same texts again");
        check(project::apply_move(p, project::plan_back(p, done), error), "back: " + error);
        expect_same(was, p.root, "back with the texts of the disk");
        // Taken anew: the first ones let go.
        auto other = plan;
        check(texts.take(p, other) && left_in() <= 1, "one file at a time");
        // The project opened by another program meanwhile, which clears what a
        // fall of the power left: these are read all the same.
        write(p.library() / "undo-1-1.tmp", "left by a fall");
        check(project::recover_move(p).empty() && left_in() == 0, "those left are cleared");
        texts.give(other);
        check(other.changes[0].before == plan.changes[0].before && other.changes.back().after == plan.changes.back().after && other.changes[0].exact, "the ones in use are read");
    }
    check(left_in() == 0, "the file goes with them");
    // The disk refuses: the names go back, one of them written another way.
    check(project::apply_move(p, plan, error), "moved again: " + error);
    expect_same(moved, p.root, "moved again");
    fs::rename(p.library(), work / "library aside");
    write(p.library(), "a file, not a folder");
    auto done = plan;
    project::MoveTexts texts;
    check(!texts.take(p, done) && done.changes[0].before.empty() && !done.changes[0].exact, "refused");
    fs::remove(p.library());
    fs::rename(work / "library aside", p.library());
    texts.give(done);
    const auto back = project::plan_back(p, done);
    check(back.ok() && back.left.empty() && project::apply_move(p, back, error), "back by the places: " + back.error + error);
    auto wanted = was;
    wanted["Content/TEXTURES/wall.material.json5"] = "{ format: \"openrts-material/1\", normal: 'wall_n.png' } // \xD0\x94, \"not the same way written\"";
    expect_same(wanted, p.root, "back by the places");
}

// 6. Another program writes a file while the move goes on: never overwritten.
void meanwhile_checks(const fs::path& work) {
    const auto p = make_project(work / "meanwhile");
    std::string error;
    scene::Scene two;
    two.create("house").add<scene::Model>().file.path = "Дом 1.s";
    write(p.scenes() / "tiles" / "two.scene.json5", scene::save_scene(two));
    const auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "New/house.s"}}, options());
    check(plan.ok() && plan.changes.size() == 3, "three files to rewrite: " + changed_of(plan));
    if (plan.changes.size() != 3) return;
    const auto file_of = [&](const std::size_t i) { return project::source_file(p, plan.changes[i].file); };
    auto was = picture_of(p.root);
    // The second one, once the first is written.
    std::string theirs;
    project::on_move_step([&] {
        if (!theirs.empty()) return;
        theirs = read(file_of(1)) + "// of another program\n";
        write(file_of(1), theirs);
    });
    check(!project::apply_move(p, plan, error) && error.find(project::shown_name(plan.changes[1].file)) != std::string::npos, "refused, the file named: " + error);
    project::on_move_step({});
    check(read(file_of(1)) == theirs, "its bytes stay");
    write(file_of(1), was.at(utf8(file_of(1).lexically_relative(p.root))));
    expect_same(was, p.root, "the rest is put back");
    check(!fs::exists(p.library() / "move"), "no journal left");
    // The first one, written by the move already; then the move fails.
    theirs.clear();
    project::on_move_step([&] {
        if (!theirs.empty()) return;
        theirs = read(file_of(0)) + "// of another program\n";
        write(file_of(0), theirs);
        write(p.content() / "New", "a file here");
    });
    check(!project::apply_move(p, plan, error) && error.find(project::shown_name(plan.changes[0].file)) != std::string::npos, "it fails and names the file left: " + error);
    project::on_move_step({});
    check(read(file_of(0)) == theirs, "its bytes stay when the move is put back");
    fs::remove(p.content() / "New");
    write(file_of(0), was.at(utf8(file_of(0).lexically_relative(p.root))));
    expect_same(was, p.root, "the rest is put back again");

    // Two names exchanged in a file read before, its size and time as they
    // were: each object keeps its own.
    const auto file = p.scenes() / "tiles" / "two.scene.json5";
    const auto write_two = [&](const std::string& first, const std::string& second) {
        const auto when = fs::exists(file) ? fs::last_write_time(file) : fs::file_time_type();
        write(file, "{ format: \"openrts.scene\", version: 1, objects: [\n  { id: 1, components: [ { type: \"Model\", file: \"" + first + "\" } ] },\n  { id: 2, components: [ { type: \"Model\", file: \"" + second
                        + "\" } ] },\n] }\n");
        fs::last_write_time(file, when);
    };
    write_two("Дом 1.s", "Дом 2.s");
    project::ScanOptions scan;
    scan.in_game = options().in_game;
    const auto before = project::References::scan(p, scan);
    write_two("Дом 2.s", "Дом 1.s");
    auto how = options();
    how.known = before.get();
    const auto late = project::plan_move(p, {{"SHAPES/Дом 1.s", "SHAPES/house.s"}}, how);
    check(late.ok() && project::apply_move(p, late, error), "read anew: " + late.error + error);
    const auto text = read(file);
    check(text.find("id: 1, components: [ { type: \"Model\", file: \"Дом 2.s\"") != std::string::npos && text.find("id: 2, components: [ { type: \"Model\", file: \"house.s\"") != std::string::npos,
          "the names of now, each its own: " + text);
}

// 7. The names Windows keeps are those and no others; the way back to a
// former name is judged by nobody.
void names_checks(const fs::path& work) {
    const auto p = make_project(work / "kept names");
    std::string error;
    for (const char* name : {"SHAPES/con1.s", "SHAPES/aux2.s", "SHAPES/prn9.s", "SHAPES/nul1.s", "SHAPES/com.s", "SHAPES/lpt.s", "SHAPES/com0.s", "SHAPES/com10.s", "SHAPES/console.s"})
        check(project::plan_move(p, {{"SHAPES/Дом 1.s", name}}, options()).ok(), std::string(name) + ": a name like any other: " + project::plan_move(p, {{"SHAPES/Дом 1.s", name}}, options()).error);
    for (const char* former : {"con1.png", " old.png"}) {
        write(p.content() / "TEXTURES" / former, "as it came");
        write(p.content() / "TEXTURES" / "x.material.json5", "{ format: \"openrts-material/1\", normal: \"" + std::string(former) + "\" }");
        const auto was = picture_of(p.root);
        const auto plan = project::plan_move(p, {{std::string("TEXTURES/") + former, "TEXTURES/new name.png"}}, options());
        check(plan.ok() && project::apply_move(p, plan, error), std::string(former) + ": renamed: " + plan.error + error);
        const auto back = project::plan_back(p, plan);
        check(back.ok() && project::apply_move(p, back, error), std::string(former) + ": its name back: " + back.error + error);
        expect_same(was, p.root, std::string(former) + " taken back");
        fs::remove(p.content() / "TEXTURES" / former);
    }
    // Moved by hand: the name is there, the references are led to it.
    fs::rename(p.content() / "TEXTURES" / "wall_n.png", p.content() / "TEXTURES" / " wall_n.png");
    auto how = options();
    how.files_there = true;
    const auto fix = project::plan_move(p, {{"TEXTURES/wall_n.png", "TEXTURES/ wall_n.png"}}, how);
    check(fix.ok() && project::apply_move(p, fix, error), "led to a name put by hand: " + fix.error + error);
    expect_leads(p, {{"TEXTURES/wall.material.json5| wall_n.png", "TEXTURES/ wall_n.png"}});
}

// 8. The old and the new name both in the references already: the project's
// own file, the game's, one that is lost. Taken back is what the move did.
void both_names_checks(const fs::path& work) {
    const auto p = make_project(work / "both names");
    std::string error;
    const auto c = p.content();
    write(c / "SHAPES" / "house.s", shape("wall.ace"));
    write(c / "TEXTURES" / "old.ace", "digits");
    write(c / "ground.material.json5", "{ format: \"openrts-material/1\" }");
    scene::Scene s;
    const auto model = [&](const std::string& name, const std::string& file) { s.create(name).add<scene::Model>().file.path = file; };
    model("own", "house.s"), model("the game's", "pole.s"), model("own again", "HOUSE.s"), model("the game's again", "POLE.S"), model("lost", "nowhere.s");
    s.create("post").add<assets::MstsSpeedPost>().digit_texture = "old.ace";
    s.create("post of a lost one").add<assets::MstsSpeedPost>().digit_texture = "new.ace";
    s.create("wood").add<assets::Forest>().tree_texture = "old.ace";
    write(p.scenes() / "tiles" / "both.scene.json5", "// мои заметки: house.s, pole.s\n" + scene::save_scene(s));
    scene::Scene t;
    auto& chainage = t.create("km").add<track::TrackChainage>();
    chainage.post_model = "house.s", chainage.picket_model = "pole.s", chainage.digit_texture = "new.ace", chainage.picket_digit_texture = "old.ace";
    t.create("limit").add<track::TrackSpeedPost>().digit_texture = "old.ace";
    write(p.scenes() / "track.scene.json5", scene::save_scene(t));
    write(p.terrain() / "0_0.terrain.json5", "{ format: \"openrts.terrain\", layers: [ { material: \"ground.material.json5\" }, { material: \"meadow.material.json5\" }, { material: \"ground.material.json5\" } ],\n"
                                             "  patches: { per_side: 1, shaders: [ { name: \"x\", textures: [\"old.ace\", \"new.ace\"] } ], list: [] } }\n");
    write(c / "TERRTEX" / "old.ace", "ground");
    // The last of its models planted nowhere.
    write(p.scatter() / "1_0.scatter.json5", "{ format: \"openrts-scatter\", version: 1, tile: [1, 0], models: [ \"pole.s\", \"house.s\", \"nowhere.s\", \"HOUSE.s\", \"house.s\" ],\n"
                                             "  instances: [ [1,0,1,0,0,0], [2,1,2,0,0,0], [3,2,3,0,0,0], [4,3,4,0,0,0], [5,1,5,0,0,0] ] }\n");
    const auto was = picture_of(p.root);
    const std::vector<std::tuple<std::string, std::string, std::string>> moves{
        {"SHAPES/house.s", "SHAPES/pole.s", "Scatter/1_0.scatter.json5 3\nScenes/tiles/both.scene.json5 2\nScenes/track.scene.json5 1\n"},
        {"SHAPES/house.s", "SHAPES/nowhere.s", "Scatter/1_0.scatter.json5 3\nScenes/tiles/both.scene.json5 2\nScenes/track.scene.json5 1\n"},
        {"TEXTURES/old.ace", "TEXTURES/new.ace", "Scenes/tiles/both.scene.json5 2\nScenes/track.scene.json5 2\n"},
        {"TERRTEX/old.ace", "TERRTEX/new.ace", "Terrain/0_0.terrain.json5 1\n"},
        {"ground.material.json5", "meadow.material.json5", "Terrain/0_0.terrain.json5 2\n"}};
    for (const auto& [from, to, changes] : moves) {
        const auto plan = project::plan_move(p, {{from, to}}, options());
        check(plan.ok(), from + ": planned: " + plan.error);
        expect(changed_of(plan), changes, from + " to " + to + ": what is rewritten");
        check(project::apply_move(p, plan, error), from + ": moved: " + error);
        const auto moved = picture_of(p.root);
        auto back = project::plan_back(p, plan);
        check(back.ok() && project::apply_move(p, back, error), from + ": back: " + back.error + error);
        expect_same(was, p.root, from + " to " + to + " taken back");
        auto again = project::plan_back(p, back);
        check(again.ok() && project::apply_move(p, again, error), from + ": again: " + again.error + error);
        expect_same(moved, p.root, from + " to " + to + " done again");
        // Every file saved since with an edit of its own: the same names, the edits kept.
        const auto edited = [](std::map<std::string, std::string> all, const std::string& note) {
            for (auto& [name, bytes] : all)
                if (name.ends_with(".scene.json5") || name.ends_with(".terrain.json5") || name.ends_with(".scatter.json5")) bytes += note;
            return all;
        };
        const auto put = [&](const std::map<std::string, std::string>& all) {
            for (const auto& [name, bytes] : all)
                if (bytes != "(folder)" && !name.starts_with("Library") && read(p.root / path(name)) != bytes) write(p.root / path(name), bytes);
        };
        put(edited(moved, "// saved since\n"));
        back = project::plan_back(p, again);
        check(back.ok() && back.left.empty() && project::apply_move(p, back, error), from + ": back after an edit: " + back.error + error);
        expect_same(edited(was, "// saved since\n"), p.root, from + " to " + to + " taken back after an edit");
        put(edited(edited(was, "// saved since\n"), "// and again\n"));
        again = project::plan_back(p, back);
        check(again.ok() && again.left.empty() && project::apply_move(p, again, error), from + ": again after an edit: " + again.error + error);
        expect_same(edited(edited(moved, "// saved since\n"), "// and again\n"), p.root, from + " to " + to + " done again after an edit");
        check(project::apply_move(p, project::plan_back(p, again), error), from + ": back at last: " + error);
        put(was);
        expect_same(was, p.root, from + " to " + to + " at last");
    }
    // Objects added and taken away since: only the move's own go back.
    const auto plan = project::plan_move(p, {{"SHAPES/house.s", "SHAPES/pole.s"}}, options());
    check(project::apply_move(p, plan, error), "moved: " + error);
    const auto file = p.scenes() / "tiles" / "both.scene.json5";
    const auto loaded = scene::load_scene(read(file), assets::world_registry());
    check(loaded.ok(), "the scene reads: " + loaded.error);
    if (loaded.ok()) {
        for (auto* o : loaded.scene->ordered())
            if (o->name == "own again") {
                loaded.scene->destroy(*o);
                break;
            }
        loaded.scene->create("added").add<scene::Model>().file.path = "pole.s";
        write(file, scene::save_scene(*loaded.scene));
    }
    const auto back = project::plan_back(p, plan);
    check(back.ok() && project::apply_move(p, back, error), "back: " + back.error + error);
    const auto now = scene::load_scene(read(file), assets::world_registry());
    std::map<std::string, std::string> names;
    if (now.ok())
        for (const auto* o : now.scene->ordered())
            if (const auto* m = o->get<scene::Model>()) names[o->name] = m->file.path;
    check(names == std::map<std::string, std::string>{{"own", "house.s"}, {"the game's", "pole.s"}, {"the game's again", "POLE.S"}, {"lost", "nowhere.s"}, {"added", "pole.s"}},
          "the move's own name alone: " + names["own"] + " " + names["the game's"] + " " + names["added"]);
}

// Which references of a file saved since are the move's.
void places_checks() {
    using project::LookIn;
    const auto layers = [](const std::vector<std::string>& names) {
        std::vector<project::Reference> out;
        for (std::size_t i = 0; i < names.size(); ++i) out.push_back({.text = names[i], .look = LookIn::content, .what = "layers[" + std::to_string(i) + "]"});
        return out;
    };
    const auto texts = [](const project::NamesBack& back) {
        std::string out;
        for (const auto& t : back.texts) out += t ? *t + " " : "- ";
        return out + std::to_string(back.count) + " " + std::to_string(back.left.size());
    };
    const auto before = layers({"a", "b", "c"});
    const auto places = project::name_places(before, {"b", std::nullopt, std::nullopt});
    check(places.size() == 2 && places[0].was == "a" && places[0].now == "b" && places[1].was == "b" && places[1].now == "b", "one changed, one that had the name");
    check(texts(project::names_back(layers({"b", "b", "c"}), places)) == "a - - 1 0", "at its place: " + texts(project::names_back(layers({"b", "b", "c"}), places)));
    // A layer put before them, or one taken away: nobody knows which it is.
    check(texts(project::names_back(layers({"x", "b", "b"}), places)) == "- - - 0 2", "not guessed: " + texts(project::names_back(layers({"x", "b", "b"}), places)));
    check(texts(project::names_back(layers({"b", "c"}), places)) == "- - 0 1", "one left of the two: not guessed: " + texts(project::names_back(layers({"b", "c"}), places)));
    // Two of the move's with a name of their own each.
    const auto two = project::name_places(before, {"d", "d", std::nullopt});
    check(texts(project::names_back(layers({"d", "d", "c"}), two)) == "a b - 2 0" && texts(project::names_back(layers({"x", "d", "d"}), two)) == "- - - 0 2",
          "each its own while they are at their places: " + texts(project::names_back(layers({"x", "d", "d"}), two)));
    // The name was the move's alone: found in its new place.
    const auto alone = project::name_places(layers({"a", "c"}), {"b", std::nullopt});
    check(texts(project::names_back(layers({"x", "b", "c"}), alone)) == "- a - 1 0", "in another place of the list: " + texts(project::names_back(layers({"x", "b", "c"}), alone)));
    check(texts(project::names_back(layers({"x", "b", "b"}), alone)) == "- - - 0 2", "one more of the name since: left: " + texts(project::names_back(layers({"x", "b", "b"}), alone)));
    check(texts(project::names_back(layers({"x", "c"}), alone)) == "- - 0 0", "changed by hand since: stays");
}

fs::path own_program; // this test's

int run_again(const std::string& what, const fs::path& project) {
#ifdef _WIN32
    const auto text = L"\"\"" + own_program.wstring() + L"\" " + fs::path(what).wstring() + L" \"" + project.wstring() + L"\"\"";
    return _wsystem(text.c_str());
#else
    const auto status = std::system(("\"" + own_program.string() + "\" " + what + " \"" + project.string() + "\"").c_str());
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

// Another program with the project: opens it (0: it left the move alone,
// 1: it put something back, 2: there was nothing), or is killed in a move.
int as_another_program(const std::string& what, const fs::path& folder) {
    std::string error;
    const auto p = project::load_project(folder, error);
    if (!p) return 9;
    if (what == "--open") {
        const auto said = project::recover_move(*p);
        if (said.empty()) return 2;
        return said.find("another editor") != std::string::npos ? 0 : 1;
    }
    int n = 0;
    project::on_move_step([&] {
        if (++n == 2) std::_Exit(7);
    });
    (void)project::apply_move(*p, project::plan_move(*p, {{"SHAPES/Дом 1.s", "New/house.s"}}, options()), error);
    return 8;
}

// 10. A move under way is its program's; one of a dead program is put back.
void two_programs_checks(const fs::path& work) {
    const auto p = make_project(work / "two programs");
    std::string error;
    const auto plan = project::plan_move(p, {{"SHAPES/Дом 1.s", "New/house.s"}}, options());
    const auto was = picture_of(p.root);
    int steps = 0, opened = 0;
    bool alone = true, second = false;
    project::on_move_step([&] {
        ++steps;
        const auto now = picture_of(p.root);
        if (steps == 2) {
            opened = run_again("--open", p.root);
            // One in the same program too, and it does not begin a move of its own.
            alone = !project::recover_move(p).empty();
            std::string why;
            second = project::apply_move(p, plan, why) || why.empty();
        }
        alone = alone && picture_of(p.root) == now;
    });
    check(project::apply_move(p, plan, error), "the move goes on to its end: " + error);
    project::on_move_step({});
    check(steps > 2 && opened == 0, "another program leaves it alone: " + std::to_string(opened));
    check(alone && !second, "nothing is touched under it");
    check(!fs::exists(p.library() / "move"), "no journal left");
    check(project::apply_move(p, project::plan_back(p, plan), error), "back: " + error);
    expect_same(was, p.root, "after two programs");
    // Killed for good: its lock is nobody's, its move is put back.
    check(run_again("--die", p.root) == 7, "a program killed in a move");
    check(fs::exists(p.library() / "move" / "journal.json5"), "its journal is there");
    check(run_again("--open", p.root) == 1, "the next one puts it back");
    fs::remove(p.content() / "New");
    expect_same(was, p.root, "a dead program's move");
    // A lock's file left on the disk closes nothing.
    write(p.library() / "move.lock", "left by a fall of the power");
    check(project::apply_move(p, plan, error) && project::apply_move(p, project::plan_back(p, plan), error), "a lock's file left: " + error);
    expect_same(was, p.root, "a lock's file left");
}

} // namespace

int main(int argc, char** argv) {
    ui::set_ui_language(ui::UiLanguage::english);
    if (argc == 3) return as_another_program(argv[1], fs::path(argv[2]));
    own_program = fs::absolute(argv[0]);
    const auto work = tests::test_temp_folder("openrts-project-move");
    std::error_code ec;
    fs::remove_all(work, ec);
    move_checks(work);
    more_checks(work);
    model_checks(work);
    failure_checks(work);
    killed_checks(work);
    by_hand_checks(work);
    outside_checks(work);
    own_folders_checks(work);
    link_checks(work);
#ifdef _WIN32
    unread_checks(work);
    held_checks(work);
    broken_name_checks(work);
    case_checks(work);
#endif
    match_checks(work);
    many_names_checks(work);
    by_name_checks(work);
    shadow_checks(work);
    texts_checks(work);
    meanwhile_checks(work);
    names_checks(work);
    both_names_checks(work);
    places_checks();
    two_programs_checks(work);
    fs::remove_all(work, ec);
    if (failures == 0) std::cout << "project move: ok\n";
    return failures == 0 ? 0 : 1;
}
