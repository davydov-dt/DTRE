// The Track tool's aids (docs/editor.md, "Track tools"; editor/src/track_aids.hpp)
// without a window: the ruler (what two points measure, the track's points
// it lands on, the metres along the track across a joint), a track beside
// a laid one (its spacing all along, round a curve with transitions and a
// curve without, inside and outside, a curve too sharp refused), a curve
// between two straights (each lengthened to it; each shortened, one at its
// end and one at its start, its heights kept; what is refused and why),
// each laid as one step of the undo, and their MCP tools.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <imgui.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/piece.hpp>
#include <openrts/ui/text.hpp>

#include "fill_row.hpp"
#include "terrain_tools.hpp"
#include "track_aids.hpp"
#include "track_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
namespace fs = std::filesystem;

namespace {

constexpr double pi = 3.14159265358979323846;
constexpr double tile_size = 2048.0;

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

// A number of an answer's JSON (-1e9: none).
double number_in(const std::string& answer, const char* key) {
    const auto parsed = core::json5::parse(answer);
    const auto* value = parsed.ok() ? parsed.value->find(key) : nullptr;
    return value && value->is_number() ? value->number : -1e9;
}

// A route place as MCP takes it.
std::string place(const double x, const double y, const double z) {
    const auto tx = static_cast<int>(std::floor((x + tile_size * 0.5) / tile_size)), tz = static_cast<int>(std::floor((z + tile_size * 0.5) / tile_size));
    char text[200];
    std::snprintf(text, sizeof text, R"({"tile_x":%d,"tile_z":%d,"x":%.4f,"y":%.4f,"z":%.4f})", tx, tz, x - tx * tile_size, y, z - tz * tile_size);
    return text;
}

double plan_distance(const glm::dvec3& a, const glm::dvec3& b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}

// A project with flat ground on tiles (0, 0) and (1, 0), built, and its route's content.
struct Fixture {
    fs::path work;
    std::optional<project::Project> project;
    fs::path out;
    std::shared_ptr<core::Vfs> vfs;
    std::shared_ptr<assets::RouteContent> content;

    Fixture() {
        work = fs::temp_directory_path() / "openrts-editor-track-aids-test";
        std::error_code ec;
        fs::remove_all(work, ec);
        std::string error;
        project = project::create_project(work / "p", "Aids", "Aids_test", error);
        check(project.has_value(), "a project is made: " + error);
        if (!project) return;
        write(project->content() / "Aids_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Aids_test ) )\n");
        for (const int x : {0, 1}) {
            auto sources = assets::terrain_tile_sources(assets::flat_terrain_tile(x, 0, 100.0));
            write(project->terrain() / (std::to_string(x) + "_0.terrain.json5"), sources.description);
            for (const auto& [file, bytes] : sources.files) write(project->terrain() / file, bytes);
        }
        out = work / "out" / "Aids_test";
        const auto built = project::build_project(*project, {.output = out, .jobs = 2, .version = "test"});
        if (!built.ok()) std::cerr << "build: " << built.error << "\n";
        check(built.ok(), "the project builds");
        vfs = std::make_shared<core::Vfs>();
        vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Aids_test")});
        vfs->build_index();
        content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Aids_test"));
    }
};

// The tangent of a curve with equal transitions: from its corner to its start.
double tangent(const double radius, const double transition, const double turn) {
    const double shift = transition * transition / (24.0 * radius) - std::pow(transition, 4) / (2688.0 * std::pow(radius, 3));
    const double along = transition / 2.0 - std::pow(transition, 3) / (240.0 * radius * radius);
    return (radius + shift) * std::tan(turn / 2.0) + along;
}

void numbers() {
    const auto m = measure({0.0, 100.0, 0.0}, {300.0, 103.0, 400.0});
    check(std::abs(m.plan - 500.0) < 1e-9 && std::abs(m.rise - 3.0) < 1e-12 && std::abs(m.slope - std::sqrt(250009.0)) < 1e-9, "a ruler's plan, rise and slope");
    check(std::abs(m.grade - 6.0) < 1e-9 && std::abs(m.heading - std::atan2(300.0, 400.0) * 180.0 / pi) < 1e-9 && !m.along, "its grade per mille and heading");
    const auto back = measure({300.0, 103.0, 400.0}, {0.0, 100.0, 0.0});
    check(std::abs(back.grade + 6.0) < 1e-9 && std::abs(back.heading - (std::atan2(300.0, 400.0) * 180.0 / pi + 180.0)) < 1e-9, "the other way: down, the heading round");
    const auto same = measure({5.0, 1.0, 5.0}, {5.0, 3.0, 5.0});
    check(same.plan == 0.0 && same.grade == 0.0 && same.slope == 2.0, "one above the other: no grade");
}

void in_world() {
    Fixture f;
    if (!f.project || !f.content) return;
    std::string error;
    ImGui::CreateContext();
    {
        World world;
        check(world.attach(*f.project, f.content, error) && world.active(), "the world attaches: " + error);
        FrameState frame;
        frame.route_content = f.content;
        const Bridge bridge;
        TerrainTools terrain;
        terrain.update({.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::track});
        TrackTools rails;
        rails.update({.frame = &frame, .bridge = &bridge, .project = &*f.project, .world = &world, .tab = Tab::edit, .tool = Tool::track});
        TrackAids aids(rails);
        aids.update({.frame = &frame, .bridge = &bridge, .world = &world, .tab = Tab::edit, .tool = Tool::track, .terrain = &terrain});
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        aids.add_tools(endpoint);
        const auto track_key = SceneKey::track_scene();
        const auto draw = [&](const std::vector<glm::dvec3>& points, const char* name) {
            const auto laid = rails.draw_alignment(std::nullopt, points, std::nullopt, name);
            check(laid.object.has_value(), std::string(name) + " drawn: " + laid.error);
            return laid.object ? laid.object->id : scene::ObjectId{0};
        };
        const auto length_of = [&](const scene::ObjectId id) {
            const auto* object = world.find({track_key, id});
            const auto* alignment = object ? object->get<track::TrackAlignment>() : nullptr;
            return alignment ? track::AlignmentShape(*alignment).plan.length : -1.0;
        };
        const auto connector_of = [&](const scene::ObjectId id, const std::uint32_t index) {
            const auto* object = world.find({track_key, id});
            const auto all = object ? track::object_connectors(*object, world.track_pieces()) : std::vector<track::NetworkConnector>{};
            return index < all.size() ? all[index] : track::NetworkConnector{};
        };

        // A track north along x = 100 from z = -200 to 200, then on from its
        // end: to a corner at z = 600 and round to the north-east, R 300 with
        // transitions of 40 m.
        const auto a1 = draw({{100.0, 100.0, -200.0}, {100.0, 100.0, 200.0}}, "A1");
        std::optional<track::MagnetTarget> end;
        for (const auto& target : rails.free_targets())
            if (glm::length(target.connector.position - glm::dvec3(100.0, 100.0, 200.0)) < 0.01) end = target;
        rails.drawing.radius = 300.0;
        rails.drawing.transition = 40.0;
        const auto on = rails.draw_alignment(end, std::vector<glm::dvec3>{{100.0, 100.0, 600.0}, {300.0, 100.0, 800.0}}, std::nullopt, "A2");
        check(on.object && on.joints == 1, "the track goes on from it, joined: " + on.error);
        const auto a2 = on.object ? on.object->id : scene::ObjectId{0};
        // A sharp curve with no transitions: north, then north-east, R 50.
        rails.drawing.radius = 50.0;
        rails.drawing.transition = 0.0;
        const auto sharp = draw({{-600.0, 100.0, -100.0}, {-600.0, 100.0, 0.0}, {-500.0, 100.0, 100.0}}, "Sharp");
        const auto* scene = world.scene(track_key);
        check(scene != nullptr, "the track scene");
        if (!scene || !a1 || !a2 || !sharp) return;
        const auto pieces = world.track_pieces();
        const double turn = pi / 4.0;
        const double t2 = tangent(300.0, 40.0, turn);

        // The ruler: the track's points.
        {
            const auto marks = track_marks(*scene, pieces);
            const auto count = [&](const RulerSnap snap) {
                return std::count_if(marks.marks.begin(), marks.marks.end(), [&](const TrackMarks::Mark& mark) { return mark.snap == snap; });
            };
            // A1's two ends (one of them the joint), A2's far end, Sharp's two; A2's
            // four element ends, Sharp's two; a corner each.
            check(count(RulerSnap::joint) == 5 && count(RulerSnap::curve) == 6 && count(RulerSnap::corner) == 2,
                  "the marks: " + std::to_string(count(RulerSnap::joint)) + " ends, " + std::to_string(count(RulerSnap::curve)) + " curve ends, "
                      + std::to_string(count(RulerSnap::corner)) + " corners");
            const auto joint = aids.ruler_at({100.6, 100.0, 199.1}, 2.0);
            check(joint.snap == RulerSnap::joint && plan_distance(joint.at, {100.0, 100.0, 200.0}) < 1e-6, "a point near a joint lands on it");
            const auto axis = aids.ruler_at({101.2, 100.0, 0.3}, 2.0);
            check(axis.snap == RulerSnap::track && std::abs(axis.at.x - 100.0) < 1e-6 && std::abs(axis.at.z - 0.3) < 1e-3, "one near the track lands on its axis");
            const auto ground = aids.ruler_at({150.0, 100.0, 0.0}, 2.0);
            check(ground.snap == RulerSnap::ground && ground.at == glm::dvec3(150.0, 100.0, 0.0), "one away from it stays where it is");
            const auto held = aids.ruler_at({100.6, 100.0, 199.1}, 0.0);
            check(held.snap == RulerSnap::ground && held.at.x == 100.6, "no reach: the place itself");
            // A curve's corner to its start: the tangent.
            const auto corner = aids.ruler_at({100.4, 100.0, 600.5}, 2.0);
            const auto start = aids.ruler_at({100.3, 100.0, 600.0 - t2 + 0.4}, 2.0);
            check(corner.snap == RulerSnap::corner && start.snap == RulerSnap::curve, "the corner and the curve's start are landed on");
            const auto tangent_measured = aids.measured(corner, start);
            check(std::abs(tangent_measured.plan - t2) < 0.005 && !tangent_measured.along,
                  "the corner to the curve's start is its tangent: " + std::to_string(tangent_measured.plan) + " / " + std::to_string(t2));
            // Along the track, across the joint.
            const auto from = aids.ruler_at({100.0, 100.0, -150.0}, 2.0), to = aids.ruler_at({100.0, 100.0, 300.0}, 2.0);
            const auto along = aids.measured(from, to);
            check(along.along && std::abs(*along.along - 450.0) < 0.02 && std::abs(along.plan - 450.0) < 1e-6,
                  "450 m along the track across the joint: " + std::to_string(along.along.value_or(-1.0)));
            // Round the curve the track is longer than the chord.
            const auto far = aids.ruler_at({300.0, 100.0, 800.0}, 2.0);
            const auto round = aids.measured(from, far);
            check(far.snap == RulerSnap::joint && round.along && *round.along > round.plan + 5.0
                      && std::abs(*round.along - (350.0 + length_of(a2))) < 0.05,
                  "round the curve: along " + std::to_string(round.along.value_or(-1.0)) + ", straight " + std::to_string(round.plan));
            check(!aids.measured(from, ground).along && !aids.measured(from, aids.ruler_at({-600.0, 100.0, -50.0}, 2.0)).along,
                  "no metres along the track to the ground or to another track");

            bool refused = false;
            const auto answer = call_tool(endpoint, "track_measure",
                                          "{\"from\":" + place(100.2, 100.0, -150.1) + ",\"to\":" + place(99.9, 100.0, 299.8) + "}", &refused);
            check(!refused && std::abs(number_in(answer, "plan") - 449.9) < 1e-3 && std::abs(number_in(answer, "along") - 449.9) < 0.02
                      && answer.find("\"on\": \"track\"") != std::string::npos,
                  "MCP track_measure: " + answer);
            const auto plain = call_tool(endpoint, "track_measure",
                                         "{\"from\":" + place(100.2, 100.0, -150.1) + ",\"to\":" + place(103.2, 101.5, -146.1) + ",\"snap\":0}", &refused);
            check(!refused && std::abs(number_in(plain, "plan") - 5.0) < 1e-6 && std::abs(number_in(plain, "rise") - 1.5) < 1e-6
                      && std::abs(number_in(plain, "grade") - 300.0) < 1e-6 && plain.find("along") == std::string::npos
                      && plain.find("\"on\": \"ground\"") != std::string::npos,
                  "MCP track_measure with no snap: " + plain);
            call_tool(endpoint, "track_measure", "{\"from\":{\"x\":1}}", &refused);
            check(refused, "a place without its tile is refused");
            // Shown in the picture when asked (the Track tool is chosen here): the ruler taken up, its two points set.
            check(aids.aid() == TrackAid::none, "measuring takes no aid up");
            call_tool(endpoint, "track_measure",
                      "{\"from\":" + place(100.2, 100.0, -150.1) + ",\"to\":" + place(99.9, 100.0, 299.8) + ",\"show\":true}", &refused);
            check(!refused && aids.aid() == TrackAid::ruler && aids.armed(), "show: the ruler is taken up");
            check(aids.escape() && aids.aid() == TrackAid::ruler && aids.escape() && aids.aid() == TrackAid::none && !aids.escape(),
                  "Esc drops its points, then puts the ruler down");
        }

        // A track beside: on the inside of the curve and on its outside.
        const double base = 300.0 + length_of(a2); // from z = -100 to A2's end
        const auto index = track::index_track_paths(*scene, pieces);
        const auto spaced = [&](const BesidePlan& plan, const double gap, const double within, const char* what) {
            track::TrackAlignment alignment;
            alignment.points = plan.made.points;
            alignment.profile = plan.made.profile;
            const track::AlignmentShape shape(alignment);
            scene::Scene scratch;
            auto& object = scratch.create("beside");
            object.transform().position = plan.made.origin;
            double worst = 0.0, height = 0.0;
            for (int i = 0; i <= 200; ++i) {
                const auto pose = track::alignment_pose(shape, object.transform(), shape.plan.length * i / 200.0);
                const auto near = track::nearest_track_place(index, pose.position, 50.0);
                worst = (std::max)(worst, near ? std::abs(near->aside - gap) : 1e9);
                height = (std::max)(height, std::abs(pose.position.y - 100.0));
            }
            check(worst < within && height < 0.002, std::string(what) + ": " + std::to_string(gap) + " m from the track all along (off by "
                                                        + std::to_string(worst) + " m), at its height");
            check(std::abs(shape.plan.length - plan.length) < 0.01, std::string(what) + ": the alignment as long as the plan says");
        };
        {
            const auto right = aids.beside({100.0, 100.0, -100.0}, {300.0, 100.0, 800.0}, {.gap = 4.1, .left = false});
            check(right.ok() && std::abs(right.length - (base - 4.1 * turn)) < 0.01, "a track on the inside is shorter by the turn's 4.1 m: "
                                                                                          + std::to_string(right.length) + " " + right.error);
            // Its curve stays a curve: one corner, R 295.9, its transitions shorter by the root of the radii's ratio.
            check(std::abs(right.sharpest - 295.9) < 0.01 && !right.fitted && right.deviation < 0.005 && right.made.points.size() == 3,
                  "its curve kept a curve: " + std::to_string(right.made.points.size()) + " points, off the exact offset by " + std::to_string(right.deviation));
            if (right.made.points.size() == 3)
                check(std::abs(right.made.points[1].radius - 295.9) < 1e-6 && std::abs(right.made.points[1].transition_in - 40.0 * std::sqrt(295.9 / 300.0)) < 1e-6
                          && std::abs(right.made.points[1].transition_out - right.made.points[1].transition_in) < 1e-9,
                      "its radius and transitions: " + std::to_string(right.made.points[1].radius) + ", " + std::to_string(right.made.points[1].transition_in));
            if (right.ok()) spaced(right, 4.1, 0.005, "inside");
            const auto left = aids.beside({100.0, 100.0, -100.0}, {300.0, 100.0, 800.0}, {.gap = 5.3, .left = true});
            check(left.ok() && std::abs(left.length - (base + 5.3 * turn)) < 0.01 && std::abs(left.sharpest - 305.3) < 0.01 && !left.fitted,
                  "one on the outside is longer: " + std::to_string(left.length) + " " + left.error);
            if (left.ok()) spaced(left, 5.3, 0.005, "outside");
            // From the middle of the arc: no straight to start a corner from, fitted with arcs.
            {
                const auto* curved = world.find({track_key, a2});
                const track::AlignmentShape shape(*curved->get<track::TrackAlignment>());
                const auto& arc = shape.plan.elements[2];
                check(arc.element.kind == track::ElementKind::arc, "A2's third element is its arc");
                const auto middle = track::alignment_pose(shape, curved->transform(), arc.chainage + arc.element.length * 0.5).position;
                const auto part = aids.beside(middle, {300.0, 100.0, 800.0}, {.gap = 4.1, .left = false});
                check(part.ok() && part.fitted && part.deviation < 0.001 && plan_distance(part.made.origin, middle) > 4.09 && plan_distance(part.made.origin, middle) < 4.11,
                      "from the middle of the arc: fitted, " + std::to_string(part.made.points.size()) + " points, off by " + std::to_string(part.deviation) + " "
                          + part.error);
                if (part.ok()) spaced(part, 4.1, 0.002, "from the arc");
            }
            // The other way along the track: its left is the first's right.
            const auto back = aids.beside({300.0, 100.0, 800.0}, {100.0, 100.0, -100.0}, {.gap = 4.1, .left = true});
            check(back.ok() && std::abs(back.length - right.length) < 0.01 && plan_distance(back.made.origin, {300.0, 100.0, 800.0}) < 4.2,
                  "from the far end back: the same track the other way");
            // A curve without transitions: the arc starts at once.
            const auto outside = aids.beside({-600.0, 100.0, -100.0}, {-500.0, 100.0, 100.0}, {.gap = 4.1, .left = true});
            check(outside.ok() && std::abs(outside.length - (length_of(sharp) + 4.1 * turn)) < 0.01 && std::abs(outside.sharpest - 54.1) < 0.01
                      && outside.deviation < 0.001 && !outside.fitted && outside.made.points.size() == 3,
                  "round a curve with no transitions: " + std::to_string(outside.length) + ", " + std::to_string(outside.made.points.size()) + " points, off by "
                      + std::to_string(outside.deviation) + " " + outside.error);
            if (outside.ok()) spaced(outside, 4.1, 0.001, "no transitions");
            const auto inside = aids.beside({-600.0, 100.0, -100.0}, {-500.0, 100.0, 100.0}, {.gap = 60.0, .left = false});
            check(!inside.ok() && !inside.error.empty(), "60 m inside a curve of 50 m is refused");
            check(!aids.beside({100.0, 100.0, -100.0}, {100.0, 100.0, -99.5}, {}).ok(), "half a metre is no stretch");
            check(!aids.beside({500.0, 100.0, -100.0}, {300.0, 100.0, 800.0}, {}).ok(), "no track at the first place");
            check(!aids.beside({100.0, 100.0, -100.0}, {-600.0, 100.0, 0.0}, {}).ok(), "the second place on another track");

            // Laid by MCP: one step, undone and done again.
            const auto steps = world.undo().size();
            const auto objects = scene->ordered().size();
            bool refused = false;
            const auto would = call_tool(endpoint, "track_beside",
                                         "{\"from\":" + place(100.0, 100.0, -100.0) + ",\"to\":" + place(300.0, 100.0, 800.0) + ",\"gap\":4.1,\"side\":\"right\",\"preview\":true}",
                                         &refused);
            check(!refused && std::abs(number_in(would, "length") - right.length) < 1e-6 && scene->ordered().size() == objects && world.undo().size() == steps,
                  "MCP track_beside preview lays nothing: " + would);
            check(aids.aid() == TrackAid::beside && aids.armed() && aids.beside_settings.gap == 4.1 && !aids.beside_settings.left,
                  "the preview is shown as after the clicks, its settings the window's");
            const auto answer = call_tool(endpoint, "track_beside",
                                          "{\"from\":" + place(100.0, 100.0, -100.0) + ",\"to\":" + place(300.0, 100.0, 800.0) + ",\"gap\":4.1,\"side\":\"right\"}",
                                          &refused);
            check(!refused && number_in(answer, "joints") == 0.0 && scene->ordered().size() == objects + 1 && world.undo().size() == steps + 1,
                  "MCP track_beside lays one object in one step: " + answer);
            check(world.undo().undo_name() == "MCP: " + std::string(ui::tr("Track beside")), "its step's name: " + world.undo().undo_name());
            const auto made = world.choice().size() == 1 ? world.choice().front() : ObjectKey{};
            check(made.valid() && std::abs(length_of(made.id) - right.length) < 0.01, "the new track is chosen, as long as planned");
            if (made.valid()) {
                const auto first_end = connector_of(made.id, 0);
                check(plan_distance(first_end.connector.position, {104.1, 100.0, -100.0}) < 1e-6 && !first_end.joint.joined(), "it starts 4.1 m to the right, its end free");
            }
            world.undo().undo();
            check(scene->ordered().size() == objects, "undone: the track is gone");
            world.undo().redo();
            check(scene->ordered().size() == objects + 1, "done again");
            world.undo().undo();
            call_tool(endpoint, "track_beside", "{\"from\":" + place(100.0, 100.0, -100.0) + ",\"to\":" + place(300.0, 100.0, 800.0) + ",\"side\":\"up\"}", &refused);
            check(refused, "a side that is neither is refused");
        }

        // A curve between two straights short of it: north, then east.
        rails.drawing.radius = 300.0;
        rails.drawing.transition = 0.0;
        const auto s1 = draw({{1300.0, 100.0, -800.0}, {1300.0, 100.0, -500.0}}, "S1");
        const auto s2 = draw({{1700.0, 104.0, -100.0}, {2100.0, 104.0, -100.0}}, "S2");
        const double t = tangent(300.0, 60.0, pi / 2.0);
        const CurveSettings settings{.radius = 300.0, .transition = 60.0};
        {
            const auto plan = aids.curve({1300.0, 100.0, -700.0}, {1900.0, 104.0, -100.0}, settings);
            check(plan.ok(), "a curve between two straights: " + plan.error);
            check(std::abs(plan.turn - 90.0) < 1e-6 && std::abs(plan.tangent_in - t) < 0.005 && std::abs(plan.tangent_out - t) < 0.005,
                  "it turns 90 degrees to the right, its tangents " + std::to_string(plan.tangent_in) + " / " + std::to_string(t));
            check(plan_distance(plan.corner, {1300.0, 100.0, -100.0}) < 1e-6 && std::abs(plan.change_first - (400.0 - t)) < 0.005
                      && std::abs(plan.change_second - (400.0 - t)) < 0.005,
                  "its corner where the lines cross, each straight lengthened by " + std::to_string(plan.change_first));
            check(std::abs(plan.arc - 300.0 * (pi / 2.0 - 0.2)) < 0.01 && std::abs(plan.length - (plan.arc + 120.0)) < 1e-6, "its arc and transitions");
            check(!plan.first.at_start && plan.second.at_start && plan.first.alignment && plan.second.alignment, "the first's end and the second's start");
            // The other way round: to the left.
            const auto other = aids.curve({1900.0, 104.0, -100.0}, {1300.0, 100.0, -700.0}, settings);
            check(other.ok() && std::abs(other.turn + 90.0) < 1e-6, "from the second to the first: 90 degrees to the left " + other.error);

            const auto steps = world.undo().size();
            const auto laid = aids.lay_curve(plan, "Curve");
            check(laid.error.empty() && laid.object && laid.joints == 2 && world.undo().size() == steps + 1, "laid, joined to both, one step: " + laid.error);
            if (laid.object) {
                const auto start = connector_of(laid.object->id, 0), finish = connector_of(laid.object->id, 1);
                check(plan_distance(start.connector.position, {1300.0, 100.0, -500.0}) < 1e-6 && start.joint.object.id == s1 && start.joint.connector == 1,
                      "it starts at the first straight's end");
                check(plan_distance(finish.connector.position, {1700.0, 104.0, -100.0}) < 1e-6 && finish.joint.object.id == s2 && finish.joint.connector == 0
                          && std::abs(finish.connector.position.y - 104.0) < 1e-6,
                      "it ends at the second's start, at its height");
                check(std::abs(start.connector.grade) < 1e-9 && std::abs(finish.connector.grade) < 1e-9, "level where it meets them");
                check(std::abs(length_of(laid.object->id) - (plan.length + plan.change_first + plan.change_second)) < 0.01, "its length: the straights' rests and the curve");
                check(connector_of(s1, 1).joint.joined() && connector_of(s2, 0).joint.joined(), "the straights are joined to it");
            }
            check(std::abs(length_of(s1) - 300.0) < 1e-9 && std::abs(length_of(s2) - 400.0) < 1e-9, "the straights are as they were");
            world.undo().undo();
            check(!connector_of(s1, 1).joint.joined() && !connector_of(s2, 0).joint.joined(), "undone: their ends free again");

            // What does not fit.
            const auto wide = aids.curve({1300.0, 100.0, -700.0}, {1900.0, 104.0, -100.0}, {.radius = 5000.0, .transition = 0.0});
            check(!wide.ok() && !wide.error.empty(), "a radius the straights are too long for is refused");
            const auto slow = aids.curve({1300.0, 100.0, -700.0}, {1900.0, 104.0, -100.0}, {.radius = 300.0, .transition = 600.0});
            check(!slow.ok() && !slow.error.empty(), "transitions longer than the turn are refused");
            check(!aids.curve({1300.0, 100.0, -700.0}, {100.0, 100.0, 0.0}, settings).ok(), "parallel straights have no corner");
            check(!aids.curve({1300.0, 100.0, -700.0}, {1300.0, 100.0, -600.0}, settings).ok(), "one straight twice");
            const auto on_curve = aids.curve({-580.0, 100.0, 20.0}, {1900.0, 104.0, -100.0}, settings);
            check(!on_curve.ok(), "a place on a curve is no straight");
        }

        // Two straights that cross: each shortened, the first at its end, the
        // second (rising to the east by 1 in 100) at its start.
        const auto s3 = draw({{2200.0, 100.0, -900.0}, {2200.0, 100.0, -150.0}}, "S3");
        const auto s4 = draw({{2150.0, 100.0, -200.0}, {2700.0, 105.5, -200.0}}, "S4");
        {
            const auto steps = world.undo().size();
            bool refused = false;
            const std::string arguments = "{\"first\":" + place(2200.0, 100.0, -600.0) + ",\"second\":" + place(2600.0, 104.5, -200.0) + ",\"radius\":300,\"transition\":60";
            const auto would = call_tool(endpoint, "track_curve_between", arguments + ",\"preview\":true}", &refused);
            check(!refused && std::abs(number_in(would, "first_change") + 50.0 + t) < 0.005 && std::abs(number_in(would, "second_change") + 50.0 + t) < 0.005
                      && world.undo().size() == steps,
                  "MCP track_curve_between preview: each cut back past the corner: " + would);
            const auto answer = call_tool(endpoint, "track_curve_between", arguments + "}", &refused);
            check(!refused && number_in(answer, "joints") == 2.0 && world.undo().size() == steps + 1, "MCP track_curve_between: " + answer);
            check(world.undo().undo_name() == "MCP: " + std::string(ui::tr("Curve between straights")), "its step's name: " + world.undo().undo_name());
            check(std::abs(length_of(s3) - (700.0 - t)) < 0.005 && std::abs(length_of(s4) - (500.0 - t)) < 0.01,
                  "the straights end where the curve starts: " + std::to_string(length_of(s3)) + ", " + std::to_string(length_of(s4)));
            const auto cut = connector_of(s4, 0), kept = connector_of(s4, 1);
            check(plan_distance(cut.connector.position, {2200.0 + t, 100.0, -200.0}) < 0.005 && std::abs(cut.connector.position.y - (100.0 + (50.0 + t) * 0.01)) < 0.005,
                  "the second's start moved along it, on its grade: y " + std::to_string(cut.connector.position.y));
            check(plan_distance(kept.connector.position, {2700.0, 105.5, -200.0}) < 1e-6 && std::abs(kept.connector.position.y - 105.5) < 1e-6,
                  "its far end stays where it was");
            const auto made = world.choice().size() == 1 ? world.choice().front() : ObjectKey{};
            if (made.valid()) {
                const auto finish = connector_of(made.id, 1);
                check(std::abs(length_of(made.id) - number_in(answer, "length")) < 0.01, "the new track is the curve alone");
                check(finish.joint.object.id == s4 && std::abs(finish.connector.position.y - cut.connector.position.y) < 1e-6
                          && std::abs(finish.connector.grade - 0.01) < 1e-6,
                      "it meets the second on its grade: " + std::to_string(finish.connector.grade));
            }
            world.undo().undo();
            check(std::abs(length_of(s3) - 750.0) < 1e-9 && std::abs(length_of(s4) - std::hypot(550.0, 0.0)) < 1e-9
                      && plan_distance(connector_of(s4, 0).connector.position, {2150.0, 100.0, -200.0}) < 1e-9
                      && std::abs(connector_of(s4, 1).connector.position.y - 105.5) < 1e-9,
                  "undone: both straights whole again");
            world.undo().redo();
            check(std::abs(length_of(s3) - (700.0 - t)) < 0.005, "done again");
            world.undo().undo();

            // An object standing on the second: its start is not moved.
            const auto sign = world.make_object(track_key, "sign");
            if (sign) {
                auto& attachment = world.find(*sign)->add<track::TrackAttachment>();
                attachment.track.id = s4;
                attachment.distance = 400.0;
                world.changed(track_key);
                world.commit("A sign");
                const auto held = aids.curve({2200.0, 100.0, -600.0}, {2600.0, 104.5, -200.0}, settings);
                check(!held.ok() && !held.error.empty(), "a straight with an object on it is not shortened at its start");
                world.undo().undo();
                check(aids.curve({2200.0, 100.0, -600.0}, {2600.0, 104.5, -200.0}, settings).ok(), "without it: it is");
            }

            // Objects on the first, whose end is cut: those short of the cut
            // stay, one past it refuses the curve (it slid to the new end).
            const auto with = [&](const double distance, const bool reversed, const double platform) {
                const auto object = world.make_object(track_key, "on S3");
                if (!object) return std::string("no object");
                auto* made = world.find(*object);
                auto& attachment = made->add<track::TrackAttachment>();
                attachment.track.id = s3;
                attachment.distance = distance;
                attachment.reversed = reversed;
                if (platform > 0.0) made->add<track::TrackPlatform>().length = platform;
                world.changed(track_key);
                world.commit("An object");
                const auto plan = aids.curve({2200.0, 100.0, -600.0}, {2600.0, 104.5, -200.0}, settings);
                world.undo().undo();
                return plan.error;
            };
            const double rest = 700.0 - t;
            check(with(rest - 1.0, false, 0.0).empty(), "an object short of the cut stays: " + with(rest - 1.0, false, 0.0));
            check(!with(rest + 1.0, false, 0.0).empty(), "one past it: the straight is not shortened");
            check(!with(rest - 50.0, false, 100.0).empty(), "nor under a platform's far end");
            check(with(rest - 50.0, true, 100.0).empty(), "a platform that runs the other way stays");
        }
        // MCP's previews took the aid up; Esc puts it down.
        check(aids.aid() == TrackAid::curve && aids.armed() && aids.curve_settings.radius == 300.0 && aids.curve_settings.transition == 60.0,
              "the curve's preview is shown as after the clicks");
        for (int i = 0; i < 3 && aids.escape(); ++i) {}
        check(aids.aid() == TrackAid::none && !aids.armed(), "Esc puts the aid down");
    }
    ImGui::DestroyContext();
    std::error_code ec;
    fs::remove_all(f.work, ec);
}

// Beside track laid of library pieces as a converted route has it: every
// joint turned a little and a fraction of a millimetre aside.
void beside_pieces() {
    const auto definition = [](const track::PieceElement& element) {
        auto d = std::make_shared<track::TrackPieceDefinition>();
        track::PiecePath path;
        path.elements = {element};
        const auto end = track::path_pose(path, track::path_length(path));
        path.to = 1;
        d->connectors = {{glm::vec3(0.0f), 180.0f},
                         {glm::vec3(static_cast<float>(end.position.x), 0.0f, static_cast<float>(end.position.y)), static_cast<float>(end.heading * 180.0 / pi)}};
        d->paths = {path};
        return std::shared_ptr<const track::TrackPieceDefinition>(d);
    };
    track::PieceElement straight, arc;
    straight.length = 25.0f;
    arc.kind = track::ElementKind::arc;
    arc.radius = 300.0f;
    arc.angle = 5.0f;
    const auto straight_piece = definition(straight), arc_piece = definition(arc);
    const track::PieceSource pieces = [&](const track::TrackPiece& piece) { return piece.msts_shape == 2u ? arc_piece : straight_piece; };
    // Six straights, six arcs, six straights; `jump` metres aside at the ninth joint.
    const auto lay = [&](scene::Scene& scene, const double kink, const double jump) {
        glm::dvec3 at{100.0, 5.0, -200.0};
        double heading = 0.4;
        scene::Object* last = nullptr;
        scene::ObjectId first = 0;
        for (int i = 0; i < 18; ++i) {
            const bool bent = i >= 6 && i < 12;
            auto& o = scene.create("piece " + std::to_string(i));
            const double aside = i == 9 ? jump : 0.0005 * (i % 2 ? 1.0 : -1.0);
            heading += kink * (i % 3 == 0 ? 1.0 : -0.5);
            at += glm::dvec3(std::cos(heading), 0.0, -std::sin(heading)) * aside;
            o.transform().position = at;
            o.transform().rotation = glm::angleAxis(heading, glm::dvec3(0.0, 1.0, 0.0));
            auto& piece = o.add<track::TrackPiece>();
            piece.msts_shape = bent ? 2u : 1u;
            piece.joints.resize(2);
            if (last) {
                piece.joints[0] = {{last->id()}, 1};
                last->get<track::TrackPiece>()->joints[1] = {{o.id()}, 0};
            } else {
                first = o.id();
            }
            const auto line = track::track_path(o, 0, pieces);
            check(line && std::abs(line->pose(1.0).curvature - (bent ? 1.0 / 300.0 : 0.0)) < 1e-6, "a piece's line tells its curvature");
            const auto end = line->pose(line->length);
            at = end.position;
            heading = end.heading;
            last = &o;
        }
        return first;
    };
    for (const double kink : {0.0, 2e-4, 1e-3}) {
        for (const bool left : {false, true}) {
            scene::Scene scene;
            const auto first = lay(scene, kink, 0.0005);
            const auto run = track_run(scene, pieces, {first, 0, 0.0}, 1000.0);
            check(run.last() > 450.0, "the pieces are one run: " + std::to_string(run.last()));
            const auto plan = plan_beside(scene, pieces, run, 0.0, run.last(), {.gap = 5.3, .left = left});
            const auto what = " (kink " + std::to_string(kink) + (left ? ", left)" : ", right)");
            check(plan.ok(), "a track beside pieces: " + plan.error + what);
            if (!plan.ok()) continue;
            const double own = left ? 305.3 : 294.7;
            check(plan.made.points.size() < 45, std::to_string(plan.made.points.size()) + " corners along 457 m" + what);
            check(plan.sharpest > own * 0.75 && plan.sharpest < own * 1.05, "its sharpest radius near the laid curve's: " + std::to_string(plan.sharpest) + what);
            check(plan.deviation < 0.031, "3 cm off at most: " + std::to_string(plan.deviation) + what);
            check(track::plan_alignment(plan.made.points).issues.empty(), "an alignment without issues" + what);
            // Where it goes: the gap from the laid track all along.
            track::TrackAlignment alignment;
            alignment.points = plan.made.points;
            alignment.profile = plan.made.profile;
            const track::AlignmentShape shape(alignment);
            scene::Transform origin;
            origin.position = plan.made.origin;
            double worst = 0.0;
            for (double s = 0.0; s <= shape.plan.length; s += 5.0) {
                const auto p = track::alignment_pose(shape, origin, s).position;
                double nearest = 1e9;
                for (double r = 0.0; r <= run.last(); r += 0.25) nearest = std::min(nearest, glm::length(run.at(r).position - p));
                worst = std::max(worst, std::abs(nearest - 5.3));
            }
            check(worst < 0.04, "5.3 m from the laid track: " + std::to_string(worst) + " m off" + what);
        }
    }
    // A step aside at a joint: within the joint's reach none is made beside
    // it, farther than that the laid track itself ends there.
    {
        scene::Scene broken;
        const auto first = lay(broken, 0.0, 0.09);
        const auto run = track_run(broken, pieces, {first, 0, 0.0}, 1000.0);
        const auto plan = plan_beside(broken, pieces, run, 0.0, run.last(), {.gap = 5.3});
        check(run.last() > 450.0 && !plan.ok(), "a break of 9 cm is refused, not followed at " + std::to_string(plan.sharpest) + " m radius, "
                                                    + std::to_string(run.last()) + " m of track");
        const auto before = plan_beside(broken, pieces, run, 0.0, 220.0, {.gap = 5.3});
        check(before.ok(), "the stretch before the break: " + before.error);
    }
    {
        scene::Scene broken;
        const auto first = lay(broken, 0.0, 0.5);
        const auto run = track_run(broken, pieces, {first, 0, 0.0}, 1000.0);
        check(run.last() < 230.0, "half a metre aside: the run ends at the break, not at " + std::to_string(run.last()));
    }
}

} // namespace

int main() {
    numbers();
    beside_pieces();
    in_world();
    if (failures == 0) std::cout << "editor track aids: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
