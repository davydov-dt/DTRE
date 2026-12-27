// What is not saved is asked about before the map editor lets it go
// (editor/src/host.cpp, let_go): the project closed, another one opened from
// the recent ones or made, the editor started again on the project's route.
// The editor's windows are drawn without a screen and clicked; the edits come
// through its MCP server, as an AI's do, and stand in the files or do not.

#include <openrts/assets/route_content.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/mcp/http_server.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

#include "editor_host.hpp"

using namespace openrts;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(const bool condition, const std::string& text) {
    if (condition) return;
    ++failures;
    std::cerr << "failed: " << text << '\n';
}

[[nodiscard]] std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

constexpr const char* token = tests::Editor::token;

struct Editor : tests::Editor {
    Editor() { check = ::check; }
    [[nodiscard]] std::string open_id() {
        const auto now = state();
        for (const char* id : {"Unsaved_a", "Unsaved_b", "Unsaved_c"})
            if (now.find(std::string("project:{id:") + id) != std::string::npos) return id;
        return "";
    }
};

} // namespace

int main() {
    std::error_code ec;
    const fs::path scratch = fs::temp_directory_path(ec) / "openrts_editor_unsaved_test";
    fs::remove_all(scratch, ec);
    const fs::path game = scratch / "game", projects = scratch / "projects";
    fs::create_directories(game / "ROUTES_OPENRTS", ec);

    std::string error;
    const auto new_project = [&](const std::string& id) {
        auto made = project::create_project(projects / id, id, id, error);
        check(made.has_value(), "a project " + id + ": " + error);
        std::ofstream(made->content() / (id + ".trk"), std::ios::binary)
            << "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( " << id << " ) )\n";
        const auto built = project::build_project(*made, {.output = game / "ROUTES_OPENRTS" / id, .jobs = 2, .version = "test"});
        check(built.ok(), id + " builds: " + built.error);
        return made->root;
    };
    const auto a = new_project("Unsaved_a"), b = new_project("Unsaved_b");
    const auto path = [](const fs::path& p) {
        const auto text = p.generic_u8string();
        return std::string(text.begin(), text.end());
    };

    tests::overwrite_freed_imgui();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    ui::look::install(1.0f);
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    {
        Editor e;
        e.vfs.mount_directory(game / "ROUTES_OPENRTS" / "Unsaved_a", {.mount_point = *core::VirtualPath::parse("ROUTES/Unsaved_a")});
        e.vfs.build_index();
        e.content = assets::RouteContent::open(e.vfs, *core::VirtualPath::parse("ROUTES/Unsaved_a"));
        check(e.content != nullptr, "the built route opens");
        e.port = tests::free_port();
        std::string material, saved_material;
        e.bridge.unsaved_model = [&] { return material; };
        e.bridge.save_model = [&] {
            saved_material = std::exchange(material, {});
            return std::string();
        };
        // What is built since joins the game's files.
        e.bridge.route_built = [&](const fs::path& installation) {
            if (core::mount_new_built_routes(e.vfs, installation) == 0) core::reread_built_routes(e.vfs, installation);
        };
        e.host = std::make_unique<editor::Host>(editor::Options{
            .layout_file = scratch / "layout.ini",
            .settings_file = scratch / "editor.json5",
            .version = "test",
            .mcp_port = e.port,
            .mcp_token = token,
            .installation = game,
            .project = b,
        });
        // The ground under the picture: 400 m of tile 0, 0 across it.
        glm::dvec3 ground{0.0};
        e.bridge.ground_under = [&ground](const float x, const float y) {
            ground = {x * 400.0 - 200.0, 0.0, 200.0 - y * 400.0};
            return std::optional(editor::SurfaceHit{.place = {.x = ground.x, .y = 0.0, .z = ground.z}});
        };
        e.host->set_bridge(e.bridge);
        e.settle(false);
        check(e.open_id() == "Unsaved_b", "b is open");

        // Nothing changed: a opened by its folder at once.
        const auto recent = [&](const fs::path& root) { e.file_menu(ui::tr("Recent projects"), path(root)); };
        const auto place = [&](const char* name) {
            e.made("object_create", std::string(R"({"name":")") + name + R"(","tile_x":0,"tile_z":0,"x":10,"y":0,"z":10})");
        };
        const auto scenes = [&](const fs::path& root) {
            std::string all;
            for (const char* folder : {"Scenes", "Terrain"})
                for (const auto& entry : fs::recursive_directory_iterator(root / folder, ec))
                    if (entry.is_regular_file()) all += read(entry.path());
            return all;
        };
        e.file_menu(ui::tr("Open project..."));
        check(Editor::dialog("###open_project") != nullptr, "Open's dialog");
        io.AddInputCharactersUTF8(path(a).c_str());
        e.step(3);
        e.button("###open_project", "Open");
        e.settle();
        check(e.open_id() == "Unsaved_a" && !e.asks(), "nothing changed: a opens with no question");

        // An open prefab and a tool of the map (the ground, the track, the
        // brush) exclude each other: the one taken last stays.
        {
            const auto said = e.call("object_create", R"({"name":"Part","tile_x":0,"tile_z":0,"x":5,"y":0,"z":5})");
            const auto at = said.find("\\\"id\\\": ");
            check(at != std::string::npos, "an object for the prefab: " + said.substr(0, 300));
            const auto id = at == std::string::npos ? std::string("0") : std::to_string(std::stoull(said.substr(at + 8)));
            e.made("prefab", R"({"action":"make","file":"Prefabs/one.prefab.json5","keys":[{"tile_x":0,"tile_z":0,"id":)" + id + "}]}");
            const auto open = [&] {
                e.made("prefab", R"({"action":"open","file":"Prefabs/one.prefab.json5"})");
                e.step(3);
            };
            // What is made while it is open goes into it.
            const auto is_open = [&] {
                const bool in_it = e.call("object_create", R"({"name":"Where","tile_x":0,"tile_z":0,"x":8,"y":0,"z":8})").find("Prefabs/one") != std::string::npos;
                e.made("objects_history", R"({"action":"undo"})");
                return in_it;
            };
            open();
            check(is_open(), "the prefab is open");
            e.made("set_tool", R"({"tool":"terrain"})");
            e.step(3);
            check(!is_open() && e.state().find("tool:terrain") != std::string::npos, "the ground's tool closes it");
            open();
            check(is_open() && e.state().find("tool:select") != std::string::npos, "a prefab opened puts the tool down: " + e.state().substr(0, 300));
            e.made("prefab", R"({"action":"close"})");
            for (int i = 0; i < 2; ++i) e.made("objects_history", R"({"action":"undo"})");
        }

        // A track or a row begun has Ctrl+Z and Ctrl+Y for its points: the
        // step made before it stays, and so does what can be redone.
        {
            const auto with_ctrl = [&](const ImGuiKey key) {
                io.AddKeyEvent(ImGuiMod_Ctrl, true);
                e.key(key);
                io.AddKeyEvent(ImGuiMod_Ctrl, false);
                e.step(2);
            };
            const auto click = [&](const float x, const float y) {
                const auto* centre = ImGui::DockBuilderGetCentralNode(ImHashStr("openrts_editor_dock"));
                if (!centre) return ground;
                io.AddMousePosEvent(centre->Pos.x + centre->Size.x * x, centre->Pos.y + centre->Size.y * y);
                e.step(3);
                io.AddMouseButtonEvent(0, true);
                e.step(2);
                io.AddMouseButtonEvent(0, false);
                e.step(30);
                return ground;
            };
            const auto tool = [&](const char* name) {
                e.made("set_tool", std::string(R"({"tool":")") + name + R"("})");
                e.step(5);
            };
            const auto numbers = [](const std::string& text, const std::string& name) {
                std::vector<double> found;
                const std::string key = "\\\"" + name + "\\\": ";
                for (auto at = text.find(key); at != std::string::npos; at = text.find(key, at + 1)) found.push_back(std::strtod(text.c_str() + at + key.size(), nullptr));
                return found;
            };
            const auto tile = [&] { return e.call("objects_tree", R"({"tile_x":0,"tile_z":0})"); };
            const auto there = [&](const char* name) { return tile().find(name) != std::string::npos; };
            const auto ends = [&] { return e.call("track_connectors", R"({"at":{"tile_x":0,"tile_z":0,"x":0,"z":0},"radius":1000})"); };

            place("Beacon");
            place("Undone");
            with_ctrl(ImGuiKey_Z);
            check(there("Beacon") && !there("Undone"), "one step undone: " + tile().substr(0, 400));
            tool("track");
            if (const auto* window = Editor::dialog("###editor_track")) e.press(ImHashStr(ui::tr("Drawing"), 0, window->ID));
            else check(false, "the Track window is up");

            click(0.3f, 0.7f);
            click(0.5f, 0.5f);
            with_ctrl(ImGuiKey_Z);
            check(there("Beacon"), "Ctrl+Z with a track begun: the object made before stays");
            with_ctrl(ImGuiKey_Y);
            with_ctrl(ImGuiKey_Y);
            check(!there("Undone"), "Ctrl+Y with a track begun redoes nothing else");
            e.key(ImGuiKey_Escape);
            with_ctrl(ImGuiKey_Y);
            check(there("Undone"), "the track dropped, what was undone can still be redone");
            with_ctrl(ImGuiKey_Z);

            // Three points, one taken back; another tool between: it waits.
            const auto from = click(0.3f, 0.7f);
            const auto to = click(0.5f, 0.5f);
            click(0.7f, 0.8f);
            with_ctrl(ImGuiKey_Z);
            with_ctrl(ImGuiKey_Y);
            with_ctrl(ImGuiKey_Z);
            tool("select");
            tool("track");
            e.key(ImGuiKey_Enter);
            const auto laid = ends();
            const auto x = numbers(laid, "x"), z = numbers(laid, "z");
            const auto is_at = [&](const glm::dvec3& p) {
                for (std::size_t i = 0; i < (std::min)(x.size(), z.size()); ++i)
                    if (std::abs(x[i] - p.x) < 0.1 && std::abs(z[i] - p.z) < 0.1) return true;
                return false;
            };
            check(x.size() == 2 && is_at(from) && is_at(to), "the track laid by the two points left: " + laid.substr(0, 900));
            with_ctrl(ImGuiKey_Z);
            check(numbers(ends(), "x").empty() && there("Beacon"), "laid, it is one step: undone alone");

            // Every point taken back, then the step before.
            click(0.3f, 0.7f);
            with_ctrl(ImGuiKey_Z);
            check(there("Beacon"), "the first point taken back");
            with_ctrl(ImGuiKey_Z);
            check(!there("Beacon"), "no point left: the project's step");
            with_ctrl(ImGuiKey_Y);
            check(there("Beacon"), "and back");

            // A row by a line: 0, 50 and 100 m, the last point taken back.
            const auto count = [&] {
                const auto total = numbers(tile(), "total");
                return total.empty() ? -1.0 : total.front();
            };
            const double before = count();
            e.made("row_place", R"({"along":"line","points":[{"tile_x":0,"tile_z":0,"x":0,"z":0},{"tile_x":0,"tile_z":0,"x":0,"z":50},{"tile_x":0,"tile_z":0,"x":0,"z":100}],"model":"pole.s","step":25,"preview":true})");
            tool("fill");
            with_ctrl(ImGuiKey_Z);
            check(there("Beacon"), "Ctrl+Z with a row begun: the object made before stays");
            e.key(ImGuiKey_Enter);
            check(count() == before + 3.0, "the row as long as its two points left: " + std::to_string(before) + ", " + std::to_string(count()));
            with_ctrl(ImGuiKey_Z);
            with_ctrl(ImGuiKey_Z);
            check(!there("Beacon"), "all undone");

            // A train path and a contact line by the rails: the same, and they wait too.
            const auto point = [](const glm::dvec3& p) { return R"({"tile_x":0,"tile_z":0,"x":)" + std::to_string(p.x) + R"(,"z":)" + std::to_string(p.z) + "}"; };
            for (const char* kind : {"a train path", "a contact line"}) {
                const auto of = std::string(kind) + ": ";
                e.made("track_draw", R"({"points":[)" + point(from) + "," + point(to) + "]}");
                place("Beacon");
                place("Undone");
                with_ctrl(ImGuiKey_Z);
                tool("track_objects");
                if (const auto* window = Editor::dialog("###editor_track_objects")) e.press(ImHashStr(ui::tr(kind), 0, window->ID));
                else check(false, of + "the Track objects window is up");
                click(0.3f, 0.7f);
                with_ctrl(ImGuiKey_Y);
                check(!there("Undone"), of + "begun, Ctrl+Y redoes nothing else");
                // The mouse over the picture, the keys in the tool's window: Q is the picture's.
                ImGui::SetWindowFocus("###editor_track_objects");
                e.step(2);
                e.key(ImGuiKey_Q);
                check(e.state().find("tool:select") != std::string::npos, "Q over the picture with the keys in another window");
                tool("track_objects");
                with_ctrl(ImGuiKey_Z);
                check(there("Beacon"), of + "it waits for its tool: its point is taken back, not the object");
                with_ctrl(ImGuiKey_Y);
                check(!there("Undone"), of + "the point put again");
                with_ctrl(ImGuiKey_Z);
                check(there("Beacon"), of + "and taken back");
                with_ctrl(ImGuiKey_Z);
                check(!there("Beacon"), of + "no point left: the project's step before it");
                with_ctrl(ImGuiKey_Z);
                check(numbers(ends(), "x").empty(), of + "all undone again");
            }
            tool("select");
            io.AddMousePosEvent(-100.0f, -100.0f);
            e.step(3);
        }

        // Closed with an object not saved: asked; Esc goes back, all stays.
        place("Kept_one");
        e.file_menu(ui::tr("Close the project"));
        check(e.asks() && e.open_id() == "Unsaved_a", "the project's closing asks");
        e.key(ImGuiKey_Escape);
        check(!e.asks() && e.open_id() == "Unsaved_a" && e.host->unsaved_objects(), "Esc: still open, not saved");
        check(scenes(a).find("Kept_one") == std::string::npos, "and not in the files");

        // Another project from the recent ones: Enter saves, then opens it.
        recent(b);
        check(e.asks() && e.open_id() == "Unsaved_a", "another project asks");
        e.key(ImGuiKey_Enter);
        e.settle(false);
        check(!e.asks() && e.open_id() == "Unsaved_b", "Save: b is open");
        check(scenes(a).find("Kept_one") != std::string::npos, "and a's object is in its files");

        // Not saved on purpose: gone, the files as they were.
        recent(a);
        e.settle();
        check(e.open_id() == "Unsaved_a", "a is open again");
        const auto was = scenes(a);
        place("Let_go");
        e.made("terrain_add_tiles", R"({"tiles":[{"tile_x":0,"tile_z":0}]})");
        // The open project opened once more: nothing is lost, nothing asked.
        recent(a);
        e.settle();
        check(!e.asks() && e.open_id() == "Unsaved_a" && e.host->unsaved_objects(), "the same project again keeps what is not saved");
        e.file_menu(ui::tr("Close the project"));
        check(e.asks(), "asked about the object and the ground");
        e.button("###close_editor", "Do not save");
        check(!e.asks() && e.open_id().empty(), "Do not save: closed");
        check(scenes(a) == was, "the files as they were");

        // The ground alone.
        recent(a);
        e.settle();
        e.made("terrain_add_tiles", R"({"tiles":[{"tile_x":0,"tile_z":0}]})");
        check(e.host->unsaved_objects(), "the ground is not saved");
        e.file_menu(ui::tr("Close the project"));
        check(e.asks(), "the ground alone asks");
        e.button("###close_editor", "Save");
        check(e.open_id().empty() && !fs::is_empty(a / "Terrain", ec), "Save: the ground is in its files, closed");

        // A tool's window comes and goes with it; chosen by hand where there
        // is no ground, the Ground tool starts with adding some.
        recent(a);
        e.settle();
        const auto shown = [](const char* name) { return Editor::dialog(name) != nullptr; };
        e.camera_tile = 40;
        e.menu("Tools", ui::tr("Ground"));
        check(shown("###editor_terrain") && e.state().find("mode:add_tiles") != std::string::npos, "no ground in sight: adding it");
        e.menu("Tools", ui::tr("Fill"));
        check(shown("###editor_fill") && !shown("###editor_terrain"), "another tool: its window for the last one's");
        e.made("set_tool", R"({"tool":"terrain","terrain_mode":"brushes"})");
        e.step(3);
        check(shown("###editor_terrain") && e.state().find("mode:brushes") != std::string::npos, "a mode given stays");
        e.menu("Tools", ui::tr("Selection"));
        check(!shown("###editor_terrain") && !shown("###editor_fill"), "Selection: no tool's window");
        e.camera_tile = 0;
        e.menu("Tools", ui::tr("Ground"));
        check(e.state().find("mode:brushes") != std::string::npos, "ground in sight: the brushes");
        e.menu("Tools", ui::tr("Selection"));
        // The ground alone not saved: the Hierarchy's button is Save, not "Saved".
        e.made("terrain_add_tiles", R"({"tiles":[{"tile_x":1,"tile_z":0}]})");
        e.step(2);
        check(e.host->unsaved_objects(), "another tile is not saved");
        if (const auto* tree = Editor::dialog("###inspector_tree")) e.press(ImHashStr(ui::tr("Save (Ctrl+S)"), 0, tree->ID));
        e.step(3);
        check(!e.host->unsaved_objects(), "the Hierarchy's Save writes the ground");

        // A new project: Make asks, the answer goes on to make it. The
        // consist, which is no project's, is not asked about and stays.
        recent(a);
        e.settle();
        place("Before_new");
        // (The window resized while the consist's place in it is made: the
        // editor fell on a place of the dock gone by then, 2026-12-26.)
        e.resizing = true;
        e.made("consist_open", R"({"new":"Mine"})");
        e.made("consist_edit", R"({"name":"Mine too"})");
        e.step(10); // its window comes up, and takes the keys
        e.resizing = false;
        e.file_menu(ui::tr("New project..."));
        check(Editor::dialog("###new_project") != nullptr, "New's dialog");
        if (Editor::dialog("###new_project")) {
            // Its name (the field with the keys), the id and the folder.
            io.AddInputCharactersUTF8("C");
            e.step(2);
            const auto field = [&](const char* text) {
                e.key(ImGuiKey_Tab);
                io.AddKeyEvent(ImGuiMod_Ctrl, true);
                e.key(ImGuiKey_A);
                io.AddKeyEvent(ImGuiMod_Ctrl, false);
                io.AddInputCharactersUTF8(text);
                e.step(3);
            };
            field("Unsaved_c");
            field(path(projects).c_str());
        }
        e.button("###new_project", "Make");
        e.step(3);
        check(e.asks() && !fs::exists(projects / "Unsaved_c") && e.open_id() == "Unsaved_a", "Make asks first");
        e.button("###close_editor", "Save");
        e.settle(false);
        check(e.open_id() == "Unsaved_c" && fs::exists(projects / "Unsaved_c" / "project.json5"), "then the new one is made and open");
        check(scenes(a).find("Before_new") != std::string::npos, "and a's is saved");
        // Its empty route is built and asked for with nothing pressed (the
        // consist, not saved, is asked about first: it stays).
        for (int i = 0; i < 1000 && !e.asks() && e.asked.restart_route.empty(); ++i) {
            e.step();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(e.asks() || e.asked.restart_route == "Unsaved_c", "the new route is built and opened by itself");
        check(fs::exists(game / "ROUTES_OPENRTS" / "Unsaved_c", ec), "it is built");
        const auto built = *core::VirtualPath::parse("ROUTES/Unsaved_c");
        for (int i = 0; i < 1000 && !e.vfs.is_directory(built); ++i) {
            e.step();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(e.vfs.is_directory(built), "and is among the game's files with no start again");
        if (e.asks()) e.key(ImGuiKey_Escape);
        e.asked = {};

        // Nothing of the project: no question, the consist stays unsaved.
        recent(b);
        e.settle(false);
        check(!e.asks() && e.open_id() == "Unsaved_b", "the consist alone: b opens with no question");
        check(e.call("consist_state", "{}").find("Mine too") != std::string::npos, "the consist is still open");

        // The editor started again would lose the consist and the material:
        // asked, and gone on only by the answer.
        e.call("build_route", "{}");
        e.settle(false);
        material = "SHAPES/house.s";
        const auto said = e.call("open_project_route", "{}");
        check(said.find("not saved") != std::string::npos && e.asked.restart_route.empty(), "the start again waits: " + said.substr(0, 300));
        e.step(2);
        check(e.asks(), "and asks");
        e.button("###close_editor", "Do not save");
        check(e.asked.restart_route == "Unsaved_b" && saved_material.empty(), "Do not save: it goes on");

        // The window closed: the same question with its own words.
        e.asked = {};
        check(!e.host->may_close(), "the window waits");
        e.step(2);
        check(e.asks() && !e.asked.quit, "and asks");
        e.button("###close_editor", "Close without saving");
        check(e.asked.quit && e.host->may_close(), "Close without saving: it closes");
    }
    // The next editor on the route: its camera goes where it was.
    for (const std::string& play : {std::string(), std::string("as_is")}) {
        Editor e;
        e.vfs.mount_directory(game / "ROUTES_OPENRTS" / "Unsaved_a", {.mount_point = *core::VirtualPath::parse("ROUTES/Unsaved_a")});
        e.vfs.build_index();
        e.content = assets::RouteContent::open(e.vfs, *core::VirtualPath::parse("ROUTES/Unsaved_a"));
        std::vector<core::json5::Value> went;
        e.bridge.set_camera = [&](const core::json5::Value& place) {
            went.push_back(place);
            return std::string();
        };
        e.host = std::make_unique<editor::Host>(editor::Options{.layout_file = scratch / "layout.ini", .settings_file = scratch / "editor.json5", .version = "test", .play = play});
        e.host->set_bridge(e.bridge);
        e.step(5);
        if (!play.empty()) {
            check(went.empty(), "started to play: the camera is left alone");
            continue;
        }
        check(went.size() == 1, "the camera is put back once: " + std::to_string(went.size()));
        if (went.empty()) continue;
        const auto number = [&](const char* name) {
            const auto* value = went[0].find(name);
            return value && value->is_number() ? value->number : -1.0;
        };
        check(number("x") == 12.0 && number("y") == 30.0 && number("z") == -7.0 && number("pitch") == 0.0, "where it was: " + core::json5::write(went[0], {.strict = true}));

        // The picture keeps its room: the strip under it is as high as the
        // consist's window needs only while that one is open in it, and a
        // smaller editor's window leaves the picture its part.
        const auto high = [] {
            const auto* centre = ImGui::DockBuilderGetCentralNode(ImHashStr("openrts_editor_dock"));
            return centre ? centre->Size.y : 0.0f;
        };
        const auto shut = [&] {
            auto* window = ImGui::FindWindowByName("###editor_consist");
            check(window && window->DockNode, "the consist's window is docked");
            // Its tab's cross, seen after the dock space's update.
            e.amid = [window] { if (window && window->DockNode) window->DockNode->WantCloseTabId = window->TabId; };
            e.step();
            e.amid = nullptr;
            e.step(5);
        };
        if (const auto* window = ImGui::FindWindowByName("###editor_consist"); window && window->DockNode) shut();
        const float alone = high();
        e.menu("View", ui::tr("Consist"));
        e.step(10);
        const float with = high();
        shut();
        const float after = high();
        check(with < alone - 50.0f && std::abs(after - alone) < 2.0f,
              "the picture's height without the consist's window, with it, again without: " + std::to_string(alone) + ", " + std::to_string(with) + ", " + std::to_string(after));
        e.menu("View", ui::tr("Consist"));
        e.step(10);
        check(std::abs(high() - with) < 2.0f, "the window opened again has its room: " + std::to_string(high()));
        e.display = {1280.0f, 720.0f};
        e.step(5);
        check(high() > 250.0f, "a smaller window: " + std::to_string(high()));

        // A new project by its name alone: the id comes of it, a Russian one's too.
        e.file_menu(ui::tr("New project..."));
        io.AddInputCharactersUTF8("Проба пера");
        e.step(3);
        e.key(ImGuiKey_Tab);
        e.key(ImGuiKey_Tab);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        e.key(ImGuiKey_A);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8(path(projects).c_str());
        e.step(3);
        e.key(ImGuiKey_Enter);
        e.step(3);
        check(fs::exists(projects / "Proba_pera" / "project.json5"), "the id of a Russian name");
    }

    ImGui::DestroyContext();
    fs::remove_all(scratch, ec);
    if (failures == 0) std::cout << "editor_unsaved_test: ok\n";
    return failures == 0 ? 0 : 1;
}
