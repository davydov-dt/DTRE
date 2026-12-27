// The map editor's autosave (editor/src/autosave.hpp, docs/editor.md): edits
// of every kind copied beside the project's files; the project as a killed
// editor left it opened again, the copy put back and saved: byte for byte what
// the save would have been without the end. The other answers, the ordinary
// save and close, two editors, a damaged copy.

#include <openrts/assets/scatter.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/project/autosave.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "car_test_files.hpp"
#include "editor_host.hpp"
#include "test_temp.hpp"

using namespace openrts;
namespace fs = std::filesystem;
using tests::Editor;

namespace {

int failures = 0;
void check(const bool condition, const std::string& text) {
    if (condition) return;
    ++failures;
    std::cerr << "failed: " << text << '\n';
}

using Files = std::map<std::string, std::string>;
// The project's own files with their bytes (Library is not its own), the
// trash's folders without their time.
Files files_of(const fs::path& root) {
    Files out;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
        auto name = entry.path().lexically_relative(root).generic_string();
        if (!entry.is_regular_file() || name.starts_with("Library/")) continue;
        if (name.starts_with("Trash/") && name.size() > 26) name.replace(6, 20, "");
        std::ifstream in(entry.path(), std::ios::binary);
        auto& bytes = out[name] = {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (const auto at = bytes.find("removed:"); name.ends_with("trash.json5") && at != std::string::npos) bytes.erase(at, bytes.find('\n', at) - at);
    }
    return out;
}
std::string differ(const Files& a, const Files& b) {
    std::string out;
    for (const auto& [name, bytes] : a)
        if (const auto it = b.find(name); it == b.end()) out += " -" + name;
        else if (it->second != bytes) out += " !" + name;
    for (const auto& [name, _] : b)
        if (!a.contains(name)) out += " +" + name;
    return out;
}
std::size_t copies(const fs::path& root) {
    std::size_t n = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root / "Library" / "Autosave", ec)) n += entry.is_directory() ? 1 : 0;
    return n;
}

constexpr const char* question = "###autosave_question";

} // namespace

int main() {
    std::error_code ec;
    const auto scratch = tests::test_temp_folder("openrts_editor_autosave_test");
    fs::remove_all(scratch, ec);
    const auto game = scratch / "game", root = scratch / "first" / "Auto_a";
    fs::create_directories(game / "ROUTES_OPENRTS", ec);
    tests::write_loco(game / "TRAINS" / "TRAINSET" / "Loco");

    std::string error;
    {
        const auto made = project::create_project(root, "Auto_a", "Auto_a", error);
        check(made.has_value(), "a project: " + error);
        if (!made) return 1;
        tests::write(made->content() / "Auto_a.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Auto_a ) )\n");
        const auto built = project::build_project(*made, {.output = game / "ROUTES_OPENRTS" / "Auto_a", .jobs = 2, .version = "test"});
        check(built.ok(), "it builds: " + built.error);
    }

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    ui::look::install(1.0f);
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    // The Model window's edits: the viewer's part, played by the test.
    std::vector<editor::ModelEdit> models;
    // Till all that is not saved is in the copy, or nothing is left to do.
    const auto settled = [&](Editor& e) {
        const auto began = std::chrono::steady_clock::now();
        const auto gone = [&] { return std::chrono::steady_clock::now() - began; };
        // (It looks at what is not saved four times a second. The thread that
        // writes the copy gives way to every other: on a computer busy with a
        // build it waits long.)
        // Once in vain is enough: the test ends in minutes then too.
        static std::chrono::seconds longest{240};
        while (gone() < std::chrono::milliseconds(400) || (e.state().find("settled:true") == std::string::npos && gone() < longest)) {
            e.step();
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        if (gone() >= longest) {
            check(false, "the copy is made in time: " + e.state());
            longest = std::chrono::seconds{2};
        }
        e.step(3);
    };
    const auto open = [&](const fs::path& project, const double seconds) {
        auto e = std::make_unique<Editor>();
        e->check = check;
        e->vfs.mount_directory(game / "ROUTES_OPENRTS" / "Auto_a", {.mount_point = *core::VirtualPath::parse("ROUTES/Auto_a")});
        e->vfs.mount_directory(game / "TRAINS", {.mount_point = *core::VirtualPath::parse("TRAINS")});
        e->vfs.build_index();
        e->content = assets::RouteContent::open(e->vfs, *core::VirtualPath::parse("ROUTES/Auto_a"));
        e->port = tests::free_port();
        check(e->port != 0, "a free port");
        e->bridge.unsaved_model = [&] { return models.empty() ? std::string() : models.front().shape; };
        e->bridge.model_edits = [&] { return models; };
        e->bridge.put_model_back = [&](const editor::ModelEdit& edit) {
            models.push_back(edit);
            models.back().file = game / "MODS_OPENRTS" / "looks" / "a.material.json5";
            return true;
        };
        e->host = std::make_unique<editor::Host>(editor::Options{
            .layout_file = scratch / "layout.ini",
            .settings_file = scratch / "editor.json5",
            .version = "test",
            .mcp_port = e->port,
            .mcp_token = Editor::token,
            .installation = game,
            .project = project,
            .autosave_seconds = seconds,
        });
        e->host->set_bridge(e->bridge);
        e->settle();
        settled(*e); // another run's copy is looked for on a thread of its own
        return e;
    };
    // How many copies were made, the last one of what there is now.
    const auto copied = [&](Editor& e) {
        settled(e);
        const auto now = e.state();
        const auto at = now.find("copies:");
        return at == std::string::npos ? -1 : std::stoi(now.substr(at + 7));
    };
    // The project as the disk has it if the editor's process is killed now
    // (its lock goes with it).
    const auto killed = [&](const char* name, const fs::path& of) {
        const auto to = scratch / name / "Auto_a";
        fs::create_directories(to);
        for (const auto& entry : fs::recursive_directory_iterator(of)) {
            const auto target = to / entry.path().lexically_relative(of);
            if (entry.is_directory()) fs::create_directories(target);
            else if (entry.path().filename() != "lock") {
                fs::copy_file(entry.path(), target);
                fs::last_write_time(target, fs::last_write_time(entry.path()));
            }
        }
        return to;
    };

    Files base, saved;
    fs::path crash, crash2, crash3, crash4, crash5;
    {
        auto e = open(root, 0.0);
        check(Editor::dialog(question) == nullptr && copies(root) == 0, "nothing to put back: no question");
        const auto id_in = [&](const std::string& said) {
            const auto at = said.find("\\\"id\\\": ");
            check(at != std::string::npos, "an object: " + said.substr(0, 300));
            return at == std::string::npos ? std::string("0") : std::to_string(std::stoull(said.substr(at + 8)));
        };
        const auto object = [&](const char* name, const int x) {
            const auto said = e->call("object_create", std::string(R"({"name":")") + name + R"(","tile_x":0,"tile_z":0,"x":)" + std::to_string(x) + R"(,"y":0,"z":10})");
            return id_in(said);
        };
        // Saved first: what the edits start from.
        e->made("terrain_add_tiles", R"({"tiles":[{"tile_x":0,"tile_z":0},{"tile_x":1,"tile_z":0}],"height":5})");
        const auto going = object("Going", 1);
        (void)object("Kept", 2);
        const auto one = object("Hut", 20);
        const auto hut = id_in(e->call("prefab", R"({"action":"make","file":"Prefabs/hut.prefab.json5","keys":[{"tile_x":0,"tile_z":0,"id":)" + one + "}]}"));
        e->made("scatter_stroke", R"({"points":[{"tile_x":0,"tile_z":0,"x":300,"z":300}],"models":[{"model":"SHAPES/oak.s","share":1}],"radius":30,"density":2,"seed":3})");
        e->made("objects_history", R"({"action":"save"})");
        e->settle();
        (void)copied(*e);
        check(copies(root) == 0, "saved: no copy");
        base = files_of(root);
        check(base.contains("Terrain/1_0.terrain.json5") && base.contains("Scatter/0_0.scatter.json5"), "the base is saved:" + differ({}, base));

        // Edits of every kind.
        (void)object("Кириллица \\\" и кавычки", 25);
        e->made("objects_edit", R"({"action":"delete","keys":[{"tile_x":0,"tile_z":0,"id":)" + going + "}]}");
        // (In a prefab: it is a scene of its own.)
        e->made("prefab", R"({"action":"open","keys":[{"tile_x":0,"tile_z":0,"id":)" + hut + "}]}");
        e->made("object_create", R"({"name":"In the prefab","tile_x":0,"tile_z":0,"x":21,"y":0,"z":12})");
        e->made("prefab", R"({"action":"close"})");
        e->made("track_draw", R"({"points":[{"tile_x":0,"tile_z":0,"x":0,"z":-300},{"tile_x":0,"tile_z":0,"x":0,"z":300}]})");
        e->made("terrain_stroke", R"({"brush":"raise","points":[{"tile_x":0,"tile_z":0,"x":-200,"z":-200}],"radius":50})");
        e->made("terrain_add_tiles", R"({"tiles":[{"tile_x":0,"tile_z":1}],"height":7})");
        e->made("terrain_remove_tile", R"({"tile_x":1,"tile_z":0})");
        e->made("scatter_stroke", R"({"points":[{"tile_x":0,"tile_z":0,"x":-300,"z":300}],"models":[{"model":"SHAPES/birch.s","share":1}],"radius":30,"density":2,"seed":4})");
        e->made("car_data_set", R"({"cars":["Loco/loco.eng"],"values":{"mass":90000}})");
        e->made("consist_open", R"({"new":"Mine"})");
        e->made("consist_edit", R"({"add":{"car":"loco","folder":"Loco","engine":true}})");
        models = {{.shape = "SHAPES/a.s", .material = true, .file = game / "MODS_OPENRTS" / "looks" / "a.material.json5", .bytes = "{ a look }"}};
        const auto first = copied(*e);
        check(first > 0 && files_of(root) == base, "a copy is made, the project's files are as they were:" + differ(base, files_of(root)));
        // Some of it taken back, and one more edit after the first copy.
        (void)object("Undone", 40);
        e->made("objects_history", R"({"action":"undo"})");
        (void)object("After the copy", 45);
        e->made("terrain_stroke", R"({"brush":"raise","points":[{"tile_x":0,"tile_z":0,"x":200,"z":-200}],"radius":20})");
        const auto second = copied(*e);
        check(second > first, "and one more of what changed since: " + std::to_string(first) + ", " + std::to_string(second) + e->state().substr(0, 3000));
        crash = killed("crash", root);
        crash2 = killed("crash2", root);
        crash3 = killed("crash3", root);
        crash4 = killed("crash4", root);
        crash5 = killed("crash5", root);

        // Without the end: saved.
        e->made("objects_history", R"({"action":"save"})");
        e->settle();
        saved = files_of(root);
        const auto changed = differ(base, saved);
        for (const char* name : {"Scenes/tiles/0_0.scene.json5", "Scenes/track.scene.json5", "Content/Prefabs/hut.prefab.json5", "Terrain/0_0.height.png", "Terrain/0_1.terrain.json5",
                                 "-Terrain/1_0.terrain.json5", "Scatter/0_0.scatter.json5", "Trains/TRAINSET/Loco/loco.eng.openrts"})
            check(changed.find(name) != std::string::npos, std::string("the save writes ") + name + ":" + changed);
        // The consist and the look are no part of that save: their copy stays.
        (void)copied(*e);
        check(copies(root) == 1, "the consist is not saved yet: its copy is there");
        models.clear();
        const auto consist = scratch / "Mine.con";
        e->made("consist_save", R"({"path":")" + consist.generic_string() + R"("})");
        (void)copied(*e);
        check(copies(root) == 0 && !fs::exists(root / "Library" / "Autosave"), "all of it saved: no copy");
        // Every file of the copy is what the save wrote.
        const auto project = project::load_project(crash5, error);
        check(project.has_value(), "the copied project: " + error);
        if (project) {
            const auto found = project::find_autosave(*project);
            check(found.copy.has_value() && found.log.empty(), "the copy is whole");
            std::size_t seen = 0;
            if (found.copy)
                for (const auto& part : found.copy->parts)
                    for (const auto& file : part.files) {
                        if (part.unit.kind == "consist" || part.unit.kind == "material") continue;
                        ++seen;
                        const auto it = saved.find(file.path);
                        check(file.removed ? it == saved.end() : it != saved.end() && it->second == file.bytes, "the copy's " + file.path + " is the save's");
                    }
            check(seen >= 10, "all kinds are in it: " + std::to_string(seen));
        }
    }

    const auto text = [](const Editor&, const char* name) {
        const auto* window = Editor::dialog(name);
        return window != nullptr;
    };
    // Killed, opened again, put back, saved: the same files.
    {
        auto e = open(crash, 0.3);
        check(text(*e, question), "the question comes up");
        check(!e->host->unsaved_objects() && files_of(crash) == base, "nothing is changed while it waits");
        e->button(question, "Put them back");
        check(!text(*e, question) && e->host->unsaved_objects(), "put back: not saved edits");
        check(files_of(crash) == base, "the project's files stay till the save:" + differ(base, files_of(crash)));
        check(models.size() == 1 && models[0].bytes == "{ a look }", "the model's look too");
        const auto consist = e->call("consist_state", "{}");
        check(consist.find("Mine") != std::string::npos && consist.find("\\\"unsaved\\\": true") != std::string::npos, "and the consist, not saved: " + consist.substr(0, 400));
        // It is this run's own now.
        (void)copied(*e);
        check(copies(crash) == 1, "one copy, this run's: " + std::to_string(copies(crash)));
        e->made("objects_history", R"({"action":"save"})");
        e->settle();
        check(files_of(crash) == saved, "saved: as without the end:" + differ(saved, files_of(crash)));
        models.clear();
        e->made("consist_save", R"({"path":")" + (scratch / "Mine2.con").generic_string() + R"("})");
        const auto read = [](const fs::path& file) {
            std::ifstream in(file, std::ios::binary);
            return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        };
        check(read(scratch / "Mine2.con") == read(scratch / "Mine.con") && !read(scratch / "Mine.con").empty(), "the consist the same");
        (void)copied(*e);
        check(copies(crash) == 0, "all saved: no copy");
        // Edited and undone after it: the steps are new ones.
        e->made("object_create", R"({"name":"Later","tile_x":0,"tile_z":0,"x":5,"y":0,"z":5})");
        e->made("objects_history", R"({"action":"undo"})");
        e->made("objects_history", R"({"action":"save"})");
        e->settle();
        check(files_of(crash) == saved, "and nothing of it is lost:" + differ(saved, files_of(crash)));
    }
    // "Open what was saved": nothing of it, the copy there till the next one.
    {
        models.clear();
        {
            auto e = open(crash2, 0.0);
            e->button(question, "Open what was saved");
            check(!text(*e, question) && !e->host->unsaved_objects() && files_of(crash2) == base, "as it was saved");
            check(copied(*e) == 0 && copies(crash2) == 1, "the copy is still there");
        }
        check(copies(crash2) == 1, "after an ordinary close too");
        auto e = open(crash2, 0.0);
        check(text(*e, question), "asked again: a slip of the hand loses nothing");
        e->key(ImGuiKey_Escape);
        check(!text(*e, question) && copies(crash2) == 1, "Esc: as it was saved");
        const auto before = fs::directory_iterator(crash2 / "Library" / "Autosave")->path();
        e->made("object_create", R"({"name":"Other work","tile_x":0,"tile_z":0,"x":5,"y":0,"z":5})");
        (void)copied(*e);
        check(copies(crash2) == 1 && !fs::exists(before), "the next copy takes its place");
        // Closed without saving: no copy.
        check(!e->host->may_close(), "the window waits");
        e->step(2);
        e->button("###close_editor", "Close without saving");
        check(e->asked.quit, "it closes");
        for (int i = 0; i < 20; ++i) {
            e->step();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        e.reset();
        check(!fs::exists(crash2 / "Library" / "Autosave") && files_of(crash2) == base, "closed without saving: no copy, the files as they were");
    }
    // The editor ends with nobody asked (the video card lost): a last copy.
    {
        auto e = open(crash2, 1000.0);
        check(!text(*e, question), "nothing to ask about");
        e->made("object_create", R"({"name":"Cut off","tile_x":0,"tile_z":0,"x":5,"y":0,"z":5})");
        e->step(30);
        check(copies(crash2) == 0, "two minutes are not over");
        e.reset();
        check(copies(crash2) == 1, "the copy is made at its end");
        e = open(crash2, 0.0);
        check(text(*e, question), "and offered");
        e->made("project_recover", R"({"answer":"put_back"})");
        e->step(3);
        const auto tree = e->call("objects_tree", R"({"tile_x":0,"tile_z":0})");
        check(!text(*e, question) && tree.find("Cut off") != std::string::npos, "answered through MCP: " + tree.substr(0, 300));
        // A second editor on the same project meanwhile: no question, and
        // its end leaves the first one's copy.
        (void)copied(*e);
        check(copies(crash2) == 1, "one's copy");
        const auto project = project::load_project(crash2, error);
        if (project) {
            project::AutosaveStore other(*project, "other");
            other.look();
            other.wait();
            const auto found = other.take_found();
            check(found && !found->copy && found->old.empty(), "the second does not see it");
        }
        check(copies(crash2) == 1, "nor takes it away");
        // The project left without saving: the copy goes with the edits.
        e->file_menu(ui::tr("Close the project"));
        e->button("###close_editor", "Do not save");
        e.reset();
        check(copies(crash2) == 0, "Do not save: no copy");
    }
    // Damaged: the project opens as ever.
    {
        for (const auto& entry : fs::recursive_directory_iterator(crash3 / "Library" / "Autosave"))
            if (entry.is_regular_file() && entry.path().filename() != project::autosave_list_name) {
                fs::resize_file(entry.path(), fs::file_size(entry.path()) / 2);
                break;
            }
        const auto e = open(crash3, 0.0);
        check(!text(*e, question) && files_of(crash3) == base, "a damaged copy: no question, the project opens");
        e->made("object_create", R"({"name":"Goes on","tile_x":0,"tile_z":0,"x":5,"y":0,"z":5})");
    }
    // Something of it saved since by hand: that stays, the rest is put back.
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const auto tile = crash4 / "Scenes" / "tiles" / "0_0.scene.json5";
        auto mine = base["Scenes/tiles/0_0.scene.json5"];
        mine.insert(0, "// mine\n");
        std::ofstream(tile, std::ios::binary) << mine;
        const auto e = open(crash4, 0.0);
        e->button(question, "Put them back");
        e->made("objects_history", R"({"action":"save"})");
        e->settle();
        const auto now = files_of(crash4);
        check(now.at("Scenes/tiles/0_0.scene.json5") == mine && now.at("Scenes/track.scene.json5") == saved.at("Scenes/track.scene.json5"), "what was saved later stays, the rest is put back");
        models.clear();
    }

    // A tile of planting the copy has already, then a road cleared through it:
    // the next copy has it as it is now.
    {
        const auto e = open(crash3, 0.0);
        if (text(*e, question)) e->button(question, "Open what was saved");
        const auto planted = [&](const char* name) {
            const auto project = project::load_project(killed(name, crash3), error);
            const auto found = project ? project::find_autosave(*project) : project::AutosaveFound{};
            if (found.copy)
                for (const auto& part : found.copy->parts)
                    for (const auto& file : part.files)
                        if (file.path == "Scatter/0_0.scatter.json5") return assets::parse_scatter_tile(file.bytes, "0_0.scatter.json5").instances.size();
            return std::size_t{0};
        };
        e->made("scatter_stroke", R"({"points":[{"tile_x":0,"tile_z":0,"x":500,"z":-500}],"models":[{"model":"SHAPES/oak.s","share":1}],"radius":40,"density":3,"seed":5})");
        (void)copied(*e);
        const auto before = planted("road");
        e->made("road_draw", R"({"points":[{"tile_x":0,"tile_z":0,"x":440,"z":-500},{"tile_x":0,"tile_z":0,"x":560,"z":-500}]})");
        (void)copied(*e);
        const auto after = planted("road2");
        check(before > 50 && after > 0 && after < before, "a road's clearing is in the next copy: " + std::to_string(before) + ", " + std::to_string(after));
    }

    ImGui::DestroyContext();
    fs::remove_all(scratch, ec);
    if (failures == 0) std::cout << "editor_autosave_test: ok\n";
    return failures == 0 ? 0 : 1;
}
