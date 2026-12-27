// Models brought into the editor from elsewhere (docs/editor.md 2.3, "Models
// from the disk"): what a model is made of and how big it comes out, its
// unit and place guessed; what is copied where, put in and taken out again
// byte for byte; the window with its cards drawn without a graphics card,
// its question and its MCP tools; a .gltf copied with the files it names,
// never one from another disk or machine; what an importer says of a model
// in the interface's language, the MCP server's in English.

#include "asset_import.hpp"
#include "import_files.hpp"
#include "project_work.hpp"

#include <openrts/assets/model_import.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "model_files.hpp"
#include "test_temp.hpp"

namespace fs = std::filesystem;
using namespace openrts;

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
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// The names under a folder, in order.
std::string names(const fs::path& folder) {
    std::vector<std::string> list;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(folder, ec))
        if (entry.is_regular_file()) list.push_back(core::path_text(fs::relative(entry.path(), folder)));
    std::sort(list.begin(), list.end());
    std::string out;
    for (auto& name : list) {
        std::replace(name.begin(), name.end(), '\\', '/');
        out += (out.empty() ? "" : ", ") + name;
    }
    return out;
}

void dropped_checks(const fs::path& work) {
    const auto from = work / "from", to = work / "to";
    // As exporters write them, and as nobody should.
    write(from / "wall.gltf",
          R"({"asset":{"version":"2.0"},"buffers":[{"uri":"wall.bin","byteLength":4},{"uri":"%C4%E2%E5%F0%FC.bin","byteLength":4},{"uri":"//server/share/a.bin","byteLength":4},)"
          R"({"uri":"%5C%5Cserver%5Cshare%5Cb.bin","byteLength":4}],"images":[{"uri":"100%.png"},{"uri":"Metal_50%.png"},{"uri":"maps/a%20b.png"},{"uri":"../outside.png"},)"
          R"({"uri":"C:/work/c.png"},{"uri":"file:///C:/work/d.png"},{"uri":"con.png"},{"uri":"gone.png"},{"uri":"maps"},{"uri":"data:image/png;base64,AAAA"}]})");
    for (const char* name : {"wall.bin", "Дверь.bin", "100%.png", "Metal_50%.png", "maps/a b.png", "other.png"}) write(from / core::utf8_path(name), name);
    write(work / "outside.png", "outside");
    const auto ask_nothing = [](const fs::path&) {
        check(false, "nothing is taken yet");
        return editor::Clash::skip;
    };
    const auto result = editor::copy_dropped({from / "wall.gltf"}, to, ask_nothing);
    check(names(to) == "100%.png, Metal_50%.png, maps/a b.png, wall.bin, wall.gltf, Дверь.bin", "a .gltf with the files it names: " + names(to));
    check(result.copied.size() == 6 && result.errors.empty(), "copied: " + std::to_string(result.copied.size()) + (result.errors.empty() ? "" : " " + result.errors[0]));
    check(read(to / "maps" / "a b.png") == "maps/a b.png", "each with its own bytes");
    std::string missing;
    for (const auto& m : result.missing) missing += m + "\n";
    for (const char* name : {"wall.gltf: //server/share/a.bin\n", "wall.gltf: \\\\server\\share\\b.bin\n", "wall.gltf: ../outside.png\n", "wall.gltf: C:/work/c.png\n", "wall.gltf: file:///C:/work/d.png\n",
                             "wall.gltf: con.png\n", "wall.gltf: gone.png\n", "wall.gltf: maps\n"})
        check(missing.find(name) != std::string::npos, "said to be missing: " + std::string(name));
    check(result.missing.size() == 8, "and nothing more: " + missing);
    // Its name taken.
    const auto again = editor::copy_dropped({from / "wall.gltf"}, to, [](const fs::path& taken) { return taken.extension() == ".gltf" ? editor::Clash::keep_both : editor::Clash::skip; });
    check(again.copied.size() == 1 && fs::exists(to / "wall (2).gltf"), "both kept: " + names(to));
    // One that is no glTF is copied as it is.
    write(from / "words.gltf", "{\"images\":[{\"uri\":\"100%");
    check(editor::copy_dropped({from / "words.gltf"}, to, ask_nothing).copied.size() == 1, "a broken .gltf");
}

// A model an importer refuses: its words in the interface's language.
void words_checks(const fs::path& work) {
    editor::ProjectWork projects;
    projects.auto_build = false;
    projects.set_installation(work / "installation");
    std::string error;
    check(projects.create(work / "project", "Words", "Words", error), "a project: " + error);
    if (!projects.project()) return;
    write(projects.project()->content() / "Models" / "words.obj", "just words\n");
    projects.build();
    for (int i = 0; i < 3000 && projects.building(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    projects.update();
    ui::set_ui_language(ui::UiLanguage::russian);
    const auto russian = projects.source("Models/words.obj");
    const std::string english = assets::import_text(assets::ImportText::not_obj);
    check(russian.known && russian.state == project::SourceState::State::failed && russian.message == english, "a broken OBJ fails: " + russian.message);
    check(russian.words == ui::tr(assets::import_text(assets::ImportText::not_obj)) && russian.words != english, "in Russian: " + russian.words);
    ui::set_ui_language(ui::UiLanguage::english);
    check(projects.source("Models/words.obj").words == english, "in English");
    ui::set_ui_language(ui::UiLanguage::russian);
}

// ---- From the disk (import_files.hpp) ---------------------------------------

// Everything in a folder: the files' names and their bytes, the folders'
// names with none.
std::map<std::string, std::string> all_of(const fs::path& folder) {
    std::map<std::string, std::string> out;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(folder, ec))
        out[core::path_text(entry.path().lexically_relative(folder))] = entry.is_regular_file() ? read(entry.path()) : "(a folder)";
    return out;
}

// A box of six faces, `low` its lowest corner, in the file's units.
std::string box_obj(const std::array<double, 3>& low, const std::array<double, 3>& size, const std::string& head = {}) {
    std::ostringstream out;
    out << head;
    for (int i = 0; i < 8; ++i) out << "v " << low[0] + (i & 1 ? size[0] : 0.0) << " " << low[1] + (i & 2 ? size[1] : 0.0) << " " << low[2] + (i & 4 ? size[2] : 0.0) << "\n";
    out << "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n";
    out << "f 1/1 3/2 4/3 2/4\nf 5/1 6/2 8/3 7/4\nf 1/1 2/2 6/3 5/4\nf 3/1 7/2 8/3 4/4\nf 1/1 5/2 7/3 3/4\nf 2/1 4/2 8/3 6/4\n";
    return out.str();
}

bool near_to(const float a, const double b) { return std::abs(static_cast<double>(a) - b) < 1e-3 * (1.0 + std::abs(b)); }

std::string files_of(const editor::ImportGroup& group) {
    std::vector<std::string> list;
    for (const auto& file : group.files) list.push_back((file.text ? "+" : "") + file.to);
    std::sort(list.begin(), list.end());
    std::string out;
    for (const auto& name : list) out += (out.empty() ? "" : ", ") + name;
    return out;
}

void read_checks(const fs::path& work) {
    // In centimetres (nobody says so), aside from its origin.
    const auto file = work / u8"Ящик.obj";
    write(file, box_obj({1000.0, 0.0, 0.0}, {300.0, 420.0, 1200.0}));
    const auto model = editor::read_model(file, true);
    check(!model.failure && model.unit_guessed && near_to(model.unit, 0.01) && near_to(model.size[0], 3.0) && near_to(model.size[1], 4.2) && near_to(model.size[2], 12.0),
          "a box in centimetres: " + std::to_string(model.size[1]) + " m high");
    check(near_to(model.settings.unit, 0.01) && model.settings.on_ground && !model.own_settings && model.triangles == 12, "what was guessed is kept, it is put over its point");
    // Its picture, and the person beside it.
    std::size_t blue = 0, covered = 0;
    for (std::size_t i = 0; i + 3 < model.picture.size(); i += 4) {
        if (model.picture[i + 3] == 0) continue;
        ++covered;
        if (model.picture[i + 2] > model.picture[i] + 30) ++blue;
    }
    check(model.picture.size() == std::size_t{editor::model_picture_size} * editor::model_picture_size * 4 && covered > 4000 && blue > 100,
          "its picture with a person beside it: " + std::to_string(covered) + ", " + std::to_string(blue));
    check(editor::read_model(file, false).picture.empty(), "no picture when none is asked for");
    // One over its origin, on the ground: left as it is; one with it in its
    // middle: put on the ground.
    write(work / "over.obj", box_obj({-1.5, 0.0, -6.0}, {3.0, 4.2, 12.0}));
    const auto over = editor::read_model(work / "over.obj", false);
    check(!over.failure && near_to(over.unit, 1.0) && !over.settings.on_ground, "a box over its origin stays there");
    write(work / "middle.obj", box_obj({-1.0, -1.0, -1.0}, {2.0, 2.0, 2.0}));
    check(editor::read_model(work / "middle.obj", false).settings.on_ground, "its origin in its middle: put on the ground");
    write(work / "low.obj", box_obj({-1.0, -1.5, -1.0}, {2.0, 2.0, 2.0}));
    check(!editor::read_model(work / "low.obj", false).settings.on_ground, "a foundation in the ground is left there");
    // Its own settings before any guess.
    write(work / u8"Ящик.obj.import.json5", "{ unit: \"m\", two_sided: true }");
    const auto own = editor::read_model(file, false);
    check(own.own_settings && !own.unit_guessed && near_to(own.size[1], 420.0) && own.settings.two_sided && !own.settings.on_ground, "its .import.json5 is taken");
    const auto told = editor::read_model(file, false, project::ImportSettings{.unit = 0.001f});
    check(near_to(told.size[1], 0.42), "and settings given instead of it");
    // What is refused, and why.
    write(work / "words.obj", "just words\n");
    const auto words = editor::read_model(work / "words.obj", true);
    check(words.failure && words.failure->text == assets::ImportText::not_obj, "words are no model");
    ui::set_ui_language(ui::UiLanguage::russian);
    check(words.failure && editor::import_words(*words.failure) == ui::tr("not an OBJ file, or a damaged one") && editor::import_words(*words.failure) != words.failure->english(), "in Russian");
    const auto none = editor::read_model(work / "none.glb", false);
    check(none.failure && none.failure->text == assets::ImportText::unreadable, "no such file");
    // A glTF and an FBX, told in metres and centimetres.
    write(work / "part.glb", model_files::make_glb());
    write(work / "wagon.fbx", model_files::binary_fbx(model_files::make_fbx()));
    check(!editor::read_model(work / "part.glb", true).failure && !editor::read_model(work / "wagon.fbx", true).failure, "a GLB and an FBX read");
    check(!editor::read_model(work / "wagon.fbx", false).unit_guessed, "an FBX says its unit");
}

const char* wood = "newmtl wood\nKd 1 1 1\nmap_Kd %s\nnewmtl roof\nmap_Kd ../shared/roof.png\n";

// A wagon.obj with its .mtl, a texture in a folder of its own and one
// outside the model's folder.
void write_wagon(const fs::path& folder, const double high) {
    auto mtl = std::string(wood);
    mtl.replace(mtl.find("%s"), 2, "tex/wood.png");
    auto text = box_obj({-1.5, 0.0, -6.0}, {3.0, high, 12.0}, "mtllib wagon.mtl\nusemtl wood\n");
    text.insert(text.rfind("f 2/1"), "usemtl roof\n");
    write(folder / "wagon.obj", text);
    write(folder / "wagon.mtl", mtl);
    write(folder / "tex" / "wood.png", model_files::plain_png());
    write(folder / "tex" / "wood.material.json5", "{ format: \"openrts-material/1\", roughness: 0.7 }");
    write(folder.parent_path() / "shared" / "roof.png", model_files::plain_png());
}

void plan_checks(const fs::path& work) {
    using assets::ImportText;
    const auto from = work / "from" / "models";
    write_wagon(from, 4.2);
    write(from / "box.glb", model_files::make_glb());
    // Dropped together: what the wagon takes along is not copied twice.
    write(from / "sky.png", model_files::plain_png());
    editor::ImportProgress progress;
    const auto plan = editor::plan_import({from / "wagon.obj", from / "tex" / "wood.png", from / "box.glb", from / "sky.png"}, &progress);
    check(plan.groups.size() == 2 && progress.total == 2 && progress.done == 2, "two models: " + std::to_string(plan.groups.size()));
    if (plan.groups.size() != 2) return;
    const auto& wagon = plan.groups[0];
    check(wagon.folder == "wagon" && files_of(wagon) == "+wagon.obj.import.json5, tex/wood.material.json5, tex/wood.png, textures/roof.png, wagon.mtl, wagon.obj",
          "a wagon in a folder of its own, its roof's picture beside it: " + wagon.folder + ": " + files_of(wagon));
    check(wagon.models.size() == 1 && wagon.models[0].to == "wagon.obj" && !wagon.models[0].model.failure && wagon.models[0].left.empty(), "it reads");
    check(plan.groups[1].folder.empty() && files_of(plan.groups[1]) == "box.glb", "a file alone among the models: " + files_of(plan.groups[1]));
    check(plan.rest.size() == 1 && plan.rest.contains("textures") && plan.rest.at("textures") == std::vector<fs::path>{from / "sky.png"}, "a picture by itself goes to the textures");
    // Put there, it finds everything.
    const auto placed_at = work / "placed";
    for (const auto& file : wagon.files)
        if (file.text) write(placed_at / core::utf8_path(file.to), *file.text);
        else write(placed_at / core::utf8_path(file.to), read(file.from));
    const auto there = editor::read_model(placed_at / "wagon.obj", false);
    check(!there.failure && there.notes.empty() && there.files.size() == 3 && there.images == 2, "at its new place it finds all it is made of: " + std::to_string(there.files.size()));

    // Other programs' scenes, archives.
    write(from / "scene.blend", "BLENDER");
    write(from / "pack.zip", "PK");
    const auto refused = editor::plan_import({from / "scene.blend", from / "pack.zip"});
    check(refused.groups.size() == 2 && refused.groups[0].files.empty() && refused.groups[0].models[0].model.failure
              && *refused.groups[0].models[0].model.failure == assets::ImportMessage{ImportText::other_program, {".blend"}}
              && refused.groups[1].models[0].model.failure->text == ImportText::archive,
          "a .blend and a .zip: said what to do");

    // A folder whole: what it has, without what is not for the game.
    const auto kit = work / "from" / "kit";
    write(kit / "a.obj", box_obj({0.0, 0.0, 0.0}, {2.0, 1.0, 1.0}));
    write(kit / "parts" / "b.glb", model_files::make_glb());
    write(kit / "broken.fbx", "no");
    write(kit / "broken.fbx.import.json5", "{ unit: \"cm\" }");
    write(kit / "licence.txt", "CC0");
    write(kit / "old.blend", "BLENDER");
    write(kit / ".git" / "config.obj", "x");
    write(kit / "__MACOSX" / "._a.obj", "x");
    write(kit / "Thumbs.db", "x");
    const auto whole = editor::plan_import({kit});
    check(whole.groups.size() == 1 && whole.rest.empty(), "a folder is one group");
    if (whole.groups.size() == 1) {
        const auto& group = whole.groups[0];
        check(group.folder == "kit" && files_of(group) == "+a.obj.import.json5, a.obj, licence.txt, parts/b.glb", "its files: " + files_of(group));
        check(group.models.size() == 3 && group.models[1].to == "broken.fbx" && group.models[1].model.failure && group.models[2].to == "parts/b.glb", "its models, one of them broken");
        check(!group.models.empty() && group.models[0].left == std::vector<assets::ImportMessage>{{ImportText::files_left, {"old.blend"}}}, "and what is left out is said");
    }
    // Folders without a model of another program.
    write(work / "from" / "sky" / "a.png", "x");
    write(work / "from" / "sky" / "b.jpg", "x");
    write(work / "from" / "sky" / "readme.txt", "x");
    write(work / "from" / "msts" / "house.s", "SIMISA");
    write(work / "from" / "msts" / "house.ace", "x");
    write(work / "from" / "msts" / "wall.ace", "x");
    write(work / "from" / "sources" / "house.max", "x");
    fs::create_directories(work / "from" / "empty");
    const auto folders = editor::plan_import({work / "from" / "sky", work / "from" / "msts", work / "from" / "sources", work / "from" / "empty"});
    check(folders.rest.size() == 2 && folders.rest.contains("textures") && folders.rest.contains("models"), "a folder of pictures, one of MSTS's shapes: as they are");
    check(folders.groups.size() == 1 && folders.groups[0].models[0].model.failure->text == ImportText::other_program, "a folder of another program's scenes: refused");
    // Two of one name from two places.
    write(work / "from" / "other" / "box.glb", model_files::make_glb());
    const auto two = editor::plan_import({from / "box.glb", work / "from" / "other" / "box.glb"});
    check(two.groups.size() == 2 && two.groups[0].folder.empty() && two.groups[1].folder == "box", "two of one name: " + (two.groups.size() == 2 ? two.groups[1].folder : ""));
    // Stopped.
    progress.cancel = true;
    check(editor::plan_import({kit}, &progress).groups.empty(), "stopped: nothing");
}

void place_checks(const fs::path& work) {
    const auto content = work / "Content", models = content / "Models", keep = work / "Library" / "Undo" / "1";
    write(content / "Models" / "old.obj", "old");
    const auto from = work / "from" / "models";
    write_wagon(from, 4.2);
    auto plan = editor::plan_import({from / "wagon.obj"});
    check(plan.groups.size() == 1, "one model");
    if (plan.groups.size() != 1) return;
    auto& group = plan.groups[0];
    const auto files_in = [](const editor::ImportGroup& each) {
        auto out = each.files;
        for (auto& file : out)
            if (!each.folder.empty()) file.to = each.folder + "/" + file.to;
        return out;
    };
    const auto before = all_of(content);
    check(editor::taken_names(group, models).empty(), "no name taken yet");
    std::string error;
    editor::ImportProgress progress;
    auto placed = editor::put_files(files_in(group), models, keep, error, &progress);
    check(placed && placed->in && error.empty() && placed->files.size() == 6, "put in: " + error);
    if (!placed) return;
    check(progress.done == progress.total && progress.total > 0, "the bytes counted");
    const auto after = all_of(content);
    check(names(models) == "old.obj, wagon/tex/wood.material.json5, wagon/tex/wood.png, wagon/textures/roof.png, wagon/wagon.mtl, wagon/wagon.obj, wagon/wagon.obj.import.json5",
          "in their places: " + names(models));
    check(read(models / "wagon" / "wagon.obj") == read(from / "wagon.obj"), "the same bytes");
    for (int i = 0; i < 2; ++i) {
        check(editor::take_out(*placed, error) && !placed->in && all_of(content) == before, "taken out: as before, no folder left: " + error);
        check(editor::take_out(*placed, error) && all_of(content) == before, "taken out already: nothing to do");
        check(editor::put_back(*placed, error) && placed->in && all_of(content) == after, "put back: the same bytes: " + error);
        check(editor::put_back(*placed, error) && all_of(content) == after, "there already: nothing to do");
    }
    // The same again: nothing is taken, nothing copied.
    check(editor::taken_names(group, models).empty(), "the same bytes are no clash");
    const auto same = editor::put_files(files_in(group), models, work / "Library" / "Undo" / "2", error);
    check(same && same->files.empty() && all_of(content) == after, "nothing copied twice");
    // Changed since: its name is taken; replaced, and back.
    write_wagon(from, 5.0);
    auto next = editor::plan_import({from / "wagon.obj"});
    check(next.groups.size() == 1 && editor::taken_names(next.groups[0], models) == std::vector<std::string>{"wagon.obj"}, "one name taken, by another file");
    auto replaced = editor::put_files(files_in(next.groups[0]), models, work / "Library" / "Undo" / "3", error);
    check(replaced && replaced->files.size() == 1 && read(models / "wagon" / "wagon.obj") == read(from / "wagon.obj"), "replaced");
    check(replaced && editor::take_out(*replaced, error) && all_of(content) == after, "and the old one back");
    editor::renumber(next.groups[0], models);
    check(next.groups[0].folder == "wagon (2)", "beside the first: " + next.groups[0].folder);
    write(models / "box.glb", "another");
    write(from / "box.glb", model_files::make_glb());
    auto alone = editor::plan_import({from / "box.glb"});
    alone.groups[0].files.push_back({.to = "box.glb.import.json5", .text = "{}"});
    editor::renumber(alone.groups[0], models);
    check(files_of(alone.groups[0]) == "+box (2).glb.import.json5, box (2).glb" && alone.groups[0].models[0].to == "box (2).glb", "a file alone with its settings: " + files_of(alone.groups[0]));
    fs::remove(models / "box.glb");

    // Stopped, or a file that cannot be written: as before, with nothing left.
    editor::ImportProgress stopped;
    stopped.cancel = true;
    auto many = files_in(next.groups[0]);
    check(!editor::put_files(many, models, work / "Library" / "Undo" / "4", error, &stopped) && error.empty() && all_of(content) == after && !fs::exists(work / "Library" / "Undo" / "4"),
          "stopped: nothing is there");
    many.push_back({.from = from / "gone.png", .to = "wagon (2)/gone.png"});
    check(!editor::put_files(many, models, work / "Library" / "Undo" / "5", error) && !error.empty() && all_of(content) == after && !fs::exists(work / "Library" / "Undo" / "5"),
          "one of them does not read: none is there: " + error);
    error.clear();
    many.back() = {.from = from / "wagon.mtl", .to = "wagon"}; // a folder's name
    check(!editor::put_files(many, models, work / "Library" / "Undo" / "6", error) && !error.empty() && all_of(content) == after, "a folder of that name: none is there: " + error);
    // One open in another program: all stay, and it is said.
    error.clear();
    {
        std::ifstream open(models / "wagon" / "tex" / "wood.png", std::ios::binary);
        check(!editor::take_out(*placed, error) && !error.empty() && placed->in && all_of(content) == after, "one of them is open elsewhere: all as they were: " + error);
    }
    check(editor::take_out(*placed, error) && all_of(content) == before, "closed there: taken out");
}

void number_checks() {
    ui::set_ui_language(ui::UiLanguage::russian);
    std::string lengths;
    for (const float metres : {4.2f, 0.35f, 0.004f, 12.34f, 123.4f, 1500.0f, 0.0f, 25000000.0f, -1.0f}) lengths += editor::length_text(metres) + "; ";
    check(lengths == "4,2 м; 35 см; 4 мм; 12,3 м; 123 м; 1 500 м; 0 мм; 25 000 км; -; ", "lengths in Russian: " + lengths);
    check(editor::count_text(12400) == "12 400" && editor::count_text(999) == "999" && editor::count_text(1234567) == "1 234 567", "numbers in Russian");
    ui::set_ui_language(ui::UiLanguage::english);
    check(editor::length_text(4.2f) == "4.2 m" && editor::length_text(0.35f) == "35 cm" && editor::count_text(12400) == "12,400", "in English");
    ui::set_ui_language(ui::UiLanguage::russian);
}

// ---- The window, without a graphics card ------------------------------------

struct Screen {
    editor::ProjectWork work;
    editor::World world;
    editor::FrameState state;
    editor::Bridge bridge;
    editor::AssetImport import_window;
    std::map<std::string, ImTextureID> card; // the pictures put on it
    std::mutex mutex;
    std::vector<std::function<void()>> jobs; // MCP's, for the main thread
    ImVec2 size{1280.0f, 720.0f};
    std::string folder; // open in "Assets"

    Screen() {
        work.auto_build = false;
        bridge.picture = [this](const std::string& key, const std::uint32_t width, const std::uint32_t height, const std::vector<std::uint8_t>& rgba) {
            if (!rgba.empty() && !card.contains(key)) {
                check(rgba.size() == std::size_t{width} * height * 4, "a picture's pixels");
                card[key] = static_cast<ImTextureID>(card.size() + 100);
            }
            const auto it = card.find(key);
            return it == card.end() ? ImTextureID{} : it->second;
        };
    }
    void frame() {
        auto& io = ImGui::GetIO();
        io.DisplaySize = size;
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        std::vector<std::function<void()>> now;
        {
            const std::lock_guard lock(mutex);
            now.swap(jobs);
        }
        for (auto& job : now) job();
        work.update();
        import_window.update({.frame = &state, .bridge = &bridge, .work = &work, .world = &world, .assets_folder = folder});
        if (!folder.empty()) {
            ImGui::SetNextWindowPos({900.0f, 400.0f});
            ImGui::SetNextWindowSize({300.0f, 200.0f});
            ImGui::Begin("Assets###editor_assets");
            ImGui::End();
        }
        work.draw_dialogs();
        import_window.draw();
        ImGui::Render();
    }
    void frames(const int count) {
        for (int i = 0; i < count; ++i) {
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    // Till `done`, 20 s at most.
    bool until(const std::function<bool()>& done) {
        for (int i = 0; i < 10000; ++i) {
            if (done()) return true;
            frames(1);
        }
        return false;
    }
    // Everything brought in and its picture made.
    bool settle() {
        return until([&] { return !import_window.working() && !work.building(); });
    }
    std::string call(mcp::Endpoint& endpoint, const std::string& name, const std::string& arguments, bool& error) {
        mcp::HttpRequest request{.method = "POST", .target = "/mcp",
                                 .body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + name + R"(","arguments":)" + arguments + "}}"};
        request.headers.emplace_back("Content-Type", "application/json");
        request.headers.emplace_back("Authorization", "Bearer t");
        auto answer = std::async(std::launch::async, [&] { return endpoint.handle(request); });
        until([&] { return answer.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
        const auto response = answer.get();
        const auto parsed = core::json5::parse(response.body);
        const auto* result = parsed.ok() ? parsed.value->find("result") : nullptr;
        error = !result || (result->find("isError") && result->find("isError")->boolean);
        const auto* content = result ? result->find("content") : nullptr;
        const auto* text = content && content->is_array() && !content->items.empty() ? content->items[0].find("text") : nullptr;
        return text && text->is_string() ? text->string : response.body;
    }
};

std::string json_path(const fs::path& file) {
    auto text = core::path_text(file);
    std::replace(text.begin(), text.end(), '\\', '/');
    return "\"" + text + "\"";
}

void window_checks(const fs::path& work) {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    const auto from = work / "from" / "models";
    write_wagon(from, 4.2);
    write(from / "box.glb", model_files::make_glb());
    write(from / "words.obj", "just words\n");
    write(from / "scene.blend", "BLENDER");
    {
        Screen screen;
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        endpoint.set_post([&](std::function<void()> job) {
            const std::lock_guard lock(screen.mutex);
            screen.jobs.push_back(std::move(job));
        });
        screen.import_window.add_tools(endpoint);
        bool failed = false;
        screen.frames(2);
        // No project: said, nothing copied.
        screen.import_window.drop({from / "box.glb"});
        screen.frames(3);
        check(!screen.import_window.working() && !screen.work.log.empty(), "no project: said");
        (void)screen.call(endpoint, "asset_import", R"({"files":[)" + json_path(from / "box.glb") + "]}", failed);
        check(failed, "nor by MCP");

        std::string error;
        screen.work.set_installation(work / "installation");
        check(screen.work.create(work / "project", "Import", "Import_test", error), "a project: " + error);
        if (!screen.work.project()) return;
        const auto content = screen.work.project()->content();
        screen.frames(2);
        const auto before = all_of(content);

        // Dropped: read, copied, built, its card shown.
        screen.import_window.drop({from / "wagon.obj"});
        screen.frames(1);
        check(screen.import_window.working() && screen.import_window.window_open(), "it is worked on");
        check(screen.settle() && fs::is_regular_file(content / "Models" / "wagon" / "textures" / "roof.png"), "in the project: " + names(content));
        check(screen.import_window.take_imported() == "Models/wagon/wagon.obj" && screen.import_window.take_imported().empty(), "shown in Assets once");
        check(screen.until([&] { return screen.work.source("Models/wagon/wagon.obj").known; })
                  && screen.work.source("Models/wagon/wagon.obj").state == project::SourceState::State::built,
              "and built: " + screen.work.source("Models/wagon/wagon.obj").message);
        check(screen.until([&] { return !screen.card.empty(); }), "its picture is on the card");
        const auto after = all_of(content);
        check(screen.world.undo().size() == 1 && screen.world.undo().undo() && all_of(content) == before, "undone in one step: " + names(content));
        check(screen.until([&] { return !screen.import_window.window_open(); }), "its card goes with it");
        check(screen.world.undo().redo() && all_of(content) == after, "and done again");
        screen.settle();

        // Several, some of them no models; the window small and big.
        screen.import_window.drop({from / "box.glb", from / "words.obj", from / "scene.blend"});
        check(screen.settle() && fs::exists(content / "Models" / "box.glb") && !fs::exists(content / "Models" / "words.obj") && !fs::exists(content / "Models" / "scene.blend"),
              "only what reads is copied: " + names(content));
        for (const ImVec2 size : {ImVec2{1280.0f, 720.0f}, ImVec2{2560.0f, 1440.0f}, ImVec2{420.0f, 300.0f}, ImVec2{120.0f, 90.0f}}) {
            screen.size = size;
            screen.frames(20);
            const auto* window = ImGui::FindWindowByName("###editor_import");
            check(window && window->Pos.x >= 0.0f && window->Pos.y >= 0.0f && window->Pos.x + window->Size.x <= size.x + 1.0f && window->Pos.y + window->Size.y <= size.y + 1.0f,
                  "whole on a screen " + std::to_string(static_cast<int>(size.x)) + " wide");
        }
        screen.size = {1280.0f, 720.0f};
        screen.frames(3);

        // Over "Assets": into the folder open in it.
        screen.folder = "Models/wagon";
        write(from / "door.glb", model_files::make_glb());
        io.AddMousePosEvent(1000.0f, 500.0f);
        screen.frames(3);
        screen.import_window.drop({from / "door.glb"});
        check(screen.settle() && fs::exists(content / "Models" / "wagon" / "door.glb") && screen.import_window.take_imported() == "Models/wagon/door.glb", "into the folder open in Assets: " + names(content));
        io.AddMousePosEvent(-100.0f, -100.0f);
        screen.folder.clear();
        screen.frames(3);

        // Its name taken by another: one question, Replace the second button.
        write_wagon(from, 5.0);
        const auto now = all_of(content);
        screen.import_window.drop({from / "wagon.obj"});
        const auto* question = static_cast<const ImGuiWindow*>(nullptr);
        check(screen.until([&] {
            for (const auto* window : ImGui::GetCurrentContext()->Windows)
                if (window->WasActive && std::string(window->Name).find("###import_taken") != std::string::npos) question = window;
            return question != nullptr;
        }), "asked what to do");
        screen.frames(5);
        check(screen.import_window.working() && all_of(content) == now, "nothing is copied before the answer");
        if (question) {
            bool pressed = false;
            ImGuiID first = 0;
            for (float y = question->Pos.y + 20.0f; y < question->Pos.y + question->Size.y && !pressed; y += 4.0f)
                for (float x = question->Pos.x + 4.0f; x < question->Pos.x + question->Size.x && !pressed; x += 6.0f) {
                    io.AddMousePosEvent(x, y);
                    screen.frame();
                    if (ImGui::GetCurrentContext()->HoveredId == 0 || ImGui::GetCurrentContext()->HoveredWindow != question || y < question->Pos.y + question->TitleBarHeight + 2.0f) continue;
                    if (first == 0) first = ImGui::GetCurrentContext()->HoveredId;
                    if (ImGui::GetCurrentContext()->HoveredId == first) continue;
                    io.AddMouseButtonEvent(0, true);
                    screen.frames(2);
                    io.AddMouseButtonEvent(0, false);
                    screen.frames(2);
                    pressed = true;
                }
            check(pressed && screen.settle() && read(content / "Models" / "wagon" / "wagon.obj") == read(from / "wagon.obj"), "replaced");
            io.AddMousePosEvent(-100.0f, -100.0f);
            check(screen.world.undo().undo() && all_of(content) == now, "and undone");
        }

        // By MCP: a number added, the answer with its size.
        auto answer = screen.call(endpoint, "asset_import", R"({"files":[)" + json_path(from / "wagon.obj") + "]}", failed);
        check(!failed && answer.find("\"Models/wagon (2)/wagon.obj\"") != std::string::npos && answer.find("\"height\": 5") != std::string::npos, "asset_import: " + answer);
        check(screen.world.undo().undo_name().starts_with("MCP: "), "its step says whose it is");
        answer = screen.call(endpoint, "asset_import", R"({"files":[)" + json_path(from / "scene.blend") + "]}", failed);
        check(!failed && answer.find("glTF (.glb), FBX or OBJ") != std::string::npos, "a .blend: said in English: " + answer);
        (void)screen.call(endpoint, "asset_import", R"({"files":["C:/no/such.obj"]})", failed);
        check(failed, "no such file: refused");
        (void)screen.call(endpoint, "asset_import", R"({"files":[)" + json_path(from / "tex" / "wood.png") + "]}", failed);
        check(failed, "no model in them: refused");
        // Its unit put right: one step, the numbers after it.
        screen.settle();
        const auto steps = screen.world.undo().size();
        const auto was = all_of(content);
        answer = screen.call(endpoint, "asset_import_settings", R"({"model":"Models/wagon (2)/wagon.obj","unit":"cm","up":"z","on_ground":true})", failed);
        check(!failed && answer.find("\"unit\": \"cm\"") != std::string::npos && answer.find("\"up\": \"z\"") != std::string::npos && answer.find("\"unit_guessed\": false") != std::string::npos,
              "asset_import_settings: " + answer);
        check(screen.world.undo().size() == steps + 1, "one step");
        check(screen.settle() && screen.world.undo().undo() && all_of(content) == was, "undone: byte for byte");
        (void)screen.call(endpoint, "asset_import_settings", R"({"model":"Models/none.glb","unit":"cm"})", failed);
        check(failed, "no such model: refused");
        (void)screen.call(endpoint, "asset_import_settings", R"({"model":"Models/box.glb","unit":"parsec"})", failed);
        check(failed, "no such unit: refused");

        // One of the project's own dropped: its card, nothing copied.
        const auto own = all_of(content);
        screen.import_window.drop({content / "Models" / "box.glb"});
        check(screen.settle() && all_of(content) == own && screen.import_window.window_open(), "a model of the project itself: its card only");
        // Esc puts the card away, once.
        screen.frames(3);
        const bool closed = screen.import_window.escape();
        screen.frames(1);
        check(closed && !screen.import_window.window_open() && !screen.import_window.escape(), "Esc closes it");
        // The project closed in the middle of it.
        screen.import_window.drop({from / "wagon.obj"});
        screen.frames(2);
        screen.work.close();
        screen.frames(3);
        check(!screen.import_window.working() && !screen.import_window.window_open(), "the project closed: stopped");
    }
    ImGui::DestroyContext();
}

} // namespace

int main() {
    const auto work = tests::test_temp_folder("openrts-editor-import-test");
    fs::remove_all(work);
    dropped_checks(work / "dropped");
    words_checks(work / "words");
    read_checks(work / "read");
    plan_checks(work / "plan");
    place_checks(work / "place");
    number_checks();
    window_checks(work / "window");
    std::error_code ec;
    fs::remove_all(work, ec);
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "editor import checks passed\n";
    return 0;
}
