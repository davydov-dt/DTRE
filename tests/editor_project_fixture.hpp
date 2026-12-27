#pragma once

// A project with its built route and the editor's tools on it, no window:
// what the tests of the map editor's roads and platforms work in
// (editor_road_test.cpp, editor_platform_test.cpp).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <vector>

#include <imgui.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/road_lay.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/road.hpp>
#include <openrts/ui/text.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include "fill_tools.hpp"
#include "road_tools.hpp"
#include "terrain_tools.hpp"
#include "track_object_tools.hpp"
#include "track_tools.hpp"

namespace openrts::editor_test {

using namespace openrts::editor;
namespace fs = std::filesystem;

inline int failures = 0;

inline void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

inline bool near(const double a, const double b, const double tolerance = 0.011) { return std::abs(a - b) <= tolerance; }

inline void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

inline std::string bytes_of(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

inline constexpr const char* sections_text =
    "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackSections ( 1\r\n"
    "\tTrackSection ( 1 SectionSize ( 1.5 25 ) )\r\n)\r\n"
    "TrackShapes ( 1\r\n"
    "\tTrackShape ( 1 FileName ( A1t25mStrt.s ) NumPaths ( 1 ) SectionIdx ( 1 0 0 0 0 1 ) )\r\n)\r\n";

inline core::json5::Value call_tool(mcp::Endpoint& endpoint, const std::string& name, const std::string& arguments, std::string& text, bool& error) {
    mcp::HttpRequest request{.method = "POST", .target = "/mcp",
                             .body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + name + R"(","arguments":)" + arguments + "}}"};
    request.headers.emplace_back("Content-Type", "application/json");
    request.headers.emplace_back("Authorization", "Bearer t");
    const auto response = endpoint.handle(request);
    const auto parsed = core::json5::parse(response.body);
    text.clear();
    error = true;
    if (!parsed.ok()) return {};
    const auto* result = parsed.value->find("result");
    error = result && result->find("isError") && result->find("isError")->boolean;
    const auto* content = result ? result->find("content") : nullptr;
    if (content && content->is_array() && !content->items.empty())
        if (const auto* t = content->items[0].find("text"); t && t->is_string()) text = t->string;
    const auto answer = core::json5::parse(text);
    return answer.ok() ? *answer.value : core::json5::Value{};
}

inline double number_in(const core::json5::Value& value, const char* name) {
    const auto* v = value.is_object() ? value.find(name) : nullptr;
    return v && v->is_number() ? v->number : -1e9;
}

inline std::string point(const double x, const double z) {
    return R"({"tile_x":0,"tile_z":0,"x":)" + std::to_string(x) + R"(,"z":)" + std::to_string(z) + "}";
}

// Which files differ, for a failure's line.
inline std::string difference(const std::map<std::string, std::string>& a, const std::map<std::string, std::string>& b) {
    std::string out;
    for (const auto& [name, bytes] : a)
        if (const auto it = b.find(name); it == b.end()) out += " -" + name;
        else if (it->second != bytes) {
            std::size_t at = 0;
            while (at < bytes.size() && at < it->second.size() && bytes[at] == it->second[at]) ++at;
            out += " " + name + " (" + std::to_string(bytes.size()) + ", " + std::to_string(it->second.size()) + " bytes, from " + std::to_string(at) + ")";
            if (name.ends_with(".json5")) out += "\n" + bytes.substr(at > 80 ? at - 80 : 0, 160) + "\n--\n" + it->second.substr(at > 80 ? at - 80 : 0, 160) + "\n";
        }
    for (const auto& [name, _] : b)
        if (!a.contains(name)) out += " +" + name;
    return out.empty() ? " the same" : out;
}

// A project with one tile of ground at 100 m, the Track and Fill tools on it.
struct ProjectFixture {
    fs::path work;
    std::string id;
    std::optional<project::Project> project;
    fs::path out;
    std::shared_ptr<core::Vfs> vfs;
    std::vector<std::shared_ptr<core::Vfs>> earlier;
    std::shared_ptr<assets::RouteContent> content;
    World world;
    FrameState frame;
    Bridge bridge;
    TrackTools track;
    TrackObjectTools objects{track};
    TerrainTools terrain;
    FillTools fill;

    ProjectFixture(const std::string& what, const std::string& name) : id(what + "_" + name) {
        work = fs::temp_directory_path() / ("openrts-editor-" + what + "-test-" + name);
        std::error_code ec;
        fs::remove_all(work, ec);
        std::string error;
        const auto installation = work / "inst";
        write(installation / "GLOBAL" / "tsection.dat", sections_text);
        project = project::create_project(work / "p", what, id, error);
        check(project.has_value(), "a project is made: " + error);
        if (!project) return;
        write(project->content() / (id + ".trk"), "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( " + id + " ) )\n");
        auto sources = assets::terrain_tile_sources(assets::flat_terrain_tile(0, 0, 100.0));
        write(project->terrain() / "0_0.terrain.json5", sources.description);
        for (const auto& [file, bytes] : sources.files) write(project->terrain() / file, bytes);
        out = installation / "ROUTES_OPENRTS" / id;
        check(build(), "the project builds");
        open();
        check(world.attach(*project, content, error) && world.active(), "the world attaches: " + error);
        world.set_tile_extras([this](const std::int32_t x, const std::int32_t z, std::vector<formats::WorldObjectPlacement>& placed) { fill.field().placements(x, z, placed); });
        track.set_sections(std::make_shared<formats::TrackSectionLibrary>(formats::parse_track_sections(sections_text)));
        track.along_ground = false;
        update();
    }
    ~ProjectFixture() {
        world.set_tile_extras({});
        std::error_code ec;
        fs::remove_all(work, ec);
    }
    bool build() {
        const auto built = project::build_project(*project, {.installation = work / "inst", .output = out, .jobs = 2, .version = "test"});
        if (!built.ok()) std::cerr << "build: " << built.error << "\n";
        return built.ok();
    }
    void open() {
        content.reset();
        if (vfs) earlier.push_back(vfs);
        vfs = std::make_shared<core::Vfs>();
        vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/" + id)});
        vfs->build_index();
        content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/" + id));
        frame.route_content = content;
    }
    void update(const Tool tool = Tool::fill) {
        terrain.update({.frame = &frame, .bridge = &bridge, .project = &*project, .world = &world, .tab = Tab::edit, .tool = tool});
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*project, .world = &world, .tab = Tab::edit, .tool = tool,
                            .ground_height = [this](const double x, const double z) { return terrain.tiles().height({x, z}); },
                            .installation = work / "inst", .output = out};
        track.update(tf);
        objects.update(tf);
        fill.update({.frame = &frame, .bridge = &bridge, .project = &*project, .world = &world, .tab = Tab::edit, .tool = tool, .terrain = &terrain, .track_objects = &objects});
    }
    [[nodiscard]] double height(const double x, const double z) { return terrain.tiles().height({x, z}).value_or(-1e9); }
    // Everything the project's folder holds, saved.
    [[nodiscard]] std::map<std::string, std::string> saved() {
        std::string error;
        check(world.save(error) && terrain.save(error) && fill.save(error), "saved: " + error);
        std::map<std::string, std::string> files;
        for (const auto& entry : fs::recursive_directory_iterator(project->root))
            if (entry.is_regular_file()) files[fs::relative(entry.path(), project->root).generic_string()] = bytes_of(entry.path());
        return files;
    }
    // `any_order`: a deleted object undone comes back as the scene's last.
    [[nodiscard]] bool same(std::map<std::string, std::string> files, const bool any_order = false) {
        auto now = saved();
        if (any_order)
            for (auto* of : {&files, &now}) {
                auto& text = (*of)["Scenes/track.scene.json5"];
                std::vector<std::string> lines;
                std::istringstream in(text);
                for (std::string line; std::getline(in, line);) lines.push_back(line);
                std::sort(lines.begin(), lines.end());
                text.clear();
                for (const auto& line : lines) text += line + "\n";
            }
        // (The scene's file, once written, stays: with nothing in it.)
        if (const auto it = now.find("Scenes/track.scene.json5"); it != now.end() && !files.contains(it->first) && it->second == scene::save_scene(scene::Scene())) now.erase(it);
        if (now == files) return true;
        std::cerr << "      differ:" << difference(files, now) << "\n";
        return false;
    }
    // The ground's heights every 4 m, metres: what a road or a platform
    // gives back when it is deleted (the tile's file may number them otherwise
    // since).
    [[nodiscard]] std::vector<double> ground() {
        std::vector<double> out_heights;
        for (double x = -600.0; x <= 600.0; x += 4.0)
            for (double z = -600.0; z <= 600.0; z += 4.0) out_heights.push_back(height(x, z));
        return out_heights;
    }
    [[nodiscard]] bool same_ground(const std::vector<double>& was) {
        const auto now = ground();
        double most = 0.0;
        for (std::size_t i = 0; i < now.size(); ++i) most = (std::max)(most, std::abs(now[i] - was[i]));
        if (most > 0.011) std::cerr << "      off by " << most << " m\n";
        return most <= 0.011;
    }
    void hill(const double x, const double z, const double height, const double radius) {
        auto brush = BrushSettings{};
        brush.kind = BrushKind::set_height;
        brush.height = height;
        brush.radius = radius;
        brush.strength = 1.0;
        const RoutePoint top{x, z};
        check(terrain.stroke(brush, std::span(&top, 1), true, "Hill").changed, "a hill");
    }
};

} // namespace openrts::editor_test
