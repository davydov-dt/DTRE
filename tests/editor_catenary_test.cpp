// The map editor's contact lines (docs/editor.md, "Contact line"): a stretch
// drawn between two places of the track, its masts off the turnouts, the
// crossings and the other tracks, behind a platform, on each track's own
// side; its ends, a mast, its settings changed, each a step undone and
// redone to the byte; following the rails, told by the Problems list; the
// MCP tools; saved and read again; the build's electrification as the game
// reads it: current under the wire, none past its end; the project's own
// electrification left as it is.

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <openrts/assets/route_content.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/electrification.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/catenary_lay.hpp>
#include <openrts/track/network.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include "imgui_picture.hpp"
#include "track_object_common.hpp"
#include "track_object_tools.hpp"
#include "track_tools.hpp"

#include <openrts/ui/fonts.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <imgui.h>

using namespace openrts;
using namespace openrts::editor;
using track::CatenarySide;
using track::CatenarySupport;
using track::TrackSide;
using track::TrackSpot;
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

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// GLOBAL's tsection.dat: a straight of 100 m (shape 1), a turnout of a 10 m
// straight and a 5 degree arc of 300 m to the right (shape 7).
constexpr const char* sections_text =
    "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackSections ( 3\r\n"
    "\tTrackSection ( 1 SectionSize ( 1.5 100 ) )\r\n"
    "\tTrackSection ( 2 SectionSize ( 1.5 10 ) )\r\n"
    "\tTrackSection ( 3 SectionSize ( 1.5 26.18 ) SectionCurve ( 300 5 ) )\r\n)\r\n"
    "TrackShapes ( 2\r\n"
    "\tTrackShape ( 1 FileName ( A1t100mStrt.s ) NumPaths ( 1 ) SectionIdx ( 1 0 0 0 0 1 ) )\r\n"
    "\tTrackShape ( 7 FileName ( A1tPnt5dRgt.s ) NumPaths ( 2 ) SectionIdx ( 1 0 0 0 0 2 ) SectionIdx ( 1 0 0 0 0 3 ) MainRoute ( 0 ) )\r\n)\r\n";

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

double number(const core::json5::Value* value, const char* name) {
    const auto* v = value ? value->find(name) : nullptr;
    return v && v->is_number() ? v->number : -1.0;
}

std::string text(const double v) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.3f", v);
    return buffer;
}

// The tool in an ImGui of the test's own: the Edit picture as the camera
// sees the flat ground at 100 m, the mouse in it, the Track objects window
// beside it. No window, no graphics card.
struct Hand {
    TrackTools& tools;
    TrackObjectTools& objects;
    TrackFrame tf;
    ImVec2 at{0.0f, 0.0f}, size{1000.0f, 620.0f}, window{380.0f, 620.0f};

    [[nodiscard]] objects_common::Picture picture() const { return objects_common::picture_of(tf.frame->edit_camera, at, size); }
    [[nodiscard]] ImVec2 pixel(const glm::dvec3& place) const { return picture().at(place).value_or(ImVec2{-1.0f, -1.0f}); }
    void step(const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            auto& io = ImGui::GetIO();
            io.DisplaySize = {size.x + window.x, size.y};
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            tools.update(tf);
            objects.update(tf);
            ImGui::SetNextWindowPos(at);
            ImGui::SetNextWindowSize(size);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
            if (ImGui::Begin("picture", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar)) {
                ImGui::SetCursorScreenPos(at);
                ImGui::InvisibleButton("##game_picture", size);
                const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
                const auto view = picture();
                for (const double x : {200.0, 204.1, 400.0, 404.1, 408.2}) // the rails
                    for (double z = 0.0; z < 600.0; z += 5.0)
                        if (const auto a = view.at({x, 100.0, z}), b = view.at({x, 100.0, z + 5.0}); a && b)
                            ImGui::GetWindowDrawList()->AddLine(*a, *b, IM_COL32(120, 110, 100, 255), 3.0f);
                objects.draw_in_picture(at, size, hovered);
            }
            ImGui::End();
            ImGui::PopStyleVar();
            ImGui::SetNextWindowPos({size.x, 0.0f});
            ImGui::SetNextWindowSize(window);
            objects.draw_window();
            ImGui::Render();
        }
    }
    void move(const ImVec2 to) {
        ImGui::GetIO().AddMousePosEvent(to.x, to.y);
        step(2);
    }
    void button(const bool down) {
        ImGui::GetIO().AddMouseButtonEvent(0, down);
        step();
    }
    void click(const ImVec2 to) {
        move(to);
        button(true);
        button(false);
        step();
    }
    void take(const ImVec2 from, const ImVec2 to) { // held on
        move(from);
        button(true);
        for (int i = 1; i <= 6; ++i) move({from.x + (to.x - from.x) * static_cast<float>(i) / 6.0f, from.y + (to.y - from.y) * static_cast<float>(i) / 6.0f});
    }
};

// The camera at `eye` towards `to`, as the game's: x east, z north, mirrored.
EditCamera camera_at(const glm::vec3 eye, const glm::vec3 to, const float aspect) {
    return {.valid = true,
            .view = glm::scale(glm::mat4(1.0f), {-1.0f, 1.0f, 1.0f}) * glm::lookAt(eye, to, {0.0f, 1.0f, 0.0f}),
            .fov = 0.9f,
            .aspect = aspect,
            .eye = eye};
}

// Where the ray through a point of the picture (0..1) meets the ground at 100 m.
std::optional<SurfaceHit> ground_at(const EditCamera& camera, const float x, const float y) {
    const auto back = glm::inverse(glm::perspective(camera.fov, camera.aspect, 0.05f, 20000.0f) * camera.view);
    const auto through = [&](const float depth) {
        const auto p = back * glm::vec4(x * 2.0f - 1.0f, 1.0f - y * 2.0f, depth, 1.0f);
        return glm::vec3(p) / p.w;
    };
    const auto a = through(0.3f), way = through(0.9f) - a;
    if (way.y * (100.0f - camera.eye.y) <= 0.0f) return std::nullopt;
    const auto p = a + way * ((100.0f - a.y) / way.y);
    return SurfaceHit{.place = {.x = p.x, .y = p.y, .z = p.z}};
}

} // namespace

// Its pictures written to a folder, in Russian: --pictures <folder>.
int main(int argc, char** argv) {
    const fs::path pictures = argc == 3 && std::string_view(argv[1]) == "--pictures" ? fs::path(argv[2]) : fs::path();
    ui::set_ui_language(ui::UiLanguage::english);
    const auto work = fs::temp_directory_path() / "openrts-editor-catenary-test";
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string error;
    const auto installation = work / "inst";
    write(installation / "GLOBAL" / "tsection.dat", sections_text);
    const auto made = project::create_project(work / "p", "Wires", "Wires_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return 1;
    check(project::write_route_scene(*made, error), "its route scene: " + error);
    const auto out = installation / "ROUTES_OPENRTS" / "Wires_test";
    const project::BuildOptions build_options{.installation = installation, .output = out, .jobs = 2, .version = "test"};
    const auto built = project::build_project(*made, build_options);
    check(built.ok(), "the project builds: " + built.error);
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Wires_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Wires_test"));

    scene::ObjectId main_id = 0;
    std::vector<CatenarySupport> main_masts;
    {
        World world;
        check(world.attach(*made, content, error) && world.active(), "the world attaches: " + error);
        FrameState frame;
        frame.route_content = content;
        Bridge bridge;
        bridge.ground_under = [&frame](const float x, const float y) { return ground_at(frame.edit_camera, x, y); };
        TrackTools tools;
        tools.set_sections(std::make_shared<formats::TrackSectionLibrary>(formats::parse_track_sections(sections_text)));
        TrackObjectTools objects(tools);
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track_objects,
                            .installation = installation, .output = out};
        tools.update(tf);
        objects.update(tf);
        auto& lines = objects.contact_lines();

        // A track of 1010 m with a turnout at 400 m to a siding, a platform
        // on its left from 100 to 160 m, a crossing at 700 m; a double track
        // at x 200; three abreast at x 400.
        const auto& straight = *tools.library_piece(1);
        const auto& points = *tools.library_piece(7);
        const auto lay = [&](const TrackLibraryPiece& piece, const double x, const double z) {
            const auto done = tools.lay_piece(piece, track::piece_at({x, 100.0, z}, 0.0), "Lay");
            check(done.object.has_value(), "laid at " + std::to_string(z) + ": " + done.error);
            return done.object ? done.object->id : 0;
        };
        std::vector<scene::ObjectId> laid;
        for (int i = 0; i < 4; ++i) laid.push_back(lay(straight, 0.0, 100.0 * i));
        const auto turnout = lay(points, 0.0, 400.0);
        for (int i = 0; i < 6; ++i) laid.push_back(lay(straight, 0.0, 410.0 + 100.0 * i));
        std::optional<track::MagnetTarget> heel;
        for (const auto& c : tools.connectors())
            if (c.object == turnout && c.index == points.piece->paths[1].to) heel = track::MagnetTarget{c.connector, turnout, c.index};
        const auto siding = tools.draw_alignment(heel, std::vector<glm::dvec3>{{8.0, 100.0, 500.0}, {8.0, 100.0, 700.0}}, std::nullopt, "Draw");
        check(siding.object.has_value(), "the siding drawn: " + siding.error);
        for (const double x : {200.0, 204.1, 400.0, 404.1, 408.2})
            for (int i = 0; i < 6; ++i) lay(straight, x, 100.0 * i);
        std::string why;
        auto at = objects.placing_at({-3.0, 100.0, 160.0}, 25.0); // it runs back from there
        check(at && objects.place_span(*at, {.name = "1", .station = "North", .length = 60.0}, {}, why), "a platform placed: " + why);
        at = objects.placing_at({-6.0, 100.0, 700.0}, 25.0);
        check(at && objects.place_crossing("crossing.s", *at, 0.0, {}, why).has_value(), "a crossing placed: " + why);

        const auto spot = [&](const double x, const double z) {
            const auto found = objects.track_place({x, 100.0, z}, 5.0);
            check(found.has_value(), "track at " + std::to_string(x) + ", " + std::to_string(z));
            return found ? TrackSpot{found->track, found->path, found->distance} : TrackSpot{};
        };
        const auto line_of = [&](const ObjectKey& k) {
            const auto* o = world.find(k);
            return o ? o->get<track::TrackCatenary>() : nullptr;
        };
        const auto bytes = [&] { return scene::save_scene(*world.scene(SceneKey::track_scene())); };
        const auto mast_x = [&](const CatenarySupport& s) { return s.place.x + (s.side == TrackSide::left ? -1.0 : 1.0) * s.away; }; // tracks northwards

        // One stretch over it all: one step, undone and redone to the byte.
        auto steps = world.undo().size();
        const auto before = bytes();
        const auto key = lines.draw(spot(0.0, 5.0), spot(0.0, 1000.0), {}, {}, error);
        check(key && world.undo().size() == steps + 1, "a contact line drawn, one step: " + error);
        if (!key) return 1;
        main_id = key->id;
        check(world.active_choice() == key && world.find(*key)->name == "Contact line 1", "chosen and named: " + world.find(*key)->name);
        const auto after = bytes();
        check(!world.unsaved().empty(), "an edit not saved, for whoever asks before the project is closed");
        world.undo().undo();
        check(bytes() == before, "undone: the scene as it was, to the byte");
        world.undo().redo();
        check(bytes() == after, "redone: as it was made, to the byte");
        main_masts = line_of(*key)->supports;
        check(main_masts.size() >= 16 && main_masts.size() <= 19, "as few masts as the longest spans allow: " + std::to_string(main_masts.size()));
        check(std::abs(main_masts.front().place.z - 5.0) < 0.01 && std::abs(main_masts.back().place.z - 1000.0) < 0.01, "from the start to the end");
        for (std::size_t i = 0; i < main_masts.size(); ++i) {
            const auto& m = main_masts[i];
            const auto name = "mast " + std::to_string(i + 1) + " at " + text(m.place.z);
            check(m.place.z < 400.0 || m.place.z > 410.0, name + ": not on the turnout");
            check(std::abs(m.place.z - 700.0) >= 8.0 - 1e-6, name + ": not by the crossing");
            const bool platform = m.place.z > 97.0 && m.place.z < 163.0 && mast_x(m) < 0.0;
            check(m.away >= (platform ? track::catenary_behind_platform : track::catenary_away_least) - 1e-6, name + ": clear of the track, " + text(m.away));
            // The siding's axis runs 8 m off: a mast on the right clears it.
            if (m.place.z > 520.0 && m.place.z < 700.0) check(std::abs(mast_x(m) - 8.0) > track::catenary_away_least, name + ": clear of the siding");
            if (i > 0) check(m.place.z - main_masts[i - 1].place.z <= track::catenary_span_straight + 0.01, name + ": no span longer than on the straight");
        }
        check(main_masts.front().away >= track::catenary_anchor_away - 1e-6 && main_masts.back().away >= track::catenary_anchor_away - 1e-6,
              "the anchor masts a little farther off");
        // Wherever it starts: none on the turnout, none by the crossing.
        for (double start = 5.0; start < 70.0; start += 3.0) {
            const auto shifted = lines.lay(spot(0.0, start), spot(0.0, start + 700.0), {});
            check(shifted.ok() && shifted.blocked.empty() && shifted.too_long.empty(), "laid from " + text(start));
            for (const auto& m : shifted.supports)
                check((m.place.z < 400.01 || m.place.z > 409.99) && std::abs(m.place.z - 700.0) >= 8.0 - 1e-6, "from " + text(start) + ": a mast at " + text(m.place.z));
        }
        // Along the platform's side: behind it.
        {
            CatenarySettings left;
            left.side = CatenarySide::left;
            left.span = 40.0;
            const auto laid_left = lines.lay(spot(0.0, 5.0), spot(0.0, 300.0), left);
            std::size_t behind = 0;
            for (const auto& m : laid_left.supports)
                if (m.place.z > 100.0 && m.place.z < 160.0) behind += m.side == TrackSide::left && m.away >= track::catenary_behind_platform - 1e-6;
            check(laid_left.ok() && behind >= 1, "by a platform: behind it");
            check(std::none_of(laid_left.supports.begin(), laid_left.supports.end(),
                               [](const auto& m) { return m.place.z > 100.0 && m.place.z < 160.0 && m.away < track::catenary_behind_platform - 1e-6; }),
                  "none on it");
        }

        // Two tracks: each stretch on its own outer side; the middle one of
        // three: no room, nothing made.
        const auto west = lines.draw(spot(200.0, 5.0), spot(200.0, 595.0), {}, {}, error);
        const auto east = lines.draw(spot(204.1, 5.0), spot(204.1, 595.0), {}, {}, error);
        check(west && east, "the double track's two lines: " + error);
        for (const auto& m : line_of(*west)->supports) check(mast_x(m) < 200.0, "the west one's masts west of it");
        for (const auto& m : line_of(*east)->supports) check(mast_x(m) > 204.1, "the east one's masts east of it");
        steps = world.undo().size();
        check(!lines.draw(spot(404.1, 5.0), spot(404.1, 595.0), {}, {}, error) && error.find("Tracks on both sides") == 0 && world.undo().size() == steps,
              "between two tracks: refused, " + error);
        check(!lines.draw(spot(0.0, 5.0), spot(200.0, 595.0), {}, {}, error) && error.find("No way") == 0, "to a track apart: refused, " + error);
        check(!lines.draw(spot(0.0, 5.0), spot(0.0, 40.0), {}, {}, error) && error.find("Too short") == 0, "35 m: refused, " + error);

        // Its settings: shorter spans lay it again, another current does not.
        steps = world.undo().size();
        const auto drawn = bytes();
        auto settings = catenary_settings(*line_of(*key));
        settings.span = 40.0;
        check(lines.set_settings(*key, settings).empty() && world.undo().size() == steps + 1, "a shorter span: one step");
        const auto& shorter = line_of(*key)->supports;
        bool within = shorter.size() > main_masts.size();
        for (std::size_t i = 1; i < shorter.size(); ++i) within = within && shorter[i].place.z - shorter[i - 1].place.z <= 40.01;
        check(within, "no span over 40 m: " + std::to_string(shorter.size()) + " masts");
        world.undo().undo();
        check(bytes() == drawn && line_of(*key)->supports == main_masts && line_of(*key)->span == 0.0, "undone");
        settings = catenary_settings(*line_of(*key));
        settings.current = track::CatenaryCurrent::direct;
        check(lines.set_settings(*key, settings).empty() && line_of(*key)->supports == main_masts, "another current: the masts stay");
        world.undo().undo();

        // A mast moved by hand: it alone, kept when the masts are placed
        // again, let go after.
        steps = world.undo().size();
        const auto moved_to = main_masts[4].place.z + 6.0;
        check(lines.move_mast(*key, 4, {2.0, 100.0, moved_to}).empty() && world.undo().size() == steps + 1, "a mast moved: one step");
        {
            const auto now = line_of(*key)->supports;
            auto others = now;
            others[4] = main_masts[4];
            check(std::abs(now[4].place.z - moved_to) < 0.01 && now[4].held && others == main_masts, "that mast alone, 6 m on");
            check(lines.lay_again(*key).empty(), "placed again");
            const auto& again = line_of(*key)->supports;
            check(std::any_of(again.begin(), again.end(), [&](const auto& m) { return m.held && std::abs(m.place.z - moved_to) < 0.01; }), "the one put by hand stays");
            const auto held = static_cast<std::size_t>(std::find_if(again.begin(), again.end(), [](const auto& m) { return m.held; }) - again.begin());
            check(lines.free_mast(*key, held).empty() && line_of(*key)->supports == main_masts, "let go: where they were");
        }
        while (world.undo().size() > steps) world.undo().undo();
        check(lines.move_mast(*key, 4, {0.0, 100.0, 2000.0}).empty() && line_of(*key)->supports[4].place.z < main_masts[5].place.z - 4.9, "not past its neighbour");
        world.undo().undo();

        // Its end moved: laid again, the rest of the scene as it was.
        check(lines.set_ends(*key, spot(0.0, 5.0), spot(0.0, 500.0)).empty() && std::abs(line_of(*key)->supports.back().place.z - 500.0) < 0.01, "its end at 500 m");
        world.undo().undo();
        check(bytes() == drawn && line_of(*key)->supports == main_masts, "undone");

        // The rails moved: the masts with them; taken away: told.
        const auto line_issues = [&] {
            (void)tools.problems().check();
            std::vector<std::string> out_;
            for (const auto* issue : tools.problems().issues())
                if (issue->kind == track::TrackIssueKind::catenary) out_.push_back(track::track_issue_message(*issue));
            return out_;
        };
        const auto first_of = [](const std::vector<std::string>& all) { return all.empty() ? std::string("none") : all.front(); };
        check(line_issues().empty(), "no problem with the lines: " + first_of(line_issues()));
        {
            const auto id = line_of(*west)->supports[2].track.id;
            const ObjectKey rail{SceneKey::track_scene(), id};
            const auto was = line_of(*west)->supports[2].place;
            const auto scene_before = bytes();
            world.touch(rail);
            world.find(rail)->transform().position += glm::dvec3(-1.5, 2.0, 0.0);
            world.changed(rail.scene);
            world.commit("Move");
            const auto now = line_of(*west)->supports[2].place;
            check(glm::length(now - was - glm::dvec3(-1.5, 2.0, 0.0)) < 0.002, "the rails moved: the mast on them with them");
            world.undo().undo();
            check(bytes() == scene_before, "undone to the byte");
        }
        {
            const ObjectKey rail{SceneKey::track_scene(), main_masts[4].track.id};
            world.destroy(std::span(&rail, 1));
            const auto issues = line_issues();
            check(std::any_of(issues.begin(), issues.end(), [](const auto& i) { return i.find("no rails") != std::string::npos && i.find("Contact line") == 0; }),
                  "the rails under its masts gone: told, " + first_of(issues));
            world.undo().undo();
            check(line_issues().empty(), "back with the undo");
        }
        // A mast to the other track's side; a span too long.
        check(lines.set_mast(*west, 3, TrackSide::right, 3.1).empty(), "a mast to the other side");
        check(first_of(line_issues()).find("m from a track, 3.1 m at least") != std::string::npos, "in the other track's clearance: " + first_of(line_issues()));
        world.undo().undo();
        check(lines.move_mast(*west, 3, {200.0, 100.0, line_of(*west)->supports[3].place.z + 30.0}).empty()
                  && first_of(line_issues()).find("65 m at most there") != std::string::npos,
              "a span too long: " + first_of(line_issues()));
        world.undo().undo();

        // The MCP tools: list, draw, change, a mast, refuse.
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        objects.add_tools(endpoint);
        bool failed = false;
        auto answer = core::json5::parse(call_tool(endpoint, "contact_lines", "{}", &failed));
        const auto* list = answer.ok() ? answer.value->find("lines") : nullptr;
        check(!failed && list && list->items.size() == 3 && number(&list->items[0], "masts") == static_cast<double>(main_masts.size())
                  && std::abs(number(&list->items[0], "length_m") - 995.0) < 0.1 && list->items[0].find("problems")->items.empty(),
              "contact_lines: the three");
        steps = world.undo().size();
        answer = core::json5::parse(call_tool(endpoint, "contact_line_draw",
                                              R"({"start":{"tile_x":0,"tile_z":0,"x":400,"z":5},"end":{"tile_x":0,"tile_z":0,"x":400,"z":500},"name":"By MCP","current":"direct","height":6})",
                                              &failed));
        const auto id = static_cast<scene::ObjectId>(answer.ok() ? number(&*answer.value, "id") : 0.0);
        const ObjectKey mcp_key{SceneKey::track_scene(), id};
        check(!failed && line_of(mcp_key) && world.undo().size() == steps + 1 && line_of(mcp_key)->height == 6.0 && line_of(mcp_key)->current == track::CatenaryCurrent::direct
                  && world.find(mcp_key)->name == "By MCP" && answer.value->find("masts_list")->items.size() == line_of(mcp_key)->supports.size(),
              "contact_line_draw: one step, its settings, its masts in the answer");
        const auto mcp_id = std::to_string(id);
        answer = core::json5::parse(call_tool(endpoint, "contact_line_edit", R"({"id":)" + mcp_id + R"(,"end":{"tile_x":0,"tile_z":0,"x":400,"z":300},"name":"Shorter"})", &failed));
        check(!failed && line_of(mcp_key)->supports.back().place.z < 300.01 && world.find(mcp_key)->name == "Shorter" && line_of(mcp_key)->height == 6.0,
              "contact_line_edit: its end and its name");
        const auto third = line_of(mcp_key)->supports[2].place.z;
        call_tool(endpoint, "contact_line_mast", R"({"id":)" + mcp_id + R"(,"mast":3,"place":{"tile_x":0,"tile_z":0,"x":400,"z":)" + std::to_string(third - 5.0) + R"(},"away":3.5})", &failed);
        check(!failed && std::abs(line_of(mcp_key)->supports[2].place.z - (third - 5.0)) < 0.01 && line_of(mcp_key)->supports[2].away == 3.5 && line_of(mcp_key)->supports[2].held,
              "contact_line_mast: moved, farther off, held");
        const auto said = call_tool(endpoint, "contact_line_draw", R"({"start":{"tile_x":0,"tile_z":0,"x":404.1,"z":5},"end":{"tile_x":0,"tile_z":0,"x":404.1,"z":500}})", &failed);
        check(failed && said.find("Tracks on both sides") == 0, "no room: refused with why, " + said);
        while (world.undo().size() > steps) world.undo().undo();
        check(!line_of(mcp_key), "all undone");

        // With the mouse in the picture: a click, a click, an end and a mast
        // dragged, Esc.
        {
            ImGui::CreateContext();
            ImGui::GetIO().IniFilename = nullptr;
            if (!pictures.empty()) {
                fs::create_directories(pictures);
                ui::set_ui_language(ui::UiLanguage::russian);
                ui::load_fonts();
            }
            unsigned char* pixels = nullptr;
            int width = 0, height = 0;
            ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            Hand hand{.tools = tools, .objects = objects, .tf = tf};
            frame.edit_camera = camera_at({385.0f, 118.0f, -25.0f}, {402.0f, 100.0f, 90.0f}, hand.size.x / hand.size.y);
            const auto shot = [&](const char* name) {
                if (!pictures.empty()) check(openrts::tests::write_imgui_picture(pictures / name, IM_COL32(150, 170, 190, 255)), name);
            };
            const auto on_rail = [&](const double z) { return hand.pixel({400.0, 100.0, z}); };
            objects.placing = TrackPlacing::catenary;
            world.choose_none();
            hand.step(3);
            steps = world.undo().size();
            const auto was = bytes();
            hand.move(on_rail(20.0));
            check(!lines.status().empty() && lines.has_mouse(), "over the rails: told what a click does");
            hand.click(on_rail(20.0));
            hand.move(on_rail(400.0));
            shot("1_preview.png");
            const auto offered = lines.status();
            check(offered.find(ui::tr("Click: the line's end.")) != std::string::npos && world.undo().size() == steps && bytes() == was,
                  "the stretch shown, not made yet: " + offered);
            check(objects.escape(), "Esc takes the start back");
            hand.click(on_rail(300.0));
            check(world.undo().size() == steps && !lines.chosen(), "a click after it is a start again");
            check(objects.escape(), "taken back too");
            // Ctrl+Z and Ctrl+Y (the host's line_key); another tool between.
            check(lines.line_key(true) && lines.line_key(true) && lines.line_key(false) && !lines.line_key(false),
                  "the start put again, once; taken back; then the key is the project's");
            hand.click(on_rail(300.0));
            hand.tf.tool = Tool::select;
            hand.step(3);
            check(!lines.line_key(false) && !lines.line_key(true), "with another tool the keys are not the line's");
            hand.tf.tool = Tool::track_objects;
            objects.placing = TrackPlacing::signal;
            hand.step(3);
            objects.placing = TrackPlacing::catenary;
            hand.step(3);
            check(lines.line_key(false) && !lines.line_key(false), "the start waited for its tool");
            // The rails under it deleted meanwhile.
            const auto rails = objects.track_place({400.0, 100.0, 150.0}, 5.0);
            hand.click(on_rail(150.0));
            hand.tf.tool = Tool::select;
            hand.step(3);
            const ObjectKey under{SceneKey::track_scene(), rails ? rails->track : 0};
            world.destroy(std::span(&under, 1));
            hand.tf.tool = Tool::track_objects;
            const int toasts = ui::look::toast_count();
            hand.move({5.0f, 5.0f});
            check(rails && ui::look::toast_count() == toasts + 1 && !lines.line_key(false), "its rails gone: the start too, told");
            world.undo().undo();
            world.choose_none();
            hand.step(3);
            check(world.undo().size() == steps && bytes() == was, "the rails back");
            hand.click(on_rail(20.0));
            hand.click(on_rail(400.0));
            const auto drawn_key = lines.chosen();
            check(drawn_key && world.undo().size() == steps + 1, "two clicks: a stretch, one step, chosen");
            if (drawn_key) {
                const auto* line = line_of(*drawn_key);
                const double first_z = line->supports.front().place.z, last_z = line->supports.back().place.z;
                check(std::abs(first_z - 20.0) < 1.0 && std::abs(last_z - 400.0) < 10.0, "from the first click to the second: " + text(first_z) + " " + text(last_z));
                hand.move({5.0f, 5.0f});
                shot("2_chosen.png");
                // Its end along the rails.
                hand.take(on_rail(last_z), on_rail(250.0));
                shot("3_end.png");
                check(world.undo().size() == steps + 1, "an end held: no step yet");
                hand.button(false);
                hand.step();
                check(world.undo().size() == steps + 2 && std::abs(line_of(*drawn_key)->supports.back().place.z - 250.0) < 3.0,
                      "its end dragged: one step, " + text(line_of(*drawn_key)->supports.back().place.z));
                // A mast along the track; then a click on one.
                const auto masts = line_of(*drawn_key)->supports;
                const auto foot = [&](const CatenarySupport& m) { return hand.pixel({mast_x(m), 102.0, m.place.z}); };
                auto to = hand.pixel({mast_x(masts[1]), 100.0, masts[1].place.z + 8.0});
                hand.take(foot(masts[1]), to);
                shot("4_mast.png");
                hand.button(false);
                hand.step();
                {
                    const auto& now = line_of(*drawn_key)->supports;
                    check(world.undo().size() == steps + 3 && now[1].held && std::abs(now[1].place.z - masts[1].place.z - 8.0) < 2.0 && now[2] == masts[2],
                          "a mast dragged: it alone, one step, " + text(now[1].place.z - masts[1].place.z));
                    hand.step(40); // long past the drag: no double click
                    hand.click(foot(now[2]));
                    hand.move({5.0f, 5.0f});
                    check(world.undo().size() == steps + 3, "a click on a mast chooses it");
                }
                hand.window.y = 900.0f;
                hand.size.y = 900.0f;
                frame.edit_camera.aspect = hand.size.x / hand.size.y;
                hand.step(3);
                shot("5_window.png");
                check(objects.escape(), "Esc lets the mast go first");
                // Chosen with another tool on: shown along its wires.
                const auto drawn = [&] {
                    int points = 0;
                    for (const auto* list : ImGui::GetDrawData()->CmdLists)
                        if (list->_OwnerName && std::string_view(list->_OwnerName) == "picture") points += list->VtxBuffer.Size;
                    return points;
                };
                hand.tf.tool = Tool::select;
                hand.step(3);
                const int with = drawn();
                world.choose_none();
                hand.step(3);
                const int without = drawn();
                check(with > without + 200, "seen whole with the Select tool: " + std::to_string(with) + " points, " + std::to_string(without) + " without it");
                hand.tf.tool = Tool::track_objects;
                hand.step(3);
                const int bare = drawn();
                world.choose(std::array{*drawn_key});
                hand.step(3);
                objects.placing = TrackPlacing::signal;
                hand.step(3);
                check(drawn() > bare + 200, "and while a signal is to be placed: " + std::to_string(drawn()) + ", " + std::to_string(bare));
                objects.placing = TrackPlacing::catenary;
                hand.step(3);
                check(lines.chosen() == drawn_key, "chosen again");
                // Esc while an end is held: as it was.
                const auto kept = bytes();
                hand.take(on_rail(line_of(*drawn_key)->supports.back().place.z), on_rail(150.0));
                check(objects.escape(), "Esc drops what is held");
                hand.button(false);
                hand.step();
                check(bytes() == kept, "nothing changed");
                hand.step(40);
                hand.take(on_rail(line_of(*drawn_key)->supports.back().place.z), on_rail(150.0));
                check(lines.line_key(true) && lines.line_key(false), "Ctrl+Z drops it too, Ctrl+Y waits");
                hand.button(false);
                hand.step();
                check(bytes() == kept, "still as it was");
            }
            while (world.undo().size() > steps) world.undo().undo();
            check(bytes() == was, "all undone, to the byte");
            // Between two tracks: told, nothing made.
            world.choose_none();
            hand.step(40);
            hand.click(hand.pixel({404.1, 100.0, 20.0}));
            hand.click(hand.pixel({404.1, 100.0, 300.0}));
            check(!lines.chosen() && world.undo().size() == steps, "between two tracks: nothing made");
            shot("6_no_room.png");
            check(objects.escape(), "its start still there, taken back");
            ImGui::DestroyContext();
            ui::set_ui_language(ui::UiLanguage::english);
        }

        // The settings kept with the editor's.
        lines.next.span = 45.0;
        lines.next.current = track::CatenaryCurrent::direct;
        objects.placing = TrackPlacing::catenary;
        TrackObjectTools other(tools);
        other.load_settings(objects.settings_json());
        check(other.placing == TrackPlacing::catenary && other.contact_lines().next == lines.next, "the settings read again");

        check(world.save(error), "saved: " + error);
    }

    // Read again: the same; built: the electrification as the game reads it.
    {
        World world;
        check(world.attach(*made, content, error), "attached again: " + error);
        const auto* scene = world.scene(SceneKey::track_scene());
        const auto* object = scene ? scene->find(main_id) : nullptr;
        const auto* line = object ? object->get<track::TrackCatenary>() : nullptr;
        check(line && line->supports == main_masts, "read again as it was saved");
    }
    const auto build = [&] {
        const auto result = project::build_project(*made, build_options);
        std::string messages;
        for (const auto& source : result.sources) messages += source.message;
        check(result.ok() && result.failed == 0, "built: " + result.error + messages);
        return messages;
    };
    const auto electrification = [&](std::shared_ptr<simulation::TrackNetwork>& network) {
        core::Vfs reopened;
        const auto route = *core::VirtualPath::parse("ROUTES/Wires_test");
        reopened.mount_directory(out, {.mount_point = route});
        reopened.build_index();
        auto sections = formats::parse_track_sections(read(installation / "GLOBAL" / "tsection.dat"));
        if (const auto own = formats::parse_track_sections(read(out / "tsection.dat")); own.ok()) sections.merge(own);
        network = std::make_shared<simulation::TrackNetwork>(formats::parse_track_database(read(out / "Wires_test.tdb")), std::move(sections));
        return simulation::Electrification::load(reopened, route, *network);
    };
    auto messages = build();
    check(messages.find("contact line") == std::string::npos, "no note: " + messages);
    {
        std::shared_ptr<simulation::TrackNetwork> network;
        const auto line = electrification(network);
        check(line->mode() == simulation::Electrification::Mode::sections && line->data().error.empty() && line->data().database.sections.size() == 3
                  && line->data().types.substations.size() == 3,
              "the three stretches are its sections: " + line->data().error);
        const auto volts = [&](const double x, const double z) {
            const auto place = network->locate({.x = x, .y = 100.0, .z = z}, 2.0);
            check(place.has_value(), "track in the game at " + text(x) + ", " + text(z));
            return place ? line->at(place->node, place->offset, {.x = x, .y = 100.0, .z = z}, nullptr).supply : simulation::LineSupply{.voltage = -1.0f};
        };
        check(volts(0.0, 50.0).voltage == 27500.0f && volts(0.0, 50.0).frequency == 50.0f, "25 kV under the wire");
        check(volts(0.0, 390.0).voltage == 27500.0f && volts(0.0, 406.0).voltage == 27500.0f && volts(0.0, 995.0).voltage == 27500.0f, "through the turnout, to its end");
        check(volts(0.0, 2.0).voltage == 0.0f && volts(0.0, 1006.0).voltage == 0.0f, "none past its ends");
        // The files say it too: no section before the first mast and past the last.
        const auto sections_at = [&](const double z) {
            const auto place = network->locate({.x = 0.0, .y = 100.0, .z = z}, 2.0);
            for (const auto& node : line->data().database.nodes)
                if (place && node.node == place->node) return node.electricity;
            return std::vector<formats::ElectricityPiece>{};
        };
        const auto ends = sections_at(2.0), others = sections_at(1006.0);
        const auto none_at_an_end = [](const std::vector<formats::ElectricityPiece>& pieces) {
            return pieces.size() >= 2 && (pieces.front().section == 0 || pieces.back().section == 0);
        };
        check(none_at_an_end(ends) && none_at_an_end(others), "no section named there");
        check(volts(8.0, 650.0).voltage == 0.0f && volts(400.0, 300.0).voltage == 0.0f, "none over the siding and a track without a line");
        check(volts(200.0, 300.0).voltage == 27500.0f && volts(204.1, 300.0).voltage == 27500.0f, "over both tracks of two");
    }
    // The project's own files stay; a route marked Electrified keeps its
    // whole line live.
    write(made->content() / "own.electrodb", "SIMRTS@@@@@@@@@@JINX0D1e______\r\n");
    messages = build();
    check(messages.find("the project has own.electrodb") != std::string::npos && !fs::exists(out / "Wires_test.electrotype") && !fs::exists(out / "Wires_test.electrodb"),
          "the project's own electrification: none written, told: " + messages);
    fs::remove(made->content() / "own.electrodb");
    build();
    check(fs::exists(out / "Wires_test.electrodb"), "written again without it");
    {
        const auto file = made->scenes() / "route.scene.json5";
        auto route = read(file);
        const auto place = route.find("electrified: false");
        check(place != std::string::npos, "the route's scene has the mark");
        if (place != std::string::npos) route.replace(place, 18, "electrified: true");
        write(file, route);
        messages = build();
        check(messages.find("marked Electrified") != std::string::npos && !fs::exists(out / "Wires_test.electrodb"), "a route live all over: none written, told: " + messages);
    }

    if (failures == 0) std::cout << "editor contact lines: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
