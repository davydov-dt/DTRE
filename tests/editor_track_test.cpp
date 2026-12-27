// The map editor's track laying (docs/editor.md stage 4, part 2): pieces
// laid in the World's track scene with the magnet (landing, turning round,
// a turnout's connector), joints made both ways, alignments drawn from free
// ends and between two, the game's live placements of them (pieces by
// their models, alignments as curves), picking back by UiD, undo and
// redo, a deleted piece's neighbours made free, the scene saved and read
// again, converted track fixed, and the MCP tools; part 3: a stretch by
// formulas laid from a free end, a mistake leaving its last good shape,
// edited, undone, turned into an alignment with its joints, its MCP tools;
// part 4: a line of two tracks along an alignment with a crossover (its
// runs and the crossover's model in the game), a piece joined to a track's
// end, split into alignments and the crossover joined, undone; its MCP
// tools; the line read back and placed once the library is there.

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

#include <openrts/assets/route_content.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/formula.hpp>
#include <openrts/track/network.hpp>
#include <openrts/ui/text.hpp>

#include "track_object_tools.hpp"
#include "track_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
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

// A library as a tsection.dat's text (the build's inputs read GLOBAL's).
std::string tsection_text(const formats::TrackSectionLibrary& library) {
    std::ostringstream out;
    out.precision(9);
    out << "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackSections ( " << library.sections.size() << "\r\n";
    for (const auto& [index, section] : library.sections) {
        out << "\tTrackSection ( " << index << " SectionSize ( " << section.gauge << " " << section.length << " )";
        if (section.curved) out << " SectionCurve ( " << section.radius << " " << section.angle_degrees << " )";
        out << " )\r\n";
    }
    out << ")\r\nTrackShapes ( " << library.shapes.size() << "\r\n";
    for (const auto& [index, shape] : library.shapes) {
        out << "\tTrackShape ( " << index << " FileName ( " << shape.file_name << " ) NumPaths ( " << shape.paths.size() << " )";
        for (const auto& path : shape.paths) {
            out << " SectionIdx ( " << path.sections.size() << " " << path.start[0] << " " << path.start[1] << " " << path.start[2] << " " << path.heading_degrees;
            for (const auto id : path.sections) out << " " << id;
            out << " )";
        }
        if (shape.main_route) out << " MainRoute ( " << *shape.main_route << " )";
        out << " )\r\n";
    }
    out << ")\r\n";
    return out.str();
}

constexpr double pi = std::numbers::pi;
constexpr double degrees = pi / 180.0;

// A straight of 25 m (shape 1), a turnout of a 10 m straight and a 5
// degree arc of 300 m to the right (shape 7), a crossover of two 25 m
// straights 4.1 m apart and a reverse curve between them (shape 9).
std::shared_ptr<const formats::TrackSectionLibrary> sections() {
    auto library = std::make_shared<formats::TrackSectionLibrary>();
    library->sections[1] = {.index = 1, .gauge = 1.5f, .length = 25.0f};
    library->sections[2] = {.index = 2, .gauge = 1.5f, .length = 10.0f};
    library->sections[3] = {.index = 3, .gauge = 1.5f, .length = 26.18f, .radius = 300.0f, .angle_degrees = 5.0f, .curved = true};
    formats::TrackShapeDefinition straight;
    straight.index = 1;
    straight.file_name = "A1t25mStrt.s";
    straight.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {1}}};
    library->shapes[1] = straight;
    formats::TrackShapeDefinition turnout;
    turnout.index = 7;
    turnout.file_name = "A1tPnt5dRgt.s";
    turnout.main_route = 0;
    turnout.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {2}}, {{0.0f, 0.0f, 0.0f}, 0.0f, {3}}};
    library->shapes[7] = turnout;
    const double turn = 2.0 * std::atan(4.1 / 25.0);
    const auto radius = static_cast<float>(12.5 / std::sin(turn));
    const auto angle = static_cast<float>(turn * 180.0 / std::numbers::pi);
    library->sections[4] = {.index = 4, .gauge = 1.5f, .length = 25.0f};
    library->sections[5] = {.index = 5, .gauge = 1.5f, .length = radius * static_cast<float>(turn), .radius = radius, .angle_degrees = angle, .curved = true};
    library->sections[6] = {.index = 6, .gauge = 1.5f, .length = radius * static_cast<float>(turn), .radius = radius, .angle_degrees = -angle, .curved = true};
    formats::TrackShapeDefinition crossover;
    crossover.index = 9;
    crossover.file_name = "A1tXover4m.s";
    crossover.paths = {{{-2.05f, 0.0f, 0.0f}, 0.0f, {4}}, {{2.05f, 0.0f, 0.0f}, 0.0f, {4}}, {{-2.05f, 0.0f, 0.0f}, 0.0f, {5, 6}}};
    library->shapes[9] = crossover;
    return library;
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

const track::NetworkConnector* connector_of(TrackTools& tools, const scene::ObjectId object, const std::uint32_t index) {
    for (const auto& c : tools.connectors())
        if (c.object == object && c.index == index) return &c;
    return nullptr;
}

bool joined_to(TrackTools& tools, const scene::ObjectId a, const std::uint32_t ai, const scene::ObjectId b, const std::uint32_t bi) {
    const auto* ca = connector_of(tools, a, ai);
    const auto* cb = connector_of(tools, b, bi);
    return ca && cb && ca->joint.object.id == b && ca->joint.connector == bi && cb->joint.object.id == a && cb->joint.connector == ai;
}

const PlacementChange* change_of(const std::vector<PlacementChange>& changes, const std::uint32_t uid) {
    const PlacementChange* found = nullptr;
    for (const auto& c : changes)
        if (c.uid == uid) found = &c;
    return found;
}

} // namespace

int main() {
    const auto work = fs::temp_directory_path() / "openrts-editor-track-test";
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string error;
    const auto made = project::create_project(work / "p", "Track", "Track_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return 1;
    write(made->content() / "Track_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Track_test ) )\n");
    const auto out = work / "out" / "Track_test";
    const auto built = project::build_project(*made, {.output = out, .jobs = 2, .version = "test"});
    check(built.ok(), "the project builds: " + built.error);
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Track_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Track_test"));

    scene::ObjectId first = 0, second = 0, turnout = 0, branch = 0, stretch = 0, line_with_crossover = 0;
    std::uint32_t branch_uid = 0;
    {
        World world;
        check(world.attach(*made, content, error) && world.active(), "the world attaches: " + error);
        (void)world.take_changes();
        FrameState frame;
        frame.route_content = content;
        const Bridge bridge;
        TrackTools tools;
        tools.set_sections(sections());
        tools.update({.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track});
        check(tools.library().size() == 3 && tools.library_piece(7) && tools.library_piece(7)->piece->connectors.size() == 3,
              "the library: the straight, the turnout and the crossover");
        const auto& straight = *tools.library_piece(1);
        const auto& points = *tools.library_piece(7);

        // A straight laid free, heading north.
        auto laid = tools.lay_piece(straight, track::piece_at({10.0, 100.0, 20.0}, 0.0), "Lay");
        check(laid.object && laid.error.empty() && laid.joints == 0, "a straight laid: " + laid.error);
        if (!laid.object) return 1;
        first = laid.object->id;
        check(laid.object->scene == SceneKey::track_scene(), "into the track scene");
        check(world.undo().size() == 1 && world.undo().undo_name() == "Lay", "one step");
        const auto* far = connector_of(tools, first, 1);
        check(far && glm::length(far->connector.position - glm::dvec3(10.0, 100.0, 45.0)) < 1e-5, "its far end 25 m north");

        // The next one near its far end, a little turned: the magnet lands it.
        auto at = track::piece_at({10.6, 99.0, 45.8}, 4.0 * degrees);
        auto snap = track::snap_piece(*straight.piece, at, tools.free_targets(), tools.magnet, 0.0);
        check(snap && !snap->turned_round, "the magnet has the free end");
        laid = tools.lay_piece(straight, snap ? snap->placement : at, "Lay");
        check(laid.object && laid.joints == 1, "the second laid and joined: " + std::to_string(laid.joints));
        second = laid.object ? laid.object->id : 0;
        check(joined_to(tools, first, 1, second, 0), "joined both ways");
        far = connector_of(tools, second, 1);
        check(far && glm::length(far->connector.position - glm::dvec3(10.0, 100.0, 70.0)) < 1e-4, "on straight: its far end 50 m from the first's start");

        // A turnout facing the wrong way at its end: turned round, its toe
        // on the end (its connector moving it least).
        at = track::piece_at({10.3, 100.0, 70.4}, pi - 3.0 * degrees);
        snap = track::snap_piece(*points.piece, at, tools.free_targets(), tools.magnet, 0.0);
        check(snap && snap->turned_round, "a turnout facing back turns round");
        if (snap) {
            laid = tools.lay_piece(points, snap->placement, "Lay");
            turnout = laid.object ? laid.object->id : 0;
            check(laid.joints == 1 && joined_to(tools, second, 1, turnout, snap->own), "the turnout joined");
        }
        const auto diverging = points.piece->paths[1].to;
        const auto* heel = connector_of(tools, turnout, diverging);
        check(heel && heel->connector.position.x > 10.5 && heel->connector.position.z > 80.0, "its diverging heel to the north-east");

        // An alignment drawn from that heel through a point.
        if (heel) {
            const auto from = track::MagnetTarget{heel->connector, turnout, diverging};
            const std::vector<glm::dvec3> clicks{{40.0, 100.0, 200.0}, {80.0, 101.0, 400.0}};
            laid = tools.draw_alignment(from, clicks, std::nullopt, "Draw");
            check(laid.object && laid.joints == 1 && laid.issues.empty(), "an alignment from the heel: " + laid.error);
            branch = laid.object ? laid.object->id : 0;
            const auto* start = connector_of(tools, branch, 0);
            check(start && track::fits(track::joint_fit(start->connector, from.connector)), "it starts on the heel, along it");
            check(joined_to(tools, turnout, diverging, branch, 0), "joined to the heel");
        }

        // Its end and the first piece's start joined by a drawn alignment
        // between two connectors.
        const auto* a_end = connector_of(tools, branch, 1);
        const auto* start_end = connector_of(tools, first, 0);
        if (a_end && start_end) {
            const track::MagnetTarget from{a_end->connector, branch, 1};
            const track::MagnetTarget to{start_end->connector, first, 0};
            laid = tools.draw_alignment(from, {}, to, "Close");
            check(laid.object && laid.joints == 2, "a loop closed: " + laid.error);
            if (laid.object) {
                const auto* s = connector_of(tools, laid.object->id, 0);
                const auto* e = connector_of(tools, laid.object->id, 1);
                check(s && e && track::fits(track::joint_fit(s->connector, from.connector)) && track::fits(track::joint_fit(e->connector, to.connector)),
                      "both ends within 1 mm and 0.01 degrees");
            }
            world.undo().undo();
            check(!connector_of(tools, first, 0)->joint.joined() && !connector_of(tools, branch, 1)->joint.joined(),
                  "undone: the loop gone, its ends free again");
            world.undo().redo();
            check(connector_of(tools, first, 0)->joint.joined(), "redone");
            world.undo().undo();
        }

        // The game's live placements: the pieces by their models, the
        // alignment as a curve, by UiDs of their own; picked back.
        const auto changes = world.take_changes();
        const auto ref = world.game_ref({SceneKey::track_scene(), first});
        check(ref && ref->tile_x == 0 && ref->tile_z == 0 && ref->uid >= 0x40000000u, "a piece's UiD in its tile");
        const auto* placed = ref ? change_of(changes, ref->uid) : nullptr;
        check(placed && placed->placement && placed->placement->kind == formats::WorldObjectKind::track
                  && placed->placement->shape_file == fs::path("A1t25mStrt.s") && std::abs(placed->placement->position.z - 20.0) < 1e-3,
              "the streamer gets the piece");
        const auto bref = world.game_ref({SceneKey::track_scene(), branch});
        branch_uid = bref ? bref->uid : 0;
        placed = bref ? change_of(changes, bref->uid) : nullptr;
        check(placed && placed->placement && placed->placement->kind == formats::WorldObjectKind::dynamic_track && placed->placement->track_curve
                  && placed->placement->track_curve->samples.size() > 300,
              "the streamer gets the alignment as a curve");
        if (ref) {
            const auto back = world.by_uid(ref->tile_x, ref->tile_z, ref->uid);
            check(back && back->scene == SceneKey::track_scene() && back->id == first, "picked back by its UiD");
        }
        // Moved by the undo: the game told.
        world.undo().undo(); // the alignment from the heel
        auto after = world.take_changes();
        const auto* gone = change_of(after, branch_uid);
        check(gone && !gone->placement, "undone: the game drops it");
        check(!connector_of(tools, turnout, diverging)->joint.joined(), "and the heel is free");
        world.undo().redo();
        after = world.take_changes();
        check(change_of(after, branch_uid) && change_of(after, branch_uid)->placement, "redone: back in the game");

        // The middle straight deleted: its neighbours free.
        const ObjectKey middle{SceneKey::track_scene(), second};
        check(world.why_fixed(middle).empty(), "laid track may be deleted");
        world.destroy(std::span(&middle, 1));
        check(!world.find(middle) && !connector_of(tools, first, 1)->joint.joined() && !connector_of(tools, turnout, 0)->joint.joined(),
              "deleted: its neighbours' joints free");
        world.undo().undo();
        check(joined_to(tools, first, 1, second, 0) && joined_to(tools, second, 1, turnout, 0), "undone: joined again");

        // Converted track (from the TDB): edited and placed as laid track.
        const auto converted = world.make_object(SceneKey::track_scene(), "TrackObj #5");
        if (converted) {
            auto* o = world.find(*converted);
            o->add<scene::MstsLink>().uid = 5;
            o->add<scene::Model>().file.path = "A1t25mStrt.s";
            o->add<track::TrackPiece>().msts_shape = 1;
            world.changed(SceneKey::track_scene());
            world.commit("Converted");
            // Part 6: the track scene is the route's track, converted or laid.
            check(world.why_fixed(*converted).empty(), "a converted piece is edited as laid track");
            (void)world.take_changes();
            const auto cref = world.game_ref(*converted);
            check(cref && cref->uid == 5, "placed by the track scene with its world file's UiD");
            if (cref) {
                const auto back = world.by_uid(cref->tile_x, cref->tile_z, 5);
                check(back && back->scene == SceneKey::track_scene() && back->id == converted->id, "picked back by that UiD");
            }
            // Its copy is laid track: no world file's link.
            const auto copies = world.duplicate(std::span(&*converted, 1));
            check(copies.size() == 1 && world.find(copies[0]) && !world.find(copies[0])->get<scene::MstsLink>(),
                  "a converted piece's copy has no world file's link");
            if (!copies.empty()) world.undo().undo();
        }

        // A stretch by formulas from the first straight's free start (it
        // heads south out of it): an arc of 300 m to the right, 60 m.
        {
            const auto* start = connector_of(tools, first, 0);
            check(start && !start->joint.joined(), "the first straight's start is free");
            const track::MagnetTarget from{start->connector, start->object, start->index};
            track::FormulaText text;
            track::apply_preset(text, track::FormulaPreset::arc, {.radius = 300.0, .transition = 30.0, .cant = 80.0, .length = 60.0, .left = false});
            const auto bad_lay = tools.lay_formula([&] { auto t = text; t.cant = "80 +"; return t; }(), from, {}, 0.0, "Formula");
            check(!bad_lay.object && !bad_lay.formula_errors.empty() && bad_lay.formula_errors.front().field == track::FormulaField::cant
                      && bad_lay.formula_errors.front().column == 5u,
                  "a mistake lays nothing, told with its column");
            const auto steps = world.undo().size();
            const auto formula_laid = tools.lay_formula(text, from, {}, 0.0, "Formula");
            check(formula_laid.object && formula_laid.joints == 1 && world.undo().size() == steps + 1, "a stretch by formulas laid: " + formula_laid.error);
            if (!formula_laid.object) return 1;
            stretch = formula_laid.object->id;
            const ObjectKey key = *formula_laid.object;
            check(joined_to(tools, first, 0, stretch, 0), "joined to the free end it starts on");
            const auto end_heading = [&] {
                const auto* end = connector_of(tools, stretch, 1);
                return end ? end->connector.heading : 99.0;
            };
            check(std::abs(track::wrap_angle(end_heading() - (std::numbers::pi + 60.0 / 300.0))) < 1e-6, "its end turned right by 60/300");
            check(track::fits(track::joint_fit(connector_of(tools, stretch, 0)->connector, connector_of(tools, first, 0)->connector)),
                  "its start on the straight's end, along it");
            const auto shown = world.take_changes();
            const auto shown_ref = world.game_ref(key);
            const auto* shown_change = shown_ref ? change_of(shown, shown_ref->uid) : nullptr;
            check(shown_change && shown_change->placement && shown_change->placement->kind == formats::WorldObjectKind::dynamic_track
                      && shown_change->placement->track_curve && shown_change->placement->track_curve->samples.size() >= 60,
                  "the game shows it as a curve");
            // A mistake: nothing changes, the last good shape stays.
            auto bad = text;
            bad.curvature = "1/300 +* s";
            const auto errors = tools.edit_formula(key, bad, "Edit");
            check(errors.size() == 1 && errors.front().column == 8u && errors.front().field == track::FormulaField::curvature,
                  "an edit's mistake told with its column");
            check(world.find(key)->get<track::TrackFormula>()->curvature == text.curvature && world.undo().size() == steps + 1,
                  "and the stretch kept as it was");
            auto sharper = text;
            sharper.curvature = "-1/200";
            check(tools.edit_formula(key, sharper, "Edit").empty() && world.undo().undo_name() == "Edit", "edited");
            check(std::abs(track::wrap_angle(end_heading() - (std::numbers::pi + 60.0 / 200.0))) < 1e-6, "its end turned by the new radius");
            world.undo().undo();
            check(std::abs(track::wrap_angle(end_heading() - (std::numbers::pi + 60.0 / 300.0))) < 1e-6, "undone: the radius back");
            // Into an alignment, its joints kept.
            double deviation = 1.0;
            const auto refused = tools.formula_into_alignment(key, "To alignment", &deviation);
            check(refused.empty() && deviation < 1e-3, "into an alignment: " + refused);
            check(world.find(key)->get<track::TrackAlignment>() && !world.find(key)->get<track::TrackFormula>(), "now an alignment");
            check(joined_to(tools, first, 0, stretch, 0), "its joint kept");
            check(std::abs(track::wrap_angle(end_heading() - (std::numbers::pi + 60.0 / 300.0))) < 1e-6, "the alignment ends as the formula did");
            world.undo().undo();
            check(world.find(key)->get<track::TrackFormula>() && joined_to(tools, first, 0, stretch, 0), "undone: the formula back, joined");
        }

        // A line of two tracks along a new alignment: a crossover in it, a
        // straight joined to track 2's end, split and undone.
        {
            const std::vector<glm::dvec3> axis{{300.0, 100.0, 0.0}, {300.0, 100.0, 300.0}, {500.0, 100.0, 600.0}};
            const auto drawn = tools.draw_alignment(std::nullopt, axis, std::nullopt, "Axis");
            check(drawn.object && drawn.error.empty(), "an axis drawn: " + drawn.error);
            if (!drawn.object) return 1;
            const ObjectKey line = *drawn.object;
            check(tools.crossover_pieces().size() == 2 && tools.crossover_pieces()[0]->shape == 9 && tools.crossover_pieces()[1]->shape == 7,
                  "the library's crossover found, then its turnout");
            (void)world.take_changes();
            track::BundleFields fields;
            fields.axis = track::BundleAxis::track_1;
            fields.tracks.resize(2);
            fields.spacing = {{0.0, 4.1}};
            fields.crossovers = {{30.0, 1, 9}};
            const auto steps = world.undo().size();
            const auto made_line = tools.set_bundle(line, fields, "Line");
            check(made_line.empty() && world.undo().size() == steps + 1, "a line made, one step: " + made_line);
            std::size_t ends = 0;
            for (const auto& c : tools.connectors())
                if (c.object == line.id) ++ends;
            check(ends == 4, "its four ends the connectors");
            // The game: two runs a track, the crossover by its model.
            std::size_t curves = 0, models = 0;
            for (const auto& c : world.take_changes()) {
                const auto back = c.placement ? world.by_uid(c.tile_x, c.tile_z, c.uid) : std::nullopt;
                if (!back || back->id != line.id) continue;
                if (c.placement->kind == formats::WorldObjectKind::dynamic_track && c.placement->track_curve) ++curves;
                if (c.placement->kind == formats::WorldObjectKind::track && c.placement->shape_file == fs::path("A1tXover4m.s")) ++models;
            }
            check(curves == 4 && models == 1, "the game shows four runs and the crossover: " + std::to_string(curves) + " " + std::to_string(models));
            // A straight on track 2's end.
            const auto* end2 = connector_of(tools, line.id, 3);
            check(end2 && !end2->joint.joined(), "track 2's end free");
            if (!end2) return 1;
            const auto at_end = track::piece_at(end2->connector.position, end2->connector.heading);
            const auto snapped = track::snap_piece(*straight.piece, at_end, tools.free_targets(), tools.magnet, 0.0);
            laid = tools.lay_piece(straight, snapped ? snapped->placement : at_end, "Lay");
            check(laid.object && joined_to(tools, line.id, 3, laid.object->id, 0), "a straight joined to track 2's end");
            const auto tail = laid.object ? laid.object->id : 0;
            // Split: four alignments and the crossover, joined.
            std::vector<ObjectKey> parts;
            double deviation = 1.0;
            const auto split = tools.split_bundle(line, "Split", &parts, &deviation);
            check(split.empty() && parts.size() == 5 && deviation < 1e-3 && !world.find(line),
                  "split into four runs and the crossover within a millimetre: " + split + " " + std::to_string(deviation));
            const auto* tail_start = connector_of(tools, tail, 0);
            const auto* run_end = tail_start && tail_start->joint.joined() ? connector_of(tools, tail_start->joint.object.id, tail_start->joint.connector) : nullptr;
            check(run_end && run_end->index == 1 && track::fits(track::joint_fit(run_end->connector, tail_start->connector)),
                  "the straight joined to the run that ends there, within 1 mm");
            std::size_t inner = 0;
            if (parts.size() == 5)
                for (std::size_t i = 0; i < 4; ++i)
                    for (std::uint32_t c = 0; c < 2; ++c) {
                        const auto* end = connector_of(tools, parts[i].id, c);
                        if (!end || end->joint.object.id != parts[4].id) continue;
                        const auto* other = connector_of(tools, parts[4].id, end->joint.connector);
                        if (other && track::fits(track::joint_fit(end->connector, other->connector)) && other->joint.object.id == parts[i].id) ++inner;
                    }
            check(inner == 4, "the runs joined to the crossover both ways, within 1 mm: " + std::to_string(inner));
            world.undo().undo();
            check(world.find(line) && world.find(line)->get<track::TrackBundle>() && joined_to(tools, line.id, 3, tail, 0),
                  "undone: the line back, the straight joined to it");
            // A crossover of two turnouts (shape 7, right-hand: from track 1
            // forward to track 2) beside the piece; split, its pieces and the
            // straight between them joined.
            {
                auto two = fields;
                two.crossovers = {{30.0, 1, 9}, {80.0, 1, 7}};
                check(tools.set_bundle(line, two, "Turnouts").empty(), "a crossover of two turnouts added");
                std::size_t turnouts = 0;
                for (const auto& c : world.take_changes()) {
                    const auto back = c.placement ? world.by_uid(c.tile_x, c.tile_z, c.uid) : std::nullopt;
                    if (back && back->id == line.id && c.placement->kind == formats::WorldObjectKind::track
                        && c.placement->shape_file == fs::path("A1tPnt5dRgt.s"))
                        ++turnouts;
                }
                check(turnouts == 2, "both turnouts in the game by their model: " + std::to_string(turnouts));
                std::vector<ObjectKey> made_parts;
                double off = 1.0;
                const auto cut = tools.split_bundle(line, "Split", &made_parts, &off);
                check(cut.empty() && made_parts.size() == 10 && off < 1e-3, "split: six runs, three pieces, the straight: " + cut);
                // Every inner joint within 1 mm and 0.01 degrees, both ways.
                std::size_t inner_joints = 0, bad = 0;
                for (const auto& part : made_parts)
                    for (const auto& c : tools.connectors()) {
                        if (c.object != part.id || !c.joint.joined()) continue;
                        const auto* other = connector_of(tools, c.joint.object.id, c.joint.connector);
                        if (!other || other->joint.object.id != part.id || other->joint.connector != c.index
                            || !track::fits(track::joint_fit(c.connector, other->connector)))
                            ++bad;
                        ++inner_joints;
                    }
                // Runs: 8 ends at crossovers and the straight on track 2's
                // end; the crossover 4, each turnout 3; the straight between 2.
                check(bad == 0 && inner_joints == 21, "its joints both ways within 1 mm: " + std::to_string(inner_joints) + ", " +
                                                          std::to_string(bad) + " bad");
                world.undo().undo();
                world.undo().undo();
                check(world.find(line) && world.find(line)->get<track::TrackBundle>()->crossovers.size() == 1, "undone: the line as it was");
            }
            // A line whose axis is its track 2: the axis's joint goes on with
            // track 2's start (connector 2), the neighbour told.
            {
                const auto* tail_end = connector_of(tools, tail, 1);
                check(tail_end && !tail_end->joint.joined(), "the straight's far end free");
                if (tail_end) {
                    const track::MagnetTarget from{tail_end->connector, tail, 1};
                    const glm::dvec3 ahead_of(std::sin(tail_end->connector.heading), 0.0, std::cos(tail_end->connector.heading));
                    const std::vector<glm::dvec3> on{tail_end->connector.position + 200.0 * ahead_of};
                    const auto axis_laid = tools.draw_alignment(from, on, std::nullopt, "On");
                    check(axis_laid.object && joined_to(tools, tail, 1, axis_laid.object->id, 0), "an alignment on from it, joined");
                    if (axis_laid.object) {
                        track::BundleFields on_track_2;
                        on_track_2.axis = track::BundleAxis::track_2;
                        on_track_2.tracks.resize(2);
                        check(tools.set_bundle(*axis_laid.object, on_track_2, "Line on track 2").empty()
                                  && joined_to(tools, tail, 1, axis_laid.object->id, 2) && !connector_of(tools, axis_laid.object->id, 0)->joint.joined(),
                              "its axis track 2: the joint now at track 2's start, track 1's free");
                        world.undo().undo();
                        check(joined_to(tools, tail, 1, axis_laid.object->id, 0), "undone: the alignment's own joint back");
                        world.undo().undo();
                    }
                }
            }
            // Taken off: its axis's connectors again.
            check(tools.remove_bundle(line, "Off").empty() && !world.find(line)->get<track::TrackBundle>() && connector_of(tools, line.id, 1)
                      && !connector_of(tools, line.id, 2),
                  "the line taken off: the axis's two ends");
            world.undo().undo();
            check(world.find(line)->get<track::TrackBundle>(), "undone: the line back");
        }

        // MCP.
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        tools.add_tools(endpoint);
        bool failed = true;
        auto answer = call_tool(endpoint, "track_library", R"({"filter":"pnt"})", &failed);
        check(!failed && answer.find("A1tPnt5dRgt.s") != std::string::npos && answer.find("A1t25mStrt") == std::string::npos, "track_library: " + answer);
        answer = call_tool(endpoint, "track_connectors", R"({"at":{"tile_x":0,"tile_z":0,"x":80,"z":400,"y":0},"radius":5})", &failed);
        const auto list = core::json5::parse(answer);
        check(!failed && list.ok() && list.value->is_array() && list.value->items.size() == 1, "track_connectors: the alignment's free end: " + answer);
        answer = call_tool(endpoint, "track_lay_piece",
                           R"({"shape":1,"connector":{"id":)" + std::to_string(branch) + R"(,"index":1}})", &failed);
        const auto number_in = [](const std::string& text, const char* name) {
            const auto parsed = core::json5::parse(text);
            const auto* v = parsed.ok() ? parsed.value->find(name) : nullptr;
            return v && v->is_number() ? v->number : -1.0;
        };
        check(!failed && number_in(answer, "joints") == 1.0, "track_lay_piece on a connector: " + answer);
        check(world.undo().undo_name() == std::string("MCP: ") + ui::tr("Lay a piece of track"), "its step: " + world.undo().undo_name());
        answer = call_tool(endpoint, "track_draw", R"({"points":[{"tile_x":0,"tile_z":0,"x":-200,"z":0,"y":90},{"tile_x":0,"tile_z":0,"x":-200,"z":300,"y":95},{"tile_x":0,"tile_z":0,"x":-100,"z":500,"y":95}],"radius":200})",
                           &failed);
        {
            const auto parsed = core::json5::parse(answer);
            const auto* issues = parsed.ok() ? parsed.value->find("issues") : nullptr;
            check(!failed && number_in(answer, "length") > 500.0 && issues && issues->is_array() && issues->items.empty(), "track_draw free: " + answer);
        }
        const std::string drawn_answer = answer;
        call_tool(endpoint, "track_lay_piece", R"({"shape":99,"at":{"tile_x":0,"tile_z":0,"x":0,"z":0,"y":0}})", &failed);
        check(failed, "an unknown piece refused");
        answer = call_tool(endpoint, "track_formula",
                           R"({"at":{"tile_x":0,"tile_z":0,"x":-600,"z":-600,"y":80},"heading":90,"preset":{"name":"whole_curve","radius":400,"transition":50,"cant":90,"length":300,"left":true}})",
                           &failed);
        check(!failed && std::abs(number_in(answer, "length") - 300.0) < 1e-6 && number_in(answer, "turn") < -20.0, "track_formula laid: " + answer);
        const auto made_id = [&](const std::string& text) -> scene::ObjectId {
            const auto parsed = core::json5::parse(text);
            const auto* o = parsed.ok() ? parsed.value->find("object") : nullptr;
            const auto* id = o ? o->find("id") : nullptr;
            return id && id->is_number() ? static_cast<scene::ObjectId>(id->number) : 0;
        };
        const auto mcp_stretch = made_id(answer);
        answer = call_tool(endpoint, "track_formula", R"({"object":{"id":)" + std::to_string(mcp_stretch) + R"(},"curvature":"s /* 2"})", &failed);
        check(failed && answer.find("\"column\": 4") != std::string::npos, "track_formula's mistake answered with its column: " + answer);
        answer = call_tool(endpoint, "track_formula_to_alignment", R"({"object":{"id":)" + std::to_string(mcp_stretch) + "}}", &failed);
        check(!failed && number_in(answer, "deviation") >= 0.0 && number_in(answer, "deviation") < 1e-3, "track_formula_to_alignment: " + answer);
        // A line along the drawn alignment (straight for its first 250 m).
        const auto drawn_line = made_id(drawn_answer);
        answer = call_tool(endpoint, "track_bundle",
                           R"({"object":{"id":)" + std::to_string(drawn_line) +
                               R"(},"tracks":3,"axis":"middle","spacing":[{"at":0,"gaps":[4.1,5.3]},{"at":200,"gaps":[4.5,5.3],"length":60,"change":"cosine"}],"cants":[null,null,40],"crossovers":[{"at":20,"between":2,"shape":9}]})",
                           &failed);
        {
            const auto parsed = core::json5::parse(answer);
            const auto* tracks = parsed.ok() ? parsed.value->find("tracks") : nullptr;
            const auto* ends = parsed.ok() ? parsed.value->find("connectors") : nullptr;
            const auto* issues = parsed.ok() ? parsed.value->find("issues") : nullptr;
            check(!failed && tracks && tracks->is_array() && tracks->items.size() == 3 && ends && ends->items.size() == 6 && issues
                      && issues->items.size() == 2 && answer.find("its own 4.100 m") != std::string::npos,
                  "track_bundle: three tracks, six ends, the crossover on a gap not its own told: " + answer);
        }
        check(world.undo().undo_name() == std::string("MCP: ") + ui::tr("Make a line of tracks"), "its step: " + world.undo().undo_name());
        answer = call_tool(endpoint, "track_bundle", R"({"object":{"id":)" + std::to_string(drawn_line) + R"(},"tracks":5})", &failed);
        check(failed, "five tracks refused");
        answer = call_tool(endpoint, "track_bundle", R"({"object":{"id":)" + std::to_string(drawn_line) + R"(},"crossovers":[]})", &failed);
        check(!failed && answer.find("\"issues\": []") != std::string::npos, "the crossover taken out: " + answer);
        line_with_crossover = drawn_line;
        answer = call_tool(endpoint, "track_bundle",
                           R"({"object":{"id":)" + std::to_string(drawn_line) + R"(},"spacing":[{"at":0,"gaps":[4.1,4.1]}],"crossovers":[{"at":20,"between":2,"shape":9}]})",
                           &failed);
        check(!failed && answer.find("\"issues\": []") != std::string::npos, "and put back on a gap of its own: " + answer);

        check(world.save(error), "saved: " + error);
    }

    // Read again: the track scene's objects back in the game.
    {
        check(fs::exists(made->scenes() / "track.scene.json5"), "Scenes/track.scene.json5 written");
        World world;
        check(world.attach(*made, content, error), "attaches again: " + error);
        const auto scenes = world.scenes();
        check(scenes.size() >= 2 && scenes[1] == SceneKey::track_scene(), "the track scene listed after the route's");
        (void)world.scene(SceneKey::track_scene());
        const auto changes = world.take_changes();
        const auto ref = world.game_ref({SceneKey::track_scene(), branch});
        check(ref && change_of(changes, ref->uid) && change_of(changes, ref->uid)->placement, "the drawn track shown again");
        FrameState frame;
        frame.route_content = content;
        const Bridge bridge;
        TrackTools tools;
        tools.set_sections(sections());
        tools.update({.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track});
        check(joined_to(tools, first, 1, second, 0), "its joints read back");
        check(joined_to(tools, first, 0, stretch, 0), "the stretch by formulas read back, joined");
        const auto stretch_ref = world.game_ref({SceneKey::track_scene(), stretch});
        check(stretch_ref && change_of(changes, stretch_ref->uid) && change_of(changes, stretch_ref->uid)->placement, "and shown again");
        // The line: its crossover placed once the tool gives the library.
        std::size_t crossings = 0;
        for (const auto& c : world.take_changes()) {
            const auto back = c.placement ? world.by_uid(c.tile_x, c.tile_z, c.uid) : std::nullopt;
            if (back && back->id == line_with_crossover && c.placement->shape_file == fs::path("A1tXover4m.s")) ++crossings;
        }
        check(crossings == 1, "the line read back, its crossover placed by the library");

        // The Problems (part 5): the track checked; the limits written to
        // project.json5 and read back, the defaults left out of it.
        auto edited = *made;
        tools.update({.frame = &frame,
                      .bridge = &bridge,
                      .project = &edited,
                      .world = &world,
                      .tab = Tab::edit,
                      .tool = Tool::track,
                      .set_track_limits = [&](const project::TrackLimits& limits, std::string& e) {
                          auto changed = edited;
                          changed.track_limits = limits;
                          if (!project::save_project(changed, e)) return false;
                          edited.track_limits = limits;
                          return true;
                      }});
        auto& problems = tools.problems();
        const auto& checked = problems.check();
        const auto kind_count = [&](const track::TrackIssueKind kind) {
            return std::count_if(checked.issues.begin(), checked.issues.end(), [&](const track::TrackIssue& i) { return i.kind == kind; });
        };
        check(checked.objects >= 5 && kind_count(track::TrackIssueKind::free_end) > 0 && kind_count(track::TrackIssueKind::joint) == 0,
              "the track checked: free ends, no joint apart (" + std::to_string(checked.objects) + " objects, " + std::to_string(checked.issues.size())
                  + " problems)");
        const auto curved_before = kind_count(track::TrackIssueKind::limits);
        std::string limits_error;
        check(problems.set_limits({.min_radius_main = 100000.0}, limits_error), "the limits set: " + limits_error);
        const auto again = project::load_project(made->root, error);
        check(again && again->track_limits.min_radius_main == 100000.0 && again->track_limits.min_radius_station == 200.0,
              "project.json5 has them: " + error);
        (void)problems.check();
        check(kind_count(track::TrackIssueKind::limits) > curved_before, "every curve under a radius of 100 km told");
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        tools.add_tools(endpoint);
        bool failed = true;
        auto answer = call_tool(endpoint, "track_limits", R"({"defaults":true})", &failed);
        check(!failed && answer.find("\"min_radius_main\": 300") != std::string::npos, "track_limits: the defaults back: " + answer);
        {
            std::ifstream in(made->root / "project.json5");
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            check(text.find("track_limits") == std::string::npos, "the defaults are not written");
        }
        // The issues past the limits: not listed till their kind is
        // ticked, the tick kept in the project.
        check(!problems.kind_shown(track::TrackIssueKind::limits) && problems.kind_shown(track::TrackIssueKind::free_end),
              "the limits' kind off by default, the others on");
        problems.show_kind(track::TrackIssueKind::limits, true);
        {
            const auto listed = project::load_project(made->root, error);
            check(listed && listed->track_limits.listed && problems.kind_shown(track::TrackIssueKind::limits),
                  "the limits' tick kept in project.json5: " + error);
        }
        answer = call_tool(endpoint, "track_limits", R"({"defaults":true})", &failed);
        check(!failed && answer.find("\"listed\": true") != std::string::npos, "the defaults keep the tick: " + answer);
        answer = call_tool(endpoint, "track_limits", R"({"listed":false})", &failed);
        check(!failed && answer.find("\"listed\": false") != std::string::npos && !problems.kind_shown(track::TrackIssueKind::limits),
              "track_limits: the tick off: " + answer);
        answer = call_tool(endpoint, "track_check", R"({"kinds":["free_end"],"limit":2,"go_to":0})", &failed);
        check(!failed && answer.find("\"kind\": \"free_end\"") != std::string::npos && answer.find("\"went\": \"done\"") != std::string::npos
                  && answer.find("\"holes\": \"none\"") != std::string::npos,
              "track_check: the free ends, the first one gone to: " + answer.substr(0, 600));
        check(!world.choice().empty() && world.choice().front().scene == SceneKey::track_scene(), "its object chosen");
        answer = call_tool(endpoint, "track_check", R"({"kinds":["hole"]})", &failed);
        check(!failed && answer.find("\"matched\": 0") != std::string::npos, "no holes without the route's files");

        // Part 7: a shape saved as an own piece (Content/Track), listed
        // first, laid by its file; the Track map's build finds it.
        write(work / "GLOBAL" / "tsection.dat", tsection_text(*sections()));
        tools.update({.frame = &frame, .bridge = &bridge, .project = &edited, .world = &world, .tab = Tab::edit, .tool = Tool::track, .output = out});
        answer = call_tool(endpoint, "track_library", R"({"save_shape":7,"filter":"trackpiece"})", &failed);
        const std::string own_file = "Track/A1tPnt5dRgt.trackpiece.json5";
        check(!failed && answer.find("\"saved\": \"" + own_file + "\"") != std::string::npos && answer.find("\"own\": true") != std::string::npos
                  && fs::exists(made->content() / "Track" / "A1tPnt5dRgt.trackpiece.json5"),
              "track_library: shape 7 saved as an own piece: " + answer);
        check(!tools.library().empty() && tools.library().front().own() && tools.library().front().path == own_file
                  && tools.library().front().piece->paths.size() == 2,
              "the own piece listed first");
        answer = call_tool(endpoint, "track_lay_piece", R"({"piece":"track/a1tpnt5drgt.trackpiece.json5","at":{"tile_x":0,"tile_z":0,"x":300,"z":-300,"y":0}})",
                           &failed);
        const auto own_laid = core::json5::parse(answer);
        const auto* own_object = own_laid.ok() ? own_laid.value->find("object") : nullptr;
        const auto* own_id = own_object && own_object->is_object() ? own_object->find("id") : nullptr;
        check(!failed && own_id && own_id->is_number(), "track_lay_piece by an own piece's file: " + answer);
        const auto own_key = ObjectKey{SceneKey::track_scene(), own_id && own_id->is_number() ? static_cast<scene::ObjectId>(own_id->number) : 0};
        {
            const auto* object = world.find(own_key);
            const auto* piece = object ? object->get<track::TrackPiece>() : nullptr;
            check(piece && piece->piece.path == own_file && !piece->msts_shape && object->get<scene::Model>(),
                  "it names its file, no shape, its model kept");
        }
        call_tool(endpoint, "track_lay_piece", R"({"piece":"Track/none.trackpiece.json5","at":{"tile_x":0,"tile_z":0,"x":0,"z":0,"y":0}})", &failed);
        check(failed, "an unknown own piece refused");
        // Laid mirrored: its diverging heel to the left (west) of a turnout
        // heading north.
        answer = call_tool(endpoint, "track_lay_piece", R"({"shape":7,"mirrored":true,"magnet":false,"at":{"tile_x":0,"tile_z":0,"x":500,"z":-500,"y":0}})", &failed);
        {
            const auto parsed = core::json5::parse(answer);
            const auto* object = parsed.ok() ? parsed.value->find("object") : nullptr;
            const auto* id = object && object->is_object() ? object->find("id") : nullptr;
            const auto mirrored_key = ObjectKey{SceneKey::track_scene(), id && id->is_number() ? static_cast<scene::ObjectId>(id->number) : 0};
            const auto* laid = world.find(mirrored_key);
            const auto* piece = laid ? laid->get<track::TrackPiece>() : nullptr;
            const auto* heel = connector_of(tools, mirrored_key.id, 2);
            check(!failed && piece && piece->mirrored && heel && heel->connector.position.x < 499.5, "a turnout laid mirrored: " + answer);
        }
        answer = call_tool(endpoint, "track_map", R"({"at":{"tile_x":0,"tile_z":0,"x":300,"z":-297},"reach":20,"choose":true,"open":true})", &failed);
        const auto number_in = [](const std::string& text, const char* name) {
            const auto parsed = core::json5::parse(text);
            const auto* v = parsed.ok() ? parsed.value->find(name) : nullptr;
            return v && v->is_number() ? v->number : -1.0;
        };
        {
            const auto parsed = core::json5::parse(answer);
            const auto* found = parsed.ok() ? parsed.value->find("found") : nullptr;
            const auto* id = found && found->is_object() ? found->find("id") : nullptr;
            check(!failed && number_in(answer, "junctions") >= 2.0 && id && id->is_number() && id->number == own_key.id && tools.track_map().is_open(),
                  "track_map: the own turnout found where it lies: " + answer);
            check(!world.choice().empty() && world.choice().back() == own_key, "and chosen");
        }
        answer = call_tool(endpoint, "track_map", R"({"at":{"tile_x":3,"tile_z":3,"x":0,"z":0},"reach":5})", &failed);
        check(!failed && answer.find("\"found\": null") != std::string::npos, "nothing far from the track: " + answer);
        // Read again: listed again after the file changed.
        fs::remove(made->content() / "Track" / "A1tPnt5dRgt.trackpiece.json5", ec);
        answer = call_tool(endpoint, "track_library", R"({"reload":true,"filter":"trackpiece"})", &failed);
        check(!failed && answer.find("\"matched\": 0") != std::string::npos && !tools.library().front().own(), "read again: the own piece gone: " + answer);
    }

    // Objects on the track (stage 5, part 2): a signal placed by the
    // cursor's side, following its track when the track moves (one step,
    // undone with it), moved by hand and attached again, turned round, to
    // the other side, its way and sub-objects; over MCP too.
    {
        World world;
        check(world.attach(*made, content, error), "attaches for the signals: " + error);
        (void)world.take_changes();
        FrameState frame;
        frame.route_content = content;
        const Bridge bridge;
        TrackTools tools;
        tools.set_sections(sections());
        TrackObjectTools objects(tools);
        auto config = std::make_shared<formats::SignalConfig>();
        formats::SignalShape shape;
        shape.file = "testsignal.s";
        shape.sub_objects = {{.index = 0, .name = "HEAD1", .kind = formats::SignalSubObjectKind::signal_head, .signal_type = "T_Main"},
                             {.index = 1, .name = "HEAD2", .kind = formats::SignalSubObjectKind::signal_head, .signal_type = "T_Shunt", .optional = true},
                             {.index = 2, .name = "PLATE", .kind = formats::SignalSubObjectKind::number_plate}};
        config->shapes.push_back(shape);
        objects.set_signal_config(config);
        // The build's inputs (a head's way checked on the track built).
        write(work / "GLOBAL" / "tsection.dat", tsection_text(*sections()));
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track_objects,
                            .output = out};
        tools.update(tf);
        objects.update(tf);
        const std::vector<glm::dvec3> points{{800.0, 100.0, 800.0}, {800.0, 100.0, 1000.0}};
        const auto drawn = tools.draw_alignment(std::nullopt, points, std::nullopt, "Draw");
        check(drawn.object.has_value(), "a straight drawn for the signals: " + drawn.error);
        const auto track_id = drawn.object ? drawn.object->id : 0;
        // A switch at its north end: its branches the ways a head may have.
        const auto switch_laid = tools.lay_piece(*tools.library_piece(7), track::piece_at({800.0, 100.0, 1000.0}, 0.0), "Lay");
        check(switch_laid.object.has_value(), "a switch laid at the straight's end: " + switch_laid.error);
        const auto switch_id = switch_laid.object ? switch_laid.object->id : 0;
        const ObjectKey track_key{SceneKey::track_scene(), track_id};
        // 3 m east of it, 50 m on: the trains running north see it on their right.
        const auto placing = objects.placing_at({803.0, 100.0, 850.0}, 25.0);
        check(placing && placing->at.track == track_id && !placing->reversed && std::abs(placing->at.distance - 50.0) < 0.01,
              "by the cursor: on the straight at 50 m, for the trains running north");
        const auto west = objects.placing_at({797.0, 100.0, 850.0}, 25.0);
        check(west && west->reversed, "from its west side: for the trains running south");
        check(!objects.placing_at({900.0, 100.0, 850.0}, 25.0), "no track within 25 m: nothing");
        std::string why;
        const auto steps = world.undo().size();
        const auto key = placing ? objects.place_signal("testsignal.s", *placing, "S1", why) : std::nullopt;
        check(key && world.undo().size() == steps + 1 && world.undo().undo_name() == std::string(ui::tr("Place a signal on the track")), "a signal placed, one step: " + why);
        auto* sig = key ? world.find(*key) : nullptr;
        if (!sig) return 1;
        const auto attachment = [&]() { return sig ? sig->get<track::TrackAttachment>() : nullptr; };
        const auto heads = [&]() -> std::vector<track::SignalHead> {
            const auto* s = sig ? sig->get<track::TrackSignal>() : nullptr;
            return s ? s->heads : std::vector<track::SignalHead>{};
        };
        check(sig && sig->get<scene::Model>() && sig->get<scene::Model>()->file.path == "testsignal.s" && sig->get<track::TrackSignal>()
                  && sig->get<track::TrackSignal>()->sub_objects == 0b101u && heads().size() == 1 && heads()[0].type == "T_Main"
                  && !heads()[0].item,
              "its model the shape's, the sub-objects not optional shown, a head of the shown head, no item yet");
        const auto at = [&]() { return sig ? sig->transform().position : glm::dvec3(0.0); };
        check(attachment() && attachment()->track.id == track_id && attachment()->side == track::TrackSide::right
                  && std::abs(attachment()->sideways - 2.5) < 1e-9 && std::abs(at().x - 802.5) < 0.01 && std::abs(at().z - 850.0) < 0.01,
              "2.5 m right of the track for its trains");
        // The track moved 5 m east: the signal with it, in the same step.
        world.touch(track_key);
        world.find(track_key)->transform().position.x += 5.0;
        world.changed(SceneKey::track_scene());
        world.commit("Move the track");
        check(std::abs(at().x - 807.5) < 0.01 && std::abs(at().z - 850.0) < 0.01, "the track moved: the signal follows it");
        world.undo().undo();
        check(std::abs(at().x - 802.5) < 0.01, "undone: the signal back with the track");
        world.undo().redo();
        check(std::abs(at().x - 807.5) < 0.01, "done again: with it again");
        // Moved by hand: attached again where it stands.
        world.touch(*key);
        sig->transform().position += glm::dvec3(0.5, 0.0, 10.0);
        world.changed(SceneKey::track_scene());
        world.commit("Move");
        check(attachment() && attachment()->track.id == track_id && std::abs(attachment()->distance - 60.0) < 0.01
                  && std::abs(attachment()->sideways - 3.0) < 0.01 && std::abs(at().x - 808.0) < 0.01 && std::abs(at().z - 860.0) < 0.01,
              "moved by hand: attached again where it stands (60 m, 3 m aside)");
        // F: turned round where it stands; Tab: to the other side.
        check(objects.turn_round(*key) && attachment()->reversed && attachment()->side == track::TrackSide::left && std::abs(at().x - 808.0) < 0.01,
              "turned round: for the trains running south, where it stood");
        const auto faces = glm::dquat(sig->transform().rotation) * glm::dvec3(0.0, 0.0, 1.0);
        check(faces.z < -0.99, "turned to the south");
        check(objects.other_side(*key) && attachment()->side == track::TrackSide::right && std::abs(at().x - 802.0) < 0.01,
              "to the other side of the track");
        // Several at once: one step.
        {
            const auto placed2 = objects.placing_at({803.0, 100.0, 830.0}, 25.0);
            const auto second = placed2 ? objects.place_signal("testsignal.s", *placed2, "S1b", why) : std::nullopt;
            const auto before = world.undo().size();
            const std::vector<ObjectKey> both{*key, second.value_or(*key)};
            check(second && objects.turn_round(both) && world.undo().size() == before + 1, "two turned round in one step");
            world.undo().undo();
            check(attachment()->side == track::TrackSide::right && attachment()->reversed, "undone together");
        }
        // Its head's way, a sub-object shown.
        check(objects.set_head_way(*key, 0, std::pair{track_id, 0u}, "Way") == ui::tr("Not a switch's track: choose a switch's branch")
                  && heads()[0].route.id == 0,
              "a plain track as a head's way: refused, with why");
        check(objects.why_not_a_way(switch_id, 0).empty() && objects.why_not_a_way(switch_id, 1).empty(), "the switch's two branches: ways");
        const auto way_set = objects.set_head_way(*key, 0, std::pair{switch_id, 1u}, "Way");
        check(way_set.empty() && heads()[0].route.id == switch_id && heads()[0].route_path == 1, "the head's way set: " + way_set);
        check(!objects.set_head_way(*key, 0, std::pair{switch_id, 3u}, "Way").empty(), "a path the track has not: refused");
        check(objects.set_sub_object(*key, 1, true, "Show").empty() && heads().size() == 2 && heads()[1].sub_object == 1 && heads()[1].type == "T_Shunt"
                  && (sig->get<track::TrackSignal>()->sub_objects & 0b10u),
              "the optional head shown: a head for it");
        check(objects.set_sub_object(*key, 1, false, "Hide").empty() && heads().size() == 1, "and hidden: its head gone");
        // A copy: its heads' items the build's.
        sig->get<track::TrackSignal>()->heads[0].item = 5u;
        const ObjectKey one[]{*key};
        const auto copies = world.duplicate(one);
        const auto* copy = copies.empty() ? nullptr : world.find(copies.front());
        check(copy && copy->get<track::TrackSignal>() && !copy->get<track::TrackSignal>()->heads[0].item && copy->get<track::TrackAttachment>(),
              "a signal's copy: its heads without items, on the track");
        // Over MCP.
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        objects.add_tools(endpoint);
        bool failed = false;
        auto answer = call_tool(endpoint, "track_signal_shapes", R"({"filter":"test"})", &failed);
        check(!failed && answer.find("testsignal.s") != std::string::npos && answer.find("T_Shunt") != std::string::npos, "track_signal_shapes: " + answer);
        answer = call_tool(endpoint, "track_place_signal", R"({"shape":"TestSignal.s","place":{"tile_x":0,"tile_z":0,"x":807,"z":900},"name":"S2"})",
                           &failed);
        const auto parsed = core::json5::parse(answer);
        const auto* id = parsed.ok() ? parsed.value->find("id") : nullptr;
        check(!failed && id && id->is_number() && answer.find("attachment") != std::string::npos, "track_place_signal: " + answer);
        const auto id_text = id && id->is_number() ? std::to_string(static_cast<long long>(id->number)) : std::string("0");
        const auto* s2 = world.find({SceneKey::track_scene(), static_cast<scene::ObjectId>(id && id->is_number() ? id->number : 0)});
        const auto* s2a = s2 ? s2->get<track::TrackAttachment>() : nullptr;
        check(s2a && std::abs(s2a->distance - 100.0) < 0.01 && !s2a->reversed && world.undo().undo_name() == "MCP: " + std::string(ui::tr("Place a signal on the track")),
              "placed at 100 m for the trains running north, an MCP step");
        answer = call_tool(endpoint, "track_object_attach", R"({"id":)" + id_text + R"(,"along":5,"sideways":3})", &failed);
        check(!failed && s2a && std::abs(s2a->distance - 105.0) < 0.01 && std::abs(s2a->sideways - 3.0) < 1e-9, "track_object_attach: " + answer);
        answer = call_tool(endpoint, "track_signal_head", R"({"id":)" + id_text + R"(,"sub_object":0,"way":{"track":)" + std::to_string(track_id) + R"(,"path":0}})",
                           &failed);
        check(failed && s2 && s2->get<track::TrackSignal>()->heads[0].route.id == 0, "track_signal_head, a plain track: refused: " + answer);
        answer = call_tool(endpoint, "track_signal_head", R"({"id":)" + id_text + R"(,"sub_object":0,"way":{"track":)" + std::to_string(switch_id) + R"(,"path":0}})",
                           &failed);
        check(!failed && s2 && s2->get<track::TrackSignal>()->heads[0].route.id == switch_id, "track_signal_head: " + answer);
        answer = call_tool(endpoint, "track_check_signals", "{}", &failed);
        check(failed, "track_check_signals without the game's files: an error, no crash: " + answer);
    }

    // Speed posts and kilometre posts (stage 5, part 3): a limit placed with
    // items on its track and the one abreast, changed, moved with its items;
    // a generator's posts and pickets along the track (one step, undone with
    // it), its settings changed and made again; over MCP too.
    {
        World world;
        check(world.attach(*made, content, error), "attaches for the speed posts: " + error);
        (void)world.take_changes();
        FrameState frame;
        frame.route_content = content;
        const Bridge bridge;
        TrackTools tools;
        tools.set_sections(sections());
        TrackObjectTools objects(tools);
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track_objects,
                            .output = out};
        tools.update(tf);
        objects.update(tf);
        const auto a = tools.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{1800.0, 100.0, 800.0}, {1800.0, 100.0, 1300.0}}, std::nullopt, "Draw");
        const auto b = tools.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{1804.5, 100.0, 800.0}, {1804.5, 100.0, 1300.0}}, std::nullopt, "Draw");
        check(a.object && b.object, "two tracks 4.5 m apart: " + a.error + b.error);
        const auto a_id = a.object ? a.object->id : 0, b_id = b.object ? b.object->id : 0;
        const std::string model = "GLOBAL/SHAPES/speedpost.s";
        auto placing = objects.placing_at({1797.0, 100.0, 900.0}, 25.0);
        check(placing && placing->at.track == a_id && placing->reversed, "west of the west track: for the trains running south");
        std::string why;
        auto steps = world.undo().size();
        SpeedPostSpec spec{.kind = track::SpeedPostKind::limit, .speed = 40.0f, .trains = 0x80u, .abreast = 6.0};
        const auto key = placing ? objects.place_speed_post(model, *placing, spec, {}, why) : std::nullopt;
        auto* sp = key ? world.find(*key) : nullptr;
        const auto* post = sp ? sp->get<track::TrackSpeedPost>() : nullptr;
        check(post && world.undo().size() == steps + 1 && world.undo().undo_name() == std::string(ui::tr("Place a speed post on the track")),
              "a speed post placed, one step: " + why);
        if (!post) return 1;
        check(track::speed_post_kind(post->flags) == track::SpeedPostKind::limit && post->speed == 40.0f && post->items.size() == 2
                  && post->items[0].track.id == a_id && post->items[1].track.id == b_id && post->items[1].trains == 0x80u && !post->angle,
              "a 40 limit with an item on its track and on the one abreast, its angle left to the build");
        check(objects.speed_post_templates().size() == 1 && objects.speed_post_templates()[0].count == 1 && objects.speed_post_templates()[0].kinds[0] == 1,
              "the scene's speed post models: its one");
        // The pickets' model by default: the scene's post model with plates.
        check(objects.default_picket_model().empty(), "no post model with plates: no pickets' model by default");
        if (auto* own = sp->get<track::TrackSpeedPost>()) {
            own->plates = {{0.0f, 2.0f, 0.1f, 0.0f}};
            own->digit_texture = "digits.ace";
            check(objects.default_picket_model() == model, "a post model with plates: the pickets' model by default");
            own->plates.clear();
            own->digit_texture.clear();
        }
        // Changed: the limit's end for passenger trains.
        spec.kind = track::SpeedPostKind::end;
        spec.trains = 0x20u;
        check(objects.set_speed_post(*key, spec, false, ui::tr("Change a speed post")).empty() && track::speed_post_kind(post->flags) == track::SpeedPostKind::end
                  && post->items[0].trains == 0x20u && post->items[1].trains == 0x20u,
              "changed into the limit's end for passenger trains");
        // Moved 20 m along: its items with it, on both tracks.
        const double was0 = post->items[0].distance, was1 = post->items[1].distance;
        check(objects.edit_attachment(*key, [](track::TrackAttachment& at) { at.distance += 20.0; }, "Move"), "moved 20 m along its path");
        check(std::abs(post->items[0].distance - (was0 + 20.0)) < 1e-6 && std::abs(post->items[1].distance - (was1 + 20.0)) < 0.01,
              "its items moved with it on both tracks");
        world.undo().undo();
        sp = world.find(*key);
        post = sp ? sp->get<track::TrackSpeedPost>() : nullptr;
        check(post && std::abs(post->items[0].distance - was0) < 1e-6, "undone: its items back");
        // A generator: from 1.000 km at 10 m along the east track, northwards.
        objects.post_model = model;
        objects.picket_model = "GLOBAL/SHAPES/picket.s";
        objects.chainage_start = 1.0;
        objects.chainage_length = 450.0;
        objects.chainage_posts = 200.0;
        objects.chainage_pickets = 100.0;
        objects.chainage_abreast = 6.0;
        auto gplace = objects.placing_at({1807.5, 100.0, 810.0}, 25.0);
        check(gplace && gplace->at.track == b_id && !gplace->reversed, "east of the east track: northwards");
        steps = world.undo().size();
        const auto gkey = gplace ? objects.place_chainage(*gplace, {}, why) : std::nullopt;
        auto* gen = gkey ? world.find(*gkey) : nullptr;
        check(gen && why.empty() && world.undo().size() == steps + 1, "a generator placed with its posts, one step: " + why);
        if (!gen) return 1;
        const auto count = [&]() {
            std::size_t posts = 0, pickets = 0;
            for (const auto* o : track::generated_by(gen->scene(), gen->id())) (o->get<track::TrackSpeedPost>() ? posts : pickets) += 1;
            return std::pair{posts, pickets};
        };
        {
            const auto [posts, pickets] = count();
            check(posts == 3 && pickets == 2, "1.0 to 1.4 km: posts at 1.0, 1.2 and 1.4, pickets at 1.1 and 1.3 (" + std::to_string(posts) + ", " +
                                                  std::to_string(pickets) + ")");
            std::size_t on_both = 0;
            for (const auto* o : track::generated_by(gen->scene(), gen->id()))
                if (const auto* p = o->get<track::TrackSpeedPost>()) {
                    on_both += p->items.size() == 2;
                    const auto* at = o->get<track::TrackAttachment>();
                    check(at && at->track.id == b_id && std::abs(at->distance - (10.0 + (p->number - 1.0f) * 1000.0)) < 0.01, "a post where its kilometres are: " + o->name);
                }
            check(on_both == 3, "its posts' items on both tracks");
        }
        world.undo().undo();
        check(track::generated_by(*world.scene(SceneKey::track_scene()), gkey->id).empty() && !world.find(*gkey), "undone: the generator and its posts gone");
        world.undo().redo();
        gen = world.find(*gkey);
        check(gen && count() == std::pair<std::size_t, std::size_t>{3, 2}, "redone: back");
        if (!gen) return 1;
        // Moved 200 m along: its posts made again there, in the move's step.
        {
            const auto before = world.undo().size();
            check(objects.edit_attachment(*gkey, [](track::TrackAttachment& at) { at.distance += 200.0; }, "Move") && world.undo().size() == before + 1,
                  "the generator moved 200 m: one step");
            std::size_t on_place = 0;
            for (const auto* o : track::generated_by(gen->scene(), gen->id()))
                if (const auto* p = o->get<track::TrackSpeedPost>(); p && std::abs(o->get<track::TrackAttachment>()->distance - (210.0 + (p->number - 1.0f) * 1000.0)) < 0.01)
                    ++on_place;
            check(count() == std::pair<std::size_t, std::size_t>{2, 1} && on_place == 2,
                  "its posts made again from 210 m: 1.0 and 1.2 km, a picket at 1.1 (the track ends at 500 m)");
            world.undo().undo();
            gen = world.find(*gkey);
            check(gen && count() == std::pair<std::size_t, std::size_t>{3, 2}, "undone: the posts where they were");
            if (!gen) return 1;
            // Numbered by the next kilometre.
            check(objects.edit_chainage(*gkey, [](track::TrackChainage& c) { c.number = track::ChainageNumber::next_km; }, "Number").empty(),
                  "numbered by the next kilometre");
            float first = 0.0f;
            for (const auto* o : track::generated_by(gen->scene(), gen->id()))
                if (const auto* p = o->get<track::TrackSpeedPost>(); p && (first == 0.0f || p->number < first)) first = p->number;
            check(std::abs(first - 2.0f) < 1e-4, "the post at 1.000 km numbered 2");
            world.undo().undo();
            gen = world.find(*gkey);
            if (!gen) return 1;
        }
        // A generated post's copy: the user's own, left by the next making.
        {
            const auto made_posts = track::generated_by(gen->scene(), gen->id());
            const ObjectKey one{SceneKey::track_scene(), made_posts.empty() ? 0 : made_posts.front()->id()};
            const auto copies = made_posts.empty() ? std::vector<ObjectKey>{} : world.duplicate(std::span(&one, 1));
            const auto* copy = copies.empty() ? nullptr : world.find(copies.front());
            check(copy && !copy->get<track::TrackGenerated>() && copy->get<track::TrackSpeedPost>(), "a generated post's copy: not the generator's");
            check(objects.remake_chainage(*gkey, false, "Again").posts == 3 && (copies.empty() || world.find(copies.front())), "made again: the copy stays");
            if (!copies.empty()) world.destroy(copies);
        }
        // No pickets: made again with the change.
        check(objects.edit_chainage(*gkey, [](track::TrackChainage& c) { c.picket_every = 0.0; }, "Change").empty() && count() == std::pair<std::size_t, std::size_t>{3, 0},
              "pickets every 0 m: the posts alone");
        const auto removed = objects.remake_chainage(*gkey, true, "Delete");
        check(removed.removed == 3 && count() == std::pair<std::size_t, std::size_t>{0, 0}, "what it made deleted");
        // Over MCP.
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        objects.add_tools(endpoint);
        bool failed = false;
        auto answer = call_tool(endpoint, "track_speed_post_models", "{}", &failed);
        check(!failed && answer.find("speedpost.s") != std::string::npos, "track_speed_post_models: " + answer);
        answer = call_tool(endpoint, "track_place_speed_post",
                           R"({"model":"GLOBAL/SHAPES/speedpost.s","place":{"tile_x":1,"tile_z":0,"x":-251,"z":1000},"kind":"warning","speed":60,"trains":"freight"})",
                           &failed);
        check(!failed && answer.find("\"kind\": \"warning\"") != std::string::npos, "track_place_speed_post: " + answer);
        // Between two tracks the nearest takes it; `track` names the other.
        answer = call_tool(endpoint, "track_place_speed_post",
                           R"({"model":"GLOBAL/SHAPES/speedpost.s","place":{"tile_x":1,"tile_z":0,"x":-244.5,"z":950},"speed":50})", &failed);
        check(!failed && answer.find("\"track\": " + std::to_string(b_id)) != std::string::npos, "between two tracks: on the nearer: " + answer);
        answer = call_tool(endpoint, "track_place_speed_post",
                           R"({"model":"GLOBAL/SHAPES/speedpost.s","place":{"tile_x":1,"tile_z":0,"x":-244.5,"z":960},"speed":50,"track":)"
                               + std::to_string(a_id) + "}",
                           &failed);
        check(!failed && answer.find("\"track\": " + std::to_string(a_id)) != std::string::npos, "track: on the one named: " + answer);
        call_tool(endpoint, "track_place_speed_post",
                  R"({"model":"GLOBAL/SHAPES/speedpost.s","place":{"tile_x":1,"tile_z":0,"x":-244.5,"z":960},"speed":50,"track":12345})", &failed);
        check(failed, "track: no such track near: refused");
        // A new model's sign set on its first post (a route made from
        // nothing has no post to copy plates from): the next post of that
        // model copies it.
        answer = call_tool(endpoint, "track_place_speed_post",
                           R"({"model":"Models/own_post.gltf","place":{"tile_x":1,"tile_z":0,"x":-251,"z":900},"kind":"post","number":7})", &failed);
        check(!failed && answer.find("\"plates\": []") != std::string::npos, "a new model's post has no plates: " + answer);
        scene::ObjectId own_id = 0;
        if (const auto at = answer.find("\"id\": "); at != std::string::npos) own_id = static_cast<scene::ObjectId>(std::strtoull(answer.c_str() + at + 6, nullptr, 10));
        answer = call_tool(endpoint, "track_speed_post",
                           R"({"id":)" + std::to_string(own_id)
                               + R"(,"digit_texture":"digits.png","plates":[{"x":0,"y":2.2,"z":-0.03,"turn":0},{"x":0,"y":2.2,"z":0.03,"turn":180}],"text_size":[0.3,0.2,0]})",
                           &failed);
        check(!failed && answer.find("\"digit_texture\": \"digits.png\"") != std::string::npos && answer.find("\"number\": 7") != std::string::npos,
              "track_speed_post: the sign set, the rest kept: " + answer);
        {
            const auto* own = world.find({SceneKey::track_scene(), own_id});
            const auto* sign = own ? own->get<track::TrackSpeedPost>() : nullptr;
            check(sign && sign->plates.size() == 2 && std::abs(sign->plates[1].turn - 3.14159265f) < 1e-5f && sign->text_size[0] == 0.3f,
                  "its plates and text size as given");
        }
        answer = call_tool(endpoint, "track_place_speed_post",
                           R"({"model":"Models/own_post.gltf","place":{"tile_x":1,"tile_z":0,"x":-251,"z":800},"kind":"post","number":8})", &failed);
        check(!failed && answer.find("\"digit_texture\": \"digits.png\"") != std::string::npos && answer.find("\"plates\": []") == std::string::npos,
              "the next post of that model copies the sign: " + answer);
        // A generator of that model made before the sign: the model given
        // again copies it.
        answer = call_tool(endpoint, "track_chainage", R"({"id":)" + std::to_string(gkey->id) + R"(,"post_model":"Models/own_post.gltf"})", &failed);
        check(!failed && answer.find("\"digit_texture\": \"digits.png\"") != std::string::npos && answer.find("\"plates\": [{") != std::string::npos,
              "track_chainage: the model's sign copied: " + answer);
        answer = call_tool(endpoint, "track_chainage", R"({"id":)" + std::to_string(gkey->id) + R"(,"post_model":"Models/own_post.gltf"})", &failed);
        check(!failed && answer.find("\"plates\": [{") != std::string::npos, "track_chainage: its own posts are not the sample: " + answer);
        call_tool(endpoint, "track_speed_post", R"({"id":)" + std::to_string(own_id) + R"(,"plates":"none"})", &failed);
        check(failed, "plates not an array: refused");
        answer = call_tool(endpoint, "track_chainage", R"({"id":)" + std::to_string(gkey->id) + R"(,"picket_every":100,"start":2})", &failed);
        check(!failed && answer.find("\"posts\": 3") != std::string::npos && answer.find("\"pickets\": 2") != std::string::npos, "track_chainage: made again: " + answer);
        answer = call_tool(endpoint, "track_chainage", R"({"id":)" + std::to_string(gkey->id) + R"(,"remove":true})", &failed);
        check(!failed && answer.find("\"posts\": 0") != std::string::npos, "track_chainage remove: " + answer);
    }

    // Platforms, sidings and level crossings (stage 5, part 4): a platform
    // placed on the west track 100 m the way its trains run (one step), its
    // span drawn along the track, its length changed; a siding; a level
    // crossing over both tracks, its items made again, moved with it; over
    // MCP too.
    {
        World world;
        check(world.attach(*made, content, error), "attaches for the platforms: " + error);
        (void)world.take_changes();
        FrameState frame;
        frame.route_content = content;
        const Bridge bridge;
        TrackTools tools;
        tools.set_sections(sections());
        TrackObjectTools objects(tools);
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track_objects,
                            .output = out};
        tools.update(tf);
        objects.update(tf);
        const auto a = tools.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{1800.0, 100.0, 800.0}, {1800.0, 100.0, 1300.0}}, std::nullopt, "Draw");
        const auto b = tools.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{1804.5, 100.0, 800.0}, {1804.5, 100.0, 1300.0}}, std::nullopt, "Draw");
        check(a.object && b.object, "two tracks for the platforms: " + a.error + b.error);
        const auto a_id = a.object ? a.object->id : 0, b_id = b.object ? b.object->id : 0;
        auto placing = objects.placing_at({1797.0, 100.0, 900.0}, 25.0);
        check(placing && placing->at.track == a_id && placing->reversed, "west of the west track: for the trains running south");
        if (!placing) return 1;
        placing->sideways = 0.0;
        std::string why;
        auto steps = world.undo().size();
        SpanSpec spec{.name = "2", .station = "Test", .length = 100.0};
        const auto key = objects.place_span(*placing, spec, {}, why);
        auto* pl = key ? world.find(*key) : nullptr;
        const auto* platform = pl ? pl->get<track::TrackPlatform>() : nullptr;
        check(platform && world.undo().size() == steps + 1 && world.undo().undo_name() == std::string(ui::tr("Place a platform on the track"))
                  && platform->name == "2" && platform->station == "Test" && platform->length == 100.0 && pl->name == "Test: 2",
              "a platform placed, one step: " + why);
        if (!platform) return 1;
        const auto line = objects.span_line(*pl);
        check(line.size() > 2 && std::abs(line.front().z - 900.0) < 0.5 && std::abs(line.back().z - 800.0) < 0.5 && std::abs(line.back().x - 1800.0) < 0.5,
              "its span drawn from 900 m south to 800 m along its track");
        spec.length = 60.0;
        check(objects.set_span(*key, spec, ui::tr("Change a platform")).empty() && platform->length == 60.0 && world.undo().size() == steps + 2,
              "its length changed to 60 m, one step");
        SpanSpec sd{.siding = true, .name = "Siding 5", .length = 200.0};
        auto at_siding = objects.placing_at({1797.0, 100.0, 1100.0}, 25.0);
        const auto skey = at_siding ? objects.place_span(*at_siding, sd, {}, why) : std::nullopt;
        const auto* siding = skey && world.find(*skey) ? world.find(*skey)->get<track::TrackSiding>() : nullptr;
        check(siding && siding->name == "Siding 5" && siding->length == 200.0, "a siding placed: " + why);
        // A level crossing over both tracks.
        auto at_crossing = objects.placing_at({1797.0, 100.0, 1200.0}, 25.0);
        const auto ckey = at_crossing ? objects.place_crossing("GLOBAL/SHAPES/crossing.s", *at_crossing, 10.0, {}, why) : std::nullopt;
        auto* co = ckey ? world.find(*ckey) : nullptr;
        const auto* crossing = co ? co->get<track::TrackLevelCrossing>() : nullptr;
        check(crossing && crossing->items.size() == 2 && crossing->items[0].track.id == a_id && crossing->items[1].track.id == b_id && crossing->tracks == 2
                  && co->get<scene::Model>() && track::is_track_item_object(*co),
              "a level crossing placed with an item on each track: " + why);
        if (!crossing) return 1;
        check(objects.crossing_items_again(*ckey, 0.0, ui::tr("Make a level crossing's items again")).empty() && crossing->items.size() == 1
                  && crossing->tracks == 1,
              "its items made again on its own track alone");
        world.undo().undo();
        co = world.find(*ckey);
        crossing = co ? co->get<track::TrackLevelCrossing>() : nullptr;
        check(crossing && crossing->items.size() == 2, "undone: both items again");
        if (!crossing) return 1;
        const double was0 = crossing->items[0].distance, was1 = crossing->items[1].distance;
        check(objects.edit_attachment(*ckey, [](track::TrackAttachment& at) { at.distance += 20.0; }, "Move"), "the crossing moved 20 m along");
        co = world.find(*ckey);
        crossing = co ? co->get<track::TrackLevelCrossing>() : nullptr;
        check(crossing && std::abs(std::abs(crossing->items[0].distance - was0) - 20.0) < 1e-6 && std::abs(std::abs(crossing->items[1].distance - was1) - 20.0) < 0.01,
              "moved 20 m along: its items with it on both tracks");
        // Over MCP.
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        objects.add_tools(endpoint);
        bool failed = false;
        auto answer = call_tool(endpoint, "track_place_platform",
                                R"({"place":{"tile_x":1,"tile_z":0,"x":-251,"z":1000},"kind":"siding","name":"S9","length":80})", &failed);
        check(!failed && answer.find("\"siding\"") != std::string::npos && answer.find("S9") != std::string::npos, "track_place_platform: " + answer);
        answer = call_tool(endpoint, "track_platform", R"({"id":)" + std::to_string(key->id) + R"(,"length":70,"station":"Other"})", &failed);
        pl = world.find(*key);
        platform = pl ? pl->get<track::TrackPlatform>() : nullptr;
        check(!failed && platform && platform->length == 70.0 && platform->station == "Other", "track_platform: " + answer);
        answer = call_tool(endpoint, "track_level_crossing_models", "{}", &failed);
        check(!failed && answer.find("crossing.s") != std::string::npos, "track_level_crossing_models: " + answer);
        answer = call_tool(endpoint, "track_place_level_crossing", R"({"model":"GLOBAL/SHAPES/crossing.s","place":{"tile_x":1,"tile_z":0,"x":-251,"z":1250}})",
                           &failed);
        check(!failed && answer.find("\"level_crossing\"") != std::string::npos, "track_place_level_crossing: " + answer);
        answer = call_tool(endpoint, "track_level_crossing", R"({"id":)" + std::to_string(ckey->id) + R"(,"close_time":40})", &failed);
        co = world.find(*ckey);
        check(!failed && co && co->get<track::TrackLevelCrossing>()->parameters[0] == 40.0f, "track_level_crossing: " + answer);
    }

    // A turnout by its parameters (stage 5, part 5): saved to Content/Track
    // and chosen, its parameters read back, laid; made again with another
    // radius: the laid piece follows; a curve past the frog refused; MCP.
    {
        World world;
        check(world.attach(*made, content, error), "attaches for the turnouts: " + error);
        (void)world.take_changes();
        FrameState frame;
        frame.route_content = content;
        const Bridge bridge;
        TrackTools tools;
        tools.set_sections(sections());
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track, .output = out};
        tools.update(tf);
        track::TurnoutParameters p;
        p.mark = 9.0;
        p.radius = 200.0;
        std::string why, path;
        check(tools.save_turnout(p, {}, why, &path) && path == "Track/turnout_1-9_R200_right.trackpiece.json5"
                  && fs::exists(made->content() / "Track" / "turnout_1-9_R200_right.trackpiece.json5"),
              "a 1/9 R 200 turnout saved to Content/Track: " + why + " " + path);
        const auto* entry = tools.own_piece(path);
        const auto back = tools.turnout_of(path);
        check(entry && tools.chosen_shape && *tools.chosen_shape == entry->shape && entry->piece->paths.size() == 2 && back && back->mark == 9.0
                  && back->radius == 200.0 && back->name == entry->piece->name && !back->name.empty(),
              "read into the library, chosen, named, its parameters read back");
        if (!entry) return 1;
        const auto laid = tools.lay_piece(*entry, track::piece_at({1500.0, 100.0, 300.0}, 0.0), "Lay");
        check(laid.object.has_value(), "laid: " + laid.error);
        // The laid piece names the file: it is what the library reads there.
        const auto* laid_object = laid.object ? world.find(*laid.object) : nullptr;
        const auto* laid_piece = laid_object ? laid_object->get<track::TrackPiece>() : nullptr;
        check(laid_piece && track::piece_key(laid_piece->piece.path) == track::piece_key(path), "the laid piece names its file");
        const auto heel_x = [&]() {
            const auto* own = tools.own_piece(path);
            // Its length (the straight route's end): R's (the heel's offset is the frog's, R or not).
            return own && own->piece->connectors.size() == 3 ? static_cast<double>(own->piece->connectors[1].position.z) : -1.0;
        };
        const double before = heel_x();
        p.radius = 150.0;
        std::string again;
        check(tools.save_turnout(p, path, why, &again) && again == path && heel_x() > 0.0 && std::abs(heel_x() - before) > 1e-3,
              "made again with R 150: the laid piece follows: " + why);
        auto wide = p;
        wide.radius = 3000.0;
        check(!tools.save_turnout(wide, {}, why) && why == ui::tr("the switch curve runs past the frog: take a smaller radius or a larger N"),
              "a curve past the frog refused: " + why);
        check(!tools.save_turnout(p, "Track/none.trackpiece.json5", why), "made again over a file not made by parameters: refused");
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        tools.add_tools(endpoint);
        bool failed = false;
        auto answer = call_tool(endpoint, "track_turnout", R"({"mark":11,"radius":300})", &failed);
        check(!failed && answer.find("\"clearance\"") != std::string::npos && answer.find("\"piece\"") == std::string::npos,
              "track_turnout: the design alone: " + answer);
        answer = call_tool(endpoint, "track_turnout", R"({"mark":11,"radius":300,"left":true,"save":true})", &failed);
        check(!failed && answer.find("turnout_1-11_R300_left.trackpiece.json5") != std::string::npos, "track_turnout save: " + answer);
        answer = call_tool(endpoint, "track_turnout", R"({"read":")" + path + R"(","tail":6,"remake":")" + path + R"("})", &failed);
        check(!failed && tools.turnout_of(path) && tools.turnout_of(path)->tail == 6.0 && tools.turnout_of(path)->radius == 150.0,
              "track_turnout remake: its parameters, the tail changed: " + answer);
        answer = call_tool(endpoint, "track_turnout", R"({"mark":11,"radius":3000})", &failed);
        check(failed, "track_turnout: a curve past the frog an error: " + answer);
    }

    fs::remove_all(work, ec);
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "editor track: ok\n";
    return 0;
}
