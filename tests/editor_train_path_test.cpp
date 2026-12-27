// The map editor's train paths (docs/editor.md stage 5, "Train paths"): a
// path drawn on the track scene's rails with its switches, named by the
// stations at its ends; a turn back put in past a switch; no way: where it
// breaks and why; its points moved, turned round, the way back beside it;
// each a step undone and redone; rails gone from under it told by the
// Problems list and back with the undo; saved and read again; the build's
// .pat read back runs over the same rails; the project's own .pat files
// left as they are; the MCP tools. Where the editor's Play puts the train
// (play_start.hpp).

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <openrts/assets/route_content.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/formats/train_path.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/move.hpp>
#include <openrts/project/project.hpp>
#include <openrts/project/train_paths.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/train_paths.hpp>
#include <openrts/ui/text.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include "play_start.hpp"
#include "track_object_tools.hpp"
#include "track_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
using track::TrainPathPoint;
using track::TrainPathPointKind;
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

// GLOBAL's tsection.dat: a straight of 25 m (shape 1), a turnout of a 10 m
// straight and a 5 degree arc of 300 m to the right (shape 7).
constexpr const char* sections_text =
    "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackSections ( 3\r\n"
    "\tTrackSection ( 1 SectionSize ( 1.5 25 ) )\r\n"
    "\tTrackSection ( 2 SectionSize ( 1.5 10 ) )\r\n"
    "\tTrackSection ( 3 SectionSize ( 1.5 26.18 ) SectionCurve ( 300 5 ) )\r\n)\r\n"
    "TrackShapes ( 2\r\n"
    "\tTrackShape ( 1 FileName ( A1t25mStrt.s ) NumPaths ( 1 ) SectionIdx ( 1 0 0 0 0 1 ) )\r\n"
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

glm::dvec3 metres(const simulation::TrackPoint& p) {
    return {p.tile_x * simulation::tile_size + p.x, p.y, p.tile_z * simulation::tile_size + p.z};
}

// A route's places every 5 m, its runs one after another.
std::vector<glm::dvec3> places_of(const simulation::TrackNetwork& network, const simulation::TrainRoute& route) {
    std::vector<glm::dvec3> out;
    for (const auto& leg : route.legs)
        for (double d = 0.0; d <= leg.length(); d += 5.0)
            if (const auto place = leg.at(d))
                if (const auto p = network.point(place->node, place->offset)) out.push_back(metres(*p));
    return out;
}

double furthest(const std::vector<glm::dvec3>& a, const std::vector<glm::dvec3>& b) {
    double out = a.size() == b.size() ? 0.0 : 1e9;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) out = (std::max)(out, glm::length(a[i] - b[i]));
    return out;
}

} // namespace

int main() {
    ui::set_ui_language(ui::UiLanguage::english);
    const auto work = fs::temp_directory_path() / "openrts-editor-train-path-test";
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string error;
    const auto installation = work / "inst";
    write(installation / "GLOBAL" / "tsection.dat", sections_text);
    const auto made = project::create_project(work / "p", "Paths", "Paths_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return 1;
    write(made->content() / "Paths_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Paths_test ) )\n");
    // The project's own path file: no path of the scene takes its name.
    const std::string own_bytes = "SIMISA@@@@@@@@@@JINX0P0t______\r\n\r\nSerial ( 1 )\r\n";
    write(made->content() / "PATHS" / "depot.pat", own_bytes);
    const auto out = installation / "ROUTES_OPENRTS" / "Paths_test";
    const project::BuildOptions build_options{.installation = installation, .output = out, .jobs = 2, .version = "test"};
    const auto built = project::build_project(*made, build_options);
    check(built.ok(), "the project builds: " + built.error);
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Paths_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Paths_test"));

    scene::ObjectId main_id = 0;
    std::vector<TrainPathPoint> main_points;
    {
        World world;
        check(world.attach(*made, content, error) && world.active(), "the world attaches: " + error);
        FrameState frame;
        frame.route_content = content;
        const Bridge bridge;
        TrackTools tools;
        tools.set_sections(std::make_shared<formats::TrackSectionLibrary>(formats::parse_track_sections(sections_text)));
        TrackObjectTools objects(tools);
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track_objects,
                            .installation = installation, .output = out};
        tools.update(tf);
        objects.update(tf);
        auto& paths = objects.train_paths();

        // A station's main track with a turnout at its north end to a
        // siding, one more turnout on, a track off it; a piece on its own.
        const auto& straight = *tools.library_piece(1);
        const auto& points = *tools.library_piece(7);
        std::vector<scene::ObjectId> laid;
        const auto lay = [&](const TrackLibraryPiece& piece, const double x, const double z) {
            const auto done = tools.lay_piece(piece, track::piece_at({x, 100.0, z}, 0.0), "Lay");
            check(done.object.has_value(), "laid at " + std::to_string(z) + ": " + done.error);
            return done.object ? done.object->id : 0;
        };
        for (int i = 0; i < 8; ++i) laid.push_back(lay(straight, 0.0, 25.0 * i));
        const auto first_switch = lay(points, 0.0, 200.0);
        for (int i = 0; i < 8; ++i) laid.push_back(lay(straight, 0.0, 210.0 + 25.0 * i));
        const auto second_switch = lay(points, 0.0, 410.0);
        for (int i = 0; i < 4; ++i) laid.push_back(lay(straight, 0.0, 420.0 + 25.0 * i));
        const auto apart = lay(straight, 100.0, 0.0);
        const auto heel_of = [&](const scene::ObjectId object) -> std::optional<track::MagnetTarget> {
            for (const auto& c : tools.connectors())
                if (c.object == object && c.index == points.piece->paths[1].to) return track::MagnetTarget{c.connector, object, c.index};
            return std::nullopt;
        };
        const auto siding = tools.draw_alignment(heel_of(first_switch), std::vector<glm::dvec3>{{8.0, 100.0, 290.0}, {8.0, 100.0, 400.0}}, std::nullopt, "Draw");
        const auto off = tools.draw_alignment(heel_of(second_switch), std::vector<glm::dvec3>{{20.0, 100.0, 520.0}, {60.0, 100.0, 700.0}}, std::nullopt, "Draw");
        check(siding.object && off.object, "the siding and the track off drawn: " + siding.error + off.error);
        if (!siding.object || !off.object) return 1;
        const auto place_span = [&](const double x, const double z, const SpanSpec& spec) {
            std::string why;
            const auto at = objects.placing_at({x, 100.0, z}, 25.0);
            check(at && objects.place_span(*at, spec, {}, why), "a span placed: " + why);
        };
        place_span(-3.0, 100.0, {.name = "1", .station = "North", .length = 60.0});
        place_span(63.0, 690.0, {.siding = true, .name = "Yard", .length = 80.0});
        const auto point = [&](const double x, const double z, const TrainPathPointKind kind = TrainPathPointKind::through) {
            const auto at = objects.track_place({x, 100.0, z}, 5.0);
            check(at.has_value(), "track at " + std::to_string(x) + ", " + std::to_string(z));
            return at ? track::train_path_point(*at, kind) : TrainPathPoint{};
        };

        // From the platform over both turnouts to the track off: named by
        // the platform's station and the siding, one step.
        auto steps = world.undo().size();
        const auto key = paths.draw({point(0.0, 60.0), point(60.0, 695.0)}, {}, "Draw a path", error);
        check(key && world.undo().size() == steps + 1 && world.undo().undo_name() == "Draw a path", "a path drawn, one step: " + error);
        if (!key) return 1;
        main_id = key->id;
        const auto path_of = [&](const ObjectKey& k) {
            const auto* o = world.find(k);
            return o ? o->get<track::TrackTrainPath>() : nullptr;
        };
        check(world.find(*key)->name == "North \xe2\x80\x94 Yard" && path_of(*key)->start_name == "North" && path_of(*key)->end_name == "Yard",
              "named by the stations at its ends: " + world.find(*key)->name);
        check(path_of(*key)->file == "north_yard", "its file: " + path_of(*key)->file);
        check(world.active_choice() == key, "and chosen");
        const auto* way = paths.way(*key);
        check(way && way->ok() && way->route.legs.size() == 1, "it has a way: " + (way && way->problem ? train_path_problem_text(*way->problem) : std::string()));
        if (!way || !way->ok()) return 1;
        check(way->length > 635.0 && way->length < 660.0, "of its rails' length: " + std::to_string(way->length));
        check(way->switches.size() == 2 && way->switches[0].object == first_switch && way->switches[0].facing && !way->switches[0].diverging
                  && way->switches[1].object == second_switch && way->switches[1].facing && way->switches[1].diverging,
              "over both turnouts, straight through the first, off the second");
        check(way->switches.size() == 2 && std::abs(way->switches[0].distance - 140.0) < 0.1 && std::abs(way->switches[0].position.z - 200.0) < 0.01,
              "the first 140 m on, its place the toe");
        check(train_path_way_text(*way).find("switches: 2, 1 of them diverging") != std::string::npos, "its line of text: " + train_path_way_text(*way));
        const auto finder = tools.built().path_finder(tf);
        const auto lines = finder ? finder->line(*way) : std::vector<std::vector<glm::dvec3>>{};
        check(lines.size() == 1 && lines[0].size() > 120 && glm::length(lines[0].front() - glm::dvec3(0.0, 100.0, 60.0)) < 0.02
                  && glm::length(lines[0].back() - way->places.back()) < 0.02,
              "its line from the start to the end");
        main_points = path_of(*key)->points;

        // A path's own steps leave the built track as it was.
        const auto generation = tools.built().generation();
        const auto siding_path = paths.draw({point(0.0, 10.0), point(8.0, 390.0)}, {.name = "To the siding"}, "Draw", error);
        check(siding_path && tools.built().get(tf) && tools.built().generation() == generation, "another path: the track not built again");
        way = siding_path ? paths.way(*siding_path) : nullptr;
        check(way && way->ok() && way->switches.size() == 1 && way->switches[0].diverging, "off the first turnout");
        check(way && track::train_path_file_stem("To the siding") == path_of(*siding_path)->file, "its file from its name: " + path_of(*siding_path)->file);

        // From the siding on north: past the turnout and back, the turn put in.
        const auto turning = paths.draw({point(8.0, 390.0), point(0.0, 500.0)}, {}, "Draw", error);
        way = turning ? paths.way(*turning) : nullptr;
        check(way && way->ok() && way->route.legs.size() == 2 && path_of(*turning)->points.size() == 3 && path_of(*turning)->points[1].kind == TrainPathPointKind::back,
              "a turn put in past the turnout: " + error);
        // Room for a train past the switch: 20 m short of the track's end here.
        check(way && way->places.size() == 3 && std::abs(way->places[1].z - 20.0) < 0.1,
              "past its toe with room for a train: " + (way && way->places.size() == 3 ? std::to_string(way->places[1].z) : std::string()));
        check(way && way->switches.size() == 3 && !way->switches[0].facing && way->switches[0].diverging && way->switches[1].facing && !way->switches[1].diverging,
              "the first turnout twice (off the siding, then straight), then the second");
        check(turning && world.find(*turning)->name == "North \xe2\x80\x94 Yard 2" && path_of(*turning)->file == "north_yard_2",
              "another way between the same stations: numbered, " + (turning ? world.find(*turning)->name + ", " + path_of(*turning)->file : std::string()));

        // No way: nothing made, where it breaks.
        steps = world.undo().size();
        auto refused = paths.draw({point(0.0, 10.0), point(100.0, 10.0)}, {}, "Draw", error);
        check(!refused && world.undo().size() == steps && error.find("a gap of 100 m") != std::string::npos, "a track apart: " + error);
        refused = paths.draw({point(0.0, 10.0), point(0.0, 10.2)}, {}, "Draw", error);
        check(!refused && error == "it ends where it starts", "both ends in one place: " + error);
        std::vector<TrainPathPoint> alone{point(0.0, 10.0), point(100.0, 10.0)};
        const auto broken = paths.complete(alone);
        check(broken.problem && broken.problem->kind == project::TrainPathProblem::Kind::gap && broken.problem->other && broken.problem->point == 1
                  && std::find(broken.problem->objects.begin(), broken.problem->objects.end(), apart) != broken.problem->objects.end(),
              "its place, the other end and the track there");

        // Its end moved, a point between: one step each; a change with no
        // way refused.
        steps = world.undo().size();
        auto moved = main_points;
        moved.back() = point(0.0, 500.0);
        check(paths.set_points(*key, moved, "Move").empty() && world.undo().size() == steps + 1, "its end moved");
        way = paths.way(*key);
        check(way && way->ok() && way->switches.size() == 2 && !way->switches[1].diverging, "straight through the second turnout now");
        moved.back() = point(100.0, 10.0);
        check(!paths.set_points(*key, moved, "Move").empty() && world.undo().size() == steps + 1 && paths.way(*key)->ok(), "onto the track apart: refused");
        moved = main_points;
        moved.insert(moved.begin() + 1, point(0.0, 300.0, TrainPathPointKind::wait));
        moved[1].wait = 90.0;
        check(paths.set_points(*key, moved, "Wait").empty() && paths.way(*key)->ok() && paths.way(*key)->places.size() == 3, "a point between where it waits");
        world.undo().undo();
        world.undo().undo();
        check(path_of(*key)->points == main_points && paths.way(*key)->ok(), "both undone");
        world.undo().redo();
        check(path_of(*key)->points.back() != main_points.back(), "and one redone");
        world.undo().undo();

        // Its names: one made of its ends' goes with them, one given stays.
        check(paths.set_words(*key, {world.find(*key)->name, "North", "Harbour"}, "Names").empty() && world.find(*key)->name == "North \xe2\x80\x94 Harbour",
              "the end named again: the name with it");
        check(paths.set_words(*key, {"Goods", "North", "Harbour"}, "Names").empty() && paths.set_words(*key, {"Goods", "North", "Yard"}, "Names").empty()
                  && world.find(*key)->name == "Goods",
              "its own name stays");
        world.undo().undo();
        world.undo().undo();
        world.undo().undo();
        check(!paths.set_file(*key, "a/b", "File").empty() && !paths.set_file(*key, "to_the_siding", "File").empty() && !paths.set_file(*key, "Depot", "File").empty(),
              "a bad file name, another path's, the project's own file's: refused");

        // Turned round in place and undone; the way back beside it.
        const auto there = finder->line(*paths.way(*key));
        check(paths.turn_round(*key, "Round").empty(), "turned round");
        way = paths.way(*key);
        check(way && way->ok() && std::abs(way->length - paths.way(*key)->length) < 1e-6 && world.find(*key)->name == "Yard \xe2\x80\x94 North"
                  && path_of(*key)->start_name == "Yard",
              "its ends and their names exchanged");
        auto back = finder->line(*way);
        check(back.size() == 1 && there.size() == 1 && glm::length(back[0].front() - there[0].back()) < 0.02 && glm::length(back[0].back() - there[0].front()) < 0.02,
              "from the end to the start");
        world.undo().undo();
        check(path_of(*key)->points == main_points && world.find(*key)->name == "North \xe2\x80\x94 Yard", "undone");
        const auto beside = paths.way_back(*key, {}, error);
        check(beside && *beside != *key && path_of(*key)->points == main_points && world.find(*beside)->name == "Yard \xe2\x80\x94 North"
                  && path_of(*beside)->file == "yard_north" && paths.way(*beside)->ok() && std::abs(paths.way(*beside)->length - paths.way(*key)->length) < 0.01,
              "the way back beside it: " + error);
        if (turning) {
            const auto length = paths.way(*turning)->length;
            check(paths.turn_round(*turning, "Round").empty() && paths.way(*turning)->ok() && std::abs(paths.way(*turning)->length - length) < 1.0,
                  "one that turns back turned round: over the same rails");
            world.undo().undo();
        }

        // A straight taken out of its way: broken there, a line of the
        // Problems list; back with the undo.
        const auto train_path_issues = [&] {
            (void)tools.problems().check();
            std::size_t count = 0;
            for (const auto* issue : tools.problems().issues()) count += issue->kind == track::TrackIssueKind::train_path;
            return count;
        };
        check(train_path_issues() == 0, "no problem with the paths");
        const ObjectKey middle{SceneKey::track_scene(), laid[5]}; // z 125 to 150
        world.destroy(std::span(&middle, 1));
        way = paths.way(*key);
        check(way && way->problem && way->problem->kind == project::TrainPathProblem::Kind::gap && train_path_problem_text(*way->problem).find("25") != std::string::npos,
              "a straight taken out: a gap of 25 m: " + (way && way->problem ? train_path_problem_text(*way->problem) : std::string()));
        check(way && way->problem && way->problem->other
                  && std::abs((std::min)(way->problem->position.z, way->problem->other->z) - 125.0) < 0.01
                  && std::abs((std::max)(way->problem->position.z, way->problem->other->z) - 150.0) < 0.01,
              "between its two ends");
        check(train_path_issues() >= 1, "told in the Problems list");
        const auto issues = tools.problems().issues();
        const auto told = std::find_if(issues.begin(), issues.end(), [&](const auto* i) { return i->kind == track::TrackIssueKind::train_path && i->objects.front() == key->id; });
        check(told != issues.end() && track::track_issue_message(**told).find("North") != std::string::npos,
              "with its name: " + (told != issues.end() ? track::track_issue_message(**told) : std::string()));
        world.undo().undo();
        check(paths.way(*key)->ok() && train_path_issues() == 0, "undone: the way back");
        // The rails under its start: told so, and taken again when new
        // rails lie there.
        const ObjectKey under{SceneKey::track_scene(), laid[2]}; // z 50 to 75
        world.destroy(std::span(&under, 1));
        way = paths.way(*key);
        check(way && way->problem && way->problem->kind == project::TrainPathProblem::Kind::rails_gone && train_path_problem_text(*way->problem) == "no rails under its start any more",
              "the rails under its start gone: " + (way && way->problem ? train_path_problem_text(*way->problem) : std::string()));
        const auto again = lay(straight, 0.0, 50.0);
        way = paths.way(*key);
        check(way && way->ok() && path_of(*key)->points.front().track.id == again, "new rails in their place: the path on them");
        world.undo().undo();
        world.undo().undo();
        check(paths.way(*key)->ok() && path_of(*key)->points == main_points, "both undone");

        // The Track objects tools' MCP: list, draw, change, turn, refuse.
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        objects.add_tools(endpoint);
        bool failed = false;
        auto answer = core::json5::parse(call_tool(endpoint, "train_paths", "{}", &failed));
        const auto* list = answer.ok() ? answer.value->find("paths") : nullptr;
        const auto* files = answer.ok() ? answer.value->find("files") : nullptr;
        check(!failed && list && list->items.size() == 4 && files && files->items.size() == 1 && files->items[0].string == "depot.pat",
              "train_paths: the four and the project's own file");
        check(list && !list->items.empty() && std::abs(number(&list->items[0], "length_m") - paths.way(*key)->length) < 0.01 && number(&list->items[0], "switches") == 2.0,
              "each with its way");
        steps = world.undo().size();
        answer = core::json5::parse(call_tool(endpoint, "train_path_draw",
                                              R"({"start":{"tile_x":0,"tile_z":0,"x":0.5,"z":10},"end":{"tile_x":0,"tile_z":0,"x":8,"z":390},)"
                                              R"("through":[{"tile_x":0,"tile_z":0,"x":0,"z":100,"kind":"wait","wait":30}],"name":"By MCP","file":"x"})",
                                              &failed));
        const auto id = static_cast<scene::ObjectId>(answer.ok() ? number(&*answer.value, "id") : 0.0);
        check(!failed && id && world.undo().size() == steps + 1 && answer.value->find("switches_passed") && answer.value->find("points")->items.size() == 3,
              "train_path_draw: one step, its way in the answer");
        const auto mcp_id = std::to_string(id);
        answer = core::json5::parse(call_tool(endpoint, "train_path_edit", R"({"id":)" + mcp_id + R"(,"through":[],"end_name":"The siding","file":"by_mcp_2"})", &failed));
        check(!failed && answer.ok() && answer.value->find("points")->items.size() == 2 && answer.value->find("end_name")->string == "The siding"
                  && answer.value->find("file")->string == "by_mcp_2.pat",
              "train_path_edit: its points, a name, its file");
        answer = core::json5::parse(call_tool(endpoint, "train_path_reverse", R"({"id":)" + mcp_id + R"(,"beside":true})", &failed));
        check(!failed && answer.ok() && number(&*answer.value, "id") != static_cast<double>(id) && answer.value->find("ok")->boolean, "train_path_reverse: the way back beside it");
        const auto said = call_tool(endpoint, "train_path_draw", R"({"start":{"tile_x":0,"tile_z":0,"x":0,"z":10},"end":{"tile_x":0,"tile_z":0,"x":100,"z":10}})", &failed);
        check(failed && said.find("a gap of") != std::string::npos, "no way: refused with why: " + said);
        call_tool(endpoint, "train_path_draw", R"({"start":{"tile_x":0,"tile_z":0,"x":500,"z":10},"end":{"tile_x":0,"tile_z":0,"x":100,"z":10}})", &failed);
        check(failed, "no track by the start: refused");
        while (world.undo().size() > steps && world.undo().undo_name() != "Lay" && !path_of({SceneKey::track_scene(), id}) == false) world.undo().undo();
        check(!path_of({SceneKey::track_scene(), id}), "undone");

        // Saved.
        check(world.save(error), "saved: " + error);
    }

    // Read again: the same paths. Built: each a .pat; the project's own
    // file carried over as it is.
    World world;
    check(world.attach(*made, content, error), "attached again: " + error);
    const auto* scene = world.scene(SceneKey::track_scene());
    const auto* object = scene ? scene->find(main_id) : nullptr;
    const auto* path = object ? object->get<track::TrackTrainPath>() : nullptr;
    check(path && path->points == main_points && path->file == "north_yard" && path->start_name == "North", "read again as it was saved");
    if (!path) return 1;
    const auto result = project::build_project(*made, build_options);
    std::string messages;
    for (const auto& source : result.sources) messages += " " + source.message;
    check(result.ok() && result.failed == 0, "built: " + result.error + messages);
    check(read(out / "PATHS" / "depot.pat") == own_bytes, "the project's own path file as it is");
    // (The route opened again after the build: its files listed anew.)
    core::Vfs reopened;
    reopened.mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Paths_test")});
    reopened.build_index();
    const auto read_paths = formats::load_train_paths(reopened, *core::VirtualPath::parse("ROUTES/Paths_test"));
    std::vector<std::string> names;
    const formats::TrainPath* north = nullptr;
    for (const auto& p : read_paths) {
        if (p.file == "depot") continue;
        check(p.ok(), p.file + " reads: " + p.error);
        names.push_back(p.file);
        if (p.file == "north_yard") north = &p;
    }
    std::string joined;
    for (const auto& name : names) joined += " " + name;
    check(names == std::vector<std::string>{"north_yard", "north_yard_2", "to_the_siding", "yard_north"}, "the four paths' files:" + joined);
    check(north && north->name == "North \xe2\x80\x94 Yard" && north->start == "North" && north->end == "Yard" && north->id == "north_yard", "its names in the file");

    // The way the game makes of the file runs over the same rails.
    auto sections = formats::parse_track_sections(read(installation / "GLOBAL" / "tsection.dat"));
    if (const auto own = formats::parse_track_sections(read(out / "tsection.dat")); own.ok()) sections.merge(own);
    auto database = formats::parse_track_database(read(out / "Paths_test.tdb"));
    check(database.ok(), "the route's track database reads: " + database.error);
    const simulation::TrackNetwork network(std::move(database), std::move(sections));
    const auto inputs = project::read_track_inputs(*made, installation, out);
    const auto built_again = project::build_project_track(*scene, inputs);
    const project::TrainPathFinder finder(project::built_track_network(inputs, built_again), built_again);
    const auto pieces = track::library_piece_source(inputs.sections, inputs.pieces);
    std::size_t compared = 0;
    for (const auto& found : project::find_train_paths(finder, *scene, pieces)) {
        const auto* of = scene->find(found.object)->get<track::TrackTrainPath>();
        const auto file = std::find_if(read_paths.begin(), read_paths.end(), [&](const auto& p) { return p.file == of->file; });
        if (!found.way.ok() || file == read_paths.end()) continue;
        const auto plan = simulation::plan_from_path(network, *file, &error);
        const auto route = plan ? simulation::build_route(network, *plan) : simulation::TrainRoute{};
        check(plan && route.ok(), of->file + ": the game finds its way: " + error + route.error);
        const auto far = furthest(places_of(finder.network(), found.way.route), places_of(network, route));
        check(route.legs.size() == found.way.route.legs.size() && far < 0.05, of->file + ": over the same rails, " + std::to_string(far) + " m apart at most");
        ++compared;
    }
    check(compared == 4, "all four compared: " + std::to_string(compared));

    // A path with no way: not written, the others are, the build's note says why.
    {
        const std::set<std::string> taken{"depot", "yard_north"};
        scene::Registry registry;
        scene::register_scene_components(registry);
        track::register_track_components(registry);
        auto copy = scene::load_scene(scene::save_scene(*scene), registry);
        auto* damaged = copy.scene ? copy.scene->find(main_id) : nullptr;
        if (damaged) damaged->get<track::TrackTrainPath>()->points.pop_back();
        const auto files = copy.scene ? project::train_path_files(*copy.scene, inputs, built_again, taken) : project::TrainPathFiles{};
        check(files.files.size() == 3 && files.notes.size() == 2 && files.notes[0].find("North") != std::string::npos
                  && files.notes[0].find("it has no end yet") != std::string::npos,
              "the damaged one told, not written: " + std::to_string(files.files.size()) + " " + (files.notes.empty() ? std::string() : files.notes[0]));
        check(std::any_of(files.files.begin(), files.files.end(), [](const auto& f) { return f.name == "yard_north_2.pat"; }), "a name the project's own file has: with a number");

        // Names in Cyrillic that differ in their letters' case: one file for
        // Windows, so the second has a number; a device's name is no file's.
        const std::string capital = "\xd0\x9f\xd1\x83\xd1\x82\xd1\x8c 2", small = "\xd0\xbf\xd1\x83\xd1\x82\xd1\x8c 2"; // Put', put' 2
        std::vector<track::TrackTrainPath*> made_paths;
        if (copy.scene)
            for (auto* object : copy.scene->ordered())
                if (auto* path = object->get<track::TrackTrainPath>(); path && object->id() != main_id) made_paths.push_back(path);
        check(made_paths.size() == 3, "three sound paths: " + std::to_string(made_paths.size()));
        if (made_paths.size() == 3) {
            made_paths[0]->file = capital;
            made_paths[1]->file = small;
            made_paths[2]->file = "con";
            check(track::free_train_path_file(*copy.scene, small) == small + "_2", "taken by one in capital letters");
            const auto written = project::train_path_files(*copy.scene, inputs, built_again, {});
            std::set<std::string> folded;
            std::string all;
            for (const auto& f : written.files) {
                folded.insert(core::fold_case(f.name));
                all += " " + f.name;
            }
            check(folded.size() == 3 && !folded.contains("con.pat"), "three files, none over another, none a device's:" + all);
        }
        check(project::why_not_train_path_file(capital).empty() && project::why_not_train_path_file("com10").empty(), "names a file can have");
        for (const char* name : {"con", "NUL", "aux.1", "com1", "LPT9", "a/b", "", "a."})
            check(!project::why_not_train_path_file(name).empty(), std::string("no file's name: ") + name);
        check(project::train_path_file_named("Con") == "con_path", "a name made of a device's: " + project::train_path_file_named("Con"));
    }

    // The project's own file renamed in Assets to the name of a path of the
    // scene: both are written, neither over the other.
    {
        const auto moved = project::plan_move(*made, {{"PATHS/depot.pat", "PATHS/yard_north.pat"}});
        check(moved.ok() && moved.changes.empty() && project::apply_move(*made, moved, error), "the own file renamed: " + moved.error + error);
        const auto again = project::build_project(*made, build_options);
        check(again.ok() && again.failed == 0 && read(out / "PATHS" / "yard_north.pat") == own_bytes && !fs::exists(out / "PATHS" / "depot.pat"),
              "it keeps the name it was given: " + again.error);
        const auto other = formats::parse_train_path(read(out / "PATHS" / "yard_north_2.pat"));
        check(other.ok() && other.start == "Yard" && fs::exists(out / "PATHS" / "north_yard.pat"), "the scene's path beside it, with a number: " + other.error);
    }

    // Play (editor/src/play_start.cpp): where its train goes.
    {
        FrameState frame;
        frame.route_content = content;
        // Looking north and down at the rails 250 m on, from 3 m beside them (the siding's are on the other side).
        frame.edit_camera = {.valid = true,
                             .view = glm::lookAt(glm::vec3(-3.0f, 130.0f, 200.0f), glm::vec3(-3.0f, 100.0f, 250.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
                             .eye = {-3.0f, 130.0f, 200.0f}};
        Bridge bridge;
        bridge.ground_under = [](float, float) {
            SurfaceHit hit;
            hit.place = {.tile_x = 0, .tile_z = 0, .x = -3.0, .y = 99.0, .z = 250.0};
            return std::optional(hit);
        };
        TrackTools tools;
        tools.set_sections(std::make_shared<formats::TrackSectionLibrary>(formats::parse_track_sections(sections_text)));
        TrackObjectTools objects(tools);
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track_objects,
                            .installation = installation, .output = out};
        tools.update(tf);
        objects.update(tf);
        int opened = 0;
        PlayStarter starter;
        const PlayFrame play{.frame = &frame, .bridge = &bridge, .world = &world, .track_objects = &objects, .save_build_open = [&](std::string&) {
                                 ++opened;
                                 return true;
                             }};
        const auto asked = [&](const bool here) {
            Commands commands;
            commands.play = true;
            commands.play_here = here;
            starter.prepare(play, commands);
            return commands;
        };
        using Kind = PlayStart::Kind;
        const ObjectKey main{SceneKey::track_scene(), main_id};
        world.choose_none();
        auto commands = asked(false);
        check(commands.play && commands.play_start.kind == Kind::as_is && commands.play_start.path.file == "north_yard" && opened == 0,
              "Play with nothing chosen: as the trains stand, none: on the scene's first path");
        world.choose(std::span(&main, 1));
        commands = asked(false);
        check(commands.play && commands.play_start.kind == Kind::path && commands.play_start.path.file == "north_yard" && !commands.play_start.path.nodes.empty(),
              "a train path chosen: on it");
        commands = asked(true);
        const auto& place = commands.play_start.place;
        check(commands.play && commands.play_start.kind == Kind::place && std::abs(place.x) < 0.1 && std::abs(place.z - 250.0) < 0.5 && std::abs(place.y - 100.0) < 0.1
                  && std::abs(commands.play_start.heading) < 0.01,
              "Play from here: the rails the view looks at, the way it looks: " + play_place_text(commands.play_start));
        const auto again = play_place(play_place_text(commands.play_start));
        check(again && again->kind == Kind::place && std::abs(again->place.z - place.z) < 1e-5 && std::abs(again->heading - commands.play_start.heading) < 1e-5
                  && !play_place("path 12") && !play_place("as_is"),
              "a place as the editor's flag and back");
        // The consist editor's "Try it": where its consist stands, else by the view.
        PlayTry wanted{.consist = "preview.con", .stands = std::nullopt, .opened = "E:/con sists/one.con"};
        auto trying = play;
        trying.trying = &wanted;
        const auto tried = [&] {
            Commands commands;
            commands.play = true;
            starter.prepare(trying, commands);
            return commands;
        };
        auto with = tried();
        check(with.play && with.play_start.kind == Kind::place && with.play_start.consist == "preview.con" && std::abs(with.play_start.place.z - 250.0) < 0.5
                  && std::abs(with.play_start.heading) < 0.01,
              "a consist tried, not shown on the track: the rails the view looks at");
        wanted.stands = PlayStart{.kind = Kind::place, .path = {}, .place = {.tile_x = 0, .tile_z = 0, .x = 0.0, .y = 100.0, .z = 120.0}, .heading = 3.0};
        with = tried();
        check(with.play && with.play_start.place.z == 120.0 && with.play_start.heading == 3.0 && with.play_start.consist == "preview.con", "where it stands on the track");
        {
            auto start = with.play_start;
            start.consist = "E:/con sists/one.con";
            const auto back = play_place(play_place_text(start));
            check(back && back->place.z == 120.0 && back->consist == "E:/con sists/one.con", "its consist in the editor's flag and back: " + play_place_text(start));
        }
        check(asked(true).play_start.consist.empty(), "and Play itself has none");
        // No rails near what it looks at: by the camera itself; none within 2 km: said.
        bridge.ground_under = [](float, float) { return std::optional<SurfaceHit>{}; };
        check(asked(true).play_start.kind == Kind::place, "no ground in view: the rails by the camera");
        frame.edit_camera.origin.tile_x = 5;
        commands = asked(true);
        check(!commands.play && starter.message().find("No track within 2000 m") != std::string::npos, "none near: no Play, said why: " + starter.message());
        frame.edit_camera.origin.tile_x = 0;

        // A train path drawn is not the game's track; a piece laid is.
        const auto at = [&](const double x, const double z) {
            const auto found = objects.track_place({x, 100.0, z}, 5.0);
            return found ? track::train_path_point(*found) : TrainPathPoint{};
        };
        const auto drawn = objects.train_paths().draw({at(0.0, 10.0), at(0.0, 180.0)}, {.name = "Short"}, "Draw", error);
        world.undo().undo();
        world.undo().redo();
        check(drawn && !world.track_changed(), "a path drawn, undone and drawn again: the track as it was loaded");
        commands = asked(false);
        check(commands.play && opened == 0, "Play at once");
        world.undo().undo();
        check(!world.track_changed(), "undone: still");
        const auto laid = tools.lay_piece(*tools.library_piece(1), track::piece_at({200.0, 100.0, 0.0}, 0.0), "Lay");
        check(laid.object && world.track_changed(), "a piece laid: the track changed");
        world.choose(std::span(&main, 1));
        commands = asked(false);
        check(!commands.play && opened == 1 && starter.take_restart() == "path " + std::to_string(main_id) && starter.take_restart().empty(),
              "on the new track: saved, built and opened again first, then on the same path");
        // A consist tried on the new track: built first too, unless it would be lost.
        const auto text = [&] {
            auto start = *wanted.stands;
            start.consist = wanted.opened;
            return play_place_text(start);
        }();
        check(!tried().play && opened == 2 && starter.take_restart() == text, "a consist tried on the new track: built and opened again, then tried");
        wanted.opened.clear();
        check(!tried().play && opened == 2 && !starter.waits() && starter.message().find("save the consist") != std::string::npos, "one not saved: said, nothing built");
        opened = 1;
        world.choose_none();
        check(asked(false).play && opened == 1, "nothing chosen: the track loaded will do");
        frame.track = false;
        check(!asked(false).play && opened == 2, "a route loaded with no track: the new one built first");
        starter.build_failed();
        check(starter.take_restart().empty() && starter.message().find("did not build") != std::string::npos, "not built: no Play, said");
        // Opened again: the Play wanted starts by itself, once, and is not built again.
        frame.track = true;
        PlayStarter opened_again;
        opened_again.want("path " + std::to_string(main_id));
        frame.loading = true;
        Commands first;
        opened_again.update(play, first);
        check(!first.play, "not while the route loads");
        frame.loading = false;
        opened_again.update(play, first);
        check(first.play, "then by itself");
        opened_again.prepare(play, first);
        check(first.play && first.play_start.kind == Kind::path && first.play_start.path.file == "north_yard" && opened == 2, "on its path, not built again");
        first = {};
        opened_again.update(play, first);
        check(!first.play, "once");
        // The same with a consist to try: opened first.
        std::string asked_for;
        auto trying_again = play;
        trying_again.try_consist = [&](const std::string& consist) {
            asked_for = consist;
            return true;
        };
        opened_again.want(text);
        opened_again.update(trying_again, first);
        check(!first.play && asked_for == "E:/con sists/one.con", "its consist opened again: " + asked_for);
        trying_again.trying = &wanted;
        first.play = true;
        opened_again.prepare(trying_again, first);
        check(first.play && first.play_start.place.z == 120.0 && first.play_start.consist == "preview.con" && opened == 2, "then tried where it was, not built again");
    }

    if (failures == 0) std::cout << "editor train paths: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
