// Projects and building them into routes (docs/editor.md, 2.3): the
// project file, the build's rules, skipping what has not changed, a new
// rule version, deleted sources, import settings, another program's model
// and the files beside it (coming, going, moved, saved meanwhile, out of the
// project), the manifest, the atomic write, the mounting of ROUTES_OPENRTS,
// the track scene built into the route's track database. With an RTS root: a
// real shape built with its .sd and loaded back through the VFS.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <openrts/assets/container.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/ace_writer.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/build.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/library.hpp>
#include <openrts/track/network.hpp>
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

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::size_t count(const project::BuildReport& r, project::SourceState::State state) {
    return static_cast<std::size_t>(std::count_if(r.sources.begin(), r.sources.end(), [&](const auto& s) { return s.state == state; }));
}

void project_file_checks(const fs::path& work) {
    std::string error;
    check(project::valid_route_id("Kuban_openrts") && !project::valid_route_id("a/b") && !project::valid_route_id(".x") && !project::valid_route_id(""),
          "route ids");
    for (const auto& [name, id] : std::initializer_list<std::pair<const char*, const char*>>{{"Новый путь 2", "Novyy_put_2"},
                                                                                             {"Щёлково — Ёлкино", "Shchelkovo_Elkino"},
                                                                                             {"Київ-Їжак Ґава", "Kiyiv-Yizhak_Gava"},
                                                                                             {"  .a/b: Test. ", "ab_Test."},
                                                                                             {"線路", ""},
                                                                                             {"ЖÐ", "Zh"}})
        check(project::route_id_of(name) == id, std::string("the id of a name: ") + name + " -> " + project::route_id_of(name));
    std::string long_name;
    for (int i = 0; i < 40; ++i) long_name += "Щ";
    check(project::valid_route_id(project::route_id_of(long_name)), "a long name's id is no longer than one may be");
    const auto made = project::create_project(work / "p", "Проект", "Test_route", error);
    check(made.has_value(), "a project is made: " + error);
    check(!project::create_project(work / "p", "again", "Test_route", error).has_value(), "not twice in one folder");
    auto loaded = project::load_project(work / "p", error);
    check(loaded && loaded->name == "Проект" && loaded->id == "Test_route" && loaded->drop_folders.at("models") == "Content/Models",
          "the project reads back: " + error);
    if (loaded) {
        loaded->start_tile_x = -6085;
        loaded->start_tile_z = 14945;
        loaded->mounts = {"Common_route"};
        loaded->converted_from = "ROUTES/Kuban_RTS";
        check(project::save_project(*loaded, error), "saved");
        const auto again = project::load_project(work / "p", error);
        check(again && again->start_tile_x == -6085 && again->start_tile_z == 14945 && again->mounts.size() == 1 && again->converted_from == "ROUTES/Kuban_RTS",
              "its fields read back");
        check(again && again->track_limits == project::TrackLimits{} && project::project_text(*again).find("track_limits") == std::string::npos,
              "the track limits' defaults, not written");
        loaded->track_limits.min_radius_station = 120.0;
        loaded->track_limits.max_grade_station = 2.5;
        loaded->track_limits.listed = true;
        check(project::save_project(*loaded, error), "saved with track limits");
        const auto limited = project::load_project(work / "p", error);
        check(limited && limited->track_limits == loaded->track_limits && limited->track_limits.listed, "the track limits read back: " + error);
        // A new tile's height and ground (the Ground window's "Add ground").
        check(limited && limited->new_ground.empty() && project::project_text(*limited).find("new_ground") == std::string::npos,
              "no new ground: not written");
        loaded->new_ground = {.height = 112.25, .material = "TERRTEX/grass.material.json5", .tiling = 6.0};
        check(project::save_project(*loaded, error), "saved with a new ground");
        const auto grounded = project::load_project(work / "p", error);
        check(grounded && grounded->new_ground == loaded->new_ground, "the new ground read back: " + error);
        loaded->new_ground = {.texture = "terrain.ace", .microtexture = "micro2.ace"};
        check(project::save_project(*loaded, error), "saved with an MSTS texture");
        const auto textured = project::load_project(work / "p", error);
        check(textured && textured->new_ground == loaded->new_ground && !textured->new_ground.height, "the texture read back: " + error);
    }
    write(work / "limits" / "project.json5", "{ format: \"openrts-project/1\", id: \"x\", track_limits: { min_radius: 300 } }");
    check(!project::load_project(work / "limits", error).has_value() && error.find("min_radius") != std::string::npos,
          "an unknown track limit told: " + error);
    write(work / "bad" / "project.json5", "{ format: \"openrts-project/1\", id: \"x\", colour: 3 }");
    check(!project::load_project(work / "bad", error).has_value() && error.find("line 1") != std::string::npos, "an unknown field is told with its place: " + error);
}

// The track scene built into the route's track database (docs/editor.md
// stage 4, part 6): its files in MSTS form, its numbers kept from build to
// build, Content's tsection.dat not carried as it is.
void track_build_checks(const fs::path& work) {
    std::string error;
    auto p = *project::create_project(work / "trackproj", "Track", "Track_route", error);
    const auto content = p.content();
    write(content / "Track_route.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Track_route ) )\n");
    write(content / "tsection.dat", "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\n");
    // An installation's GLOBAL tsection.dat: a straight of 10 m.
    const auto installation = work / "track_install";
    write(installation / "GLOBAL" / "tsection.dat",
          "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackSections ( 1\r\n\tTrackSection ( 1 SectionSize ( 1.5 10 ) )\r\n)\r\n"
          "TrackShapes ( 1\r\n\tTrackShape ( 1\r\n\t\tFileName ( straight.s )\r\n\t\tNumPaths ( 1 )\r\n\t\tSectionIdx ( 1 0 0 0 0 1 )\r\n\t)\r\n)\r\n");
    // Two straights and a drawn alignment of 50 m after them.
    scene::Scene s;
    auto& a = s.create("a");
    a.add<track::TrackPiece>().msts_shape = 1;
    auto& b = s.create("b");
    b.transform().position = {0.0, 0.0, 10.0};
    b.add<track::TrackPiece>().msts_shape = 1;
    track::join(a, 1, b, 0);
    auto& line = s.create("line");
    line.transform().position = {0.0, 0.0, 20.0};
    line.add<track::TrackAlignment>().points = {{{0.0, 0.0}}, {{0.0, 50.0}}};
    track::join(b, 1, line, 0);
    write(p.scenes() / "track.scene.json5", scene::save_scene(s));

    const auto out = installation / "ROUTES_OPENRTS" / "Track_route";
    project::BuildOptions options{.installation = installation, .output = out, .version = "test"};
    auto r = project::build_project(p, options);
    check(r.error.empty() && r.failed == 0, "the track built: " + r.error + (r.sources.empty() ? std::string() : " " + r.sources.front().message));
    const auto database = formats::parse_track_database(read(out / "Track_route.tdb"));
    check(database.ok() && database.nodes.size() == 4, "the route's track database: a vector node and two ends (" + database.error + ")");
    const auto sections = formats::parse_track_sections(read(out / "tsection.dat"));
    check(sections.ok() && !sections.sections.empty(), "the route's tsection.dat: the alignment's own sections");
    const auto ids = read(p.scenes() / track::track_ids_file_name);
    check(ids.find("openrts.track_ids") != std::string::npos, "the numbers kept in Scenes/track_ids.json5");
    // Built again: the numbers the same, nothing written again.
    const auto before = read(out / "Track_route.tdb");
    r = project::build_project(p, options);
    check(r.failed == 0 && read(out / "Track_route.tdb") == before && read(p.scenes() / track::track_ids_file_name) == ids, "built again the same");
    // The alignment longer: the same numbers.
    line.get<track::TrackAlignment>()->points.back().position.y = 80.0;
    write(p.scenes() / "track.scene.json5", scene::save_scene(s));
    r = project::build_project(p, options);
    const auto longer = formats::parse_track_database(read(out / "Track_route.tdb"));
    check(r.failed == 0 && longer.ok() && longer.nodes.size() == 4 && read(p.scenes() / track::track_ids_file_name) == ids,
          "a longer alignment keeps its numbers");

    // Part 7: an own turnout (Content/Track, no model) after the
    // alignment: an own TrackShape of the route's tsection.dat, its
    // junction naming it; the game's RouteContent draws it as its paths.
    formats::TrackSectionLibrary turnouts;
    turnouts.sections[2] = {.index = 2, .gauge = 1.5f, .length = 20.0f};
    turnouts.sections[3] = {.index = 3, .gauge = 1.5f, .length = 26.18f, .radius = 300.0f, .angle_degrees = 5.0f, .curved = true};
    formats::TrackShapeDefinition shape;
    shape.index = 2;
    shape.file_name = "turnout.s";
    shape.main_route = 0;
    shape.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {2}}, {{0.0f, 0.0f, 0.0f}, 0.0f, {3}}};
    turnouts.shapes[2] = shape;
    std::string piece_error;
    auto piece_text = track::shape_piece_text(shape, turnouts, piece_error);
    check(!piece_text.empty(), "a shape as an own piece's text: " + piece_error);
    const std::string named = "model: \"turnout.s\"";
    if (const auto at = piece_text.find(named); at != std::string::npos) piece_text.replace(at, named.size(), "model: \"\"");
    write(content / "Track" / "Turnout.trackpiece.json5", piece_text);
    auto& own = s.create("own turnout");
    own.transform().position = {0.0, 0.0, 100.0};
    own.add<track::TrackPiece>().piece.path = "Track/Turnout.trackpiece.json5";
    track::join(line, 1, own, 0);
    write(p.scenes() / "track.scene.json5", scene::save_scene(s));
    r = project::build_project(p, options);
    check(r.failed == 0 && r.error.empty(), "built with an own piece: " + r.error + (r.sources.empty() ? std::string() : " " + r.sources.front().message));
    const auto with_own = formats::parse_track_database(read(out / "Track_route.tdb"));
    const auto own_sections = formats::parse_track_sections(read(out / "tsection.dat"));
    const formats::TrackShapeDefinition* own_shape = nullptr;
    for (const auto& [index, candidate] : own_sections.shapes)
        if (candidate.file_name == "Turnout.trackpiece.json5") own_shape = &candidate;
    check(own_sections.ok() && own_shape && own_shape->index == 2 && own_shape->paths.size() == 2 && own_shape->main_route == 0u,
          "the route's tsection.dat: the own turnout as TrackShape 2 (after GLOBAL's 1), its two paths");
    std::size_t own_junctions = 0;
    for (const auto& node : with_own.nodes)
        if (node.kind == formats::TrackNodeKind::junction && own_shape && node.junction_shape == own_shape->index) ++own_junctions;
    check(with_own.ok() && own_junctions == 1, "its junction names the own shape (" + with_own.error + ")");
    check(fs::exists(out / "Track" / "Turnout.trackpiece.json5"), "the piece's file carried into the route");
    core::Vfs vfs;
    core::mount_installation(vfs, installation, core::load_installation_config(installation));
    vfs.build_index();
    const auto route = assets::RouteContent::open(vfs, *core::VirtualPath::parse("ROUTES/Track_route"));
    std::size_t curves = 0;
    for (const auto& placement : route->track_placements(0, 0))
        if (placement.kind == formats::WorldObjectKind::dynamic_track && std::abs(placement.position.z - 100.0) < 0.5) ++curves;
    check(curves == 2, "the game draws the own turnout as its two paths (" + std::to_string(curves) + ")");

    // Stage 5: a signal on the alignment, its head with no number; its
    // tile's copy (as a converted route's tile keeps it) left out.
    formats::WorldTile tile;
    formats::WorldObjectPlacement copy;
    copy.kind = formats::WorldObjectKind::signal;
    copy.uid = 77;
    copy.shape_file = "signal.s";
    copy.position.z = 40.0f;
    copy.signal_units = {{0, 5}};
    tile.objects.push_back(copy);
    write(p.scenes() / "tiles" / assets::tile_scene_name(0, 0), scene::save_scene(*assets::world_tile_to_scene(tile)));
    auto& signal = s.create("signal");
    signal.transform().position = {3.0, 0.0, 40.0};
    auto& link = signal.add<scene::MstsLink>();
    link.uid = 77;
    signal.add<scene::Model>().file.path = "signal.s";
    auto& attachment = signal.add<track::TrackAttachment>();
    attachment.track = reflect::ObjectRef{line.id()};
    attachment.distance = 20.0;
    attachment.sideways = 3.0;
    signal.add<track::TrackSignal>().heads = {{.sub_object = 0, .type = "T1"}};
    write(p.scenes() / "track.scene.json5", scene::save_scene(s));
    r = project::build_project(p, options);
    check(r.failed == 0 && r.error.empty(), "built with a signal: " + r.error + (r.sources.empty() ? std::string() : " " + r.sources.front().message));
    const auto with_signal = formats::parse_track_database(read(out / "Track_route.tdb"));
    std::optional<std::uint32_t> signal_item;
    for (const auto& item : with_signal.items)
        if (item.kind == formats::TrackItemKind::signal && item.name == "T1") signal_item = item.id;
    bool on_node = false;
    for (const auto& node : with_signal.nodes)
        on_node = on_node || (signal_item && std::find(node.items.begin(), node.items.end(), *signal_item) != node.items.end());
    check(with_signal.ok() && signal_item && on_node, "the signal's head a SignalItem on its node");
    check(read(p.scenes() / track::track_ids_file_name).find("\"s ") != std::string::npos, "its number kept in track_ids.json5");
    core::Vfs signal_vfs;
    core::mount_installation(signal_vfs, installation, core::load_installation_config(installation));
    signal_vfs.build_index();
    const auto signal_route = assets::RouteContent::open(signal_vfs, *core::VirtualPath::parse("ROUTES/Track_route"));
    std::size_t signals = 0;
    bool names_item = false;
    if (const auto file = signal_route->world_tile_file(0, 0))
        for (const auto& placement : signal_route->read_world_tile(*file).objects)
            if (placement.kind == formats::WorldObjectKind::signal) {
                ++signals;
                names_item = placement.uid == 77 && placement.signal_units.size() == 1 && signal_item && placement.signal_units[0].track_item == *signal_item;
            }
    check(signals == 1 && names_item, "the game has the track scene's signal (its tile's UiD, naming its item), not the tile's copy (" + std::to_string(signals) + ")");
}

void build_checks(const fs::path& work) {
    std::string error;
    auto p = *project::create_project(work / "proj", "Test", "Test_route", error);
    const auto content = p.content();
    write(content / "TEXTURES" / "a.png", formats::encode_png(2, 2, {1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255, 10, 11, 12, 255}));
    write(content / "TEXTURES" / "b.png", formats::encode_png(4, 4, std::vector<std::uint8_t>(64, 200)));
    write(content / "TEXTURES" / "b.png.import.json5", "{ max_size: 2 }");
    write(content / "Test_route.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Test_route ) )\n");
    write(content / "WORLD" / "w-000001+000002.w", "world");
    write(content / "PATHS" / "a.pat", "path");
    const auto out = work / "out" / "Test_route";
    project::BuildOptions options{.output = out, .jobs = 3, .version = "test"};
    auto r = project::build_project(p, options);
    check(r.error.empty() && r.failed == 0, "the first build: " + r.error);
    check(count(r, project::SourceState::State::built) == 2 && count(r, project::SourceState::State::carried) == 3, "two textures built, three files carried");
    check(fs::exists(out / "TEXTURES" / "a.png.orc") && !fs::exists(out / "TEXTURES" / "a.png"), "a texture is built, its source not carried");
    check(!fs::exists(out / "TEXTURES" / "b.png.import.json5"), "import settings are not carried");
    check(read(out / "PATHS" / "a.pat") == "path", "a file carried as it is");
    {
        std::string e;
        const auto c = assets::read_container(read(out / "TEXTURES" / "b.png.orc"), e);
        const auto t = c ? assets::texture_from_container(*c, e) : std::nullopt;
        check(t && t->image.width == 2 && t->image.height == 2, "max_size halves the texture");
    }
    const auto manifest = project::read_manifest(read(out / "route.orc"), error);
    check(manifest && manifest->id == "Test_route" && manifest->version == "test" && manifest->build == 1 && manifest->tiles.size() == 1
              && manifest->tiles[0] == std::pair<std::int32_t, std::int32_t>{-1, 2} && manifest->description.find("Tr_RouteFile") != std::string::npos
              && manifest->hash == r.hash,
          "the manifest: " + error);

    // Nothing changed: nothing built.
    r = project::build_project(p, options);
    check(r.built == 0 && r.skipped == 5 && r.failed == 0, "a second build skips everything (" + std::to_string(r.built) + " built)");
    // One file changed: one output.
    write(content / "TEXTURES" / "a.png", formats::encode_png(1, 1, {9, 9, 9, 255}));
    r = project::build_project(p, options);
    check(r.built == 1 && r.skipped == 4, "one file changed, one built (" + std::to_string(r.built) + ")");
    // Its settings changed: built again.
    write(content / "TEXTURES" / "b.png.import.json5", "{ max_size: 1 }");
    r = project::build_project(p, options);
    check(r.built == 1, "a changed setting builds its file again");
    // A new rule version (the salt stands for it): everything again.
    options.salt = 1;
    r = project::build_project(p, options);
    check(r.built == 5 && r.skipped == 0, "a new version builds everything again");
    // A source gone: its output too.
    fs::remove(content / "PATHS" / "a.pat");
    r = project::build_project(p, options);
    check(!fs::exists(out / "PATHS" / "a.pat") && !fs::exists(out / "PATHS") && r.deleted.size() == 1, "the output of a deleted source is deleted");
    // A wrong setting: that file fails, its old output stays.
    write(content / "TEXTURES" / "b.png.import.json5", "{ max_size: \"big\" }");
    r = project::build_project(p, options);
    check(r.failed == 1 && fs::exists(out / "TEXTURES" / "b.png.orc"), "a wrong setting fails the file, its last output kept");
    const auto failed = std::find_if(r.sources.begin(), r.sources.end(), [](const auto& s) { return s.state == project::SourceState::State::failed; });
    check(failed != r.sources.end() && failed->message.find("max_size") != std::string::npos, "and says why");
    write(content / "TEXTURES" / "b.png.import.json5", "{ max_size: 1 }");
    // A partial build (the hot reload's): that file only.
    write(content / "TEXTURES" / "a.png", formats::encode_png(1, 1, {1, 1, 1, 255}));
    options.only = {{project::Root::content, "TEXTURES/a.png"}};
    r = project::build_project(p, options);
    check(r.sources.size() == 1 && r.built == 1 && fs::exists(out / "TEXTURES" / "b.png.orc"), "a partial build touches only its file");
    // A folder named: the files in it.
    write(content / "TEXTURES" / "a.png", formats::encode_png(1, 1, {2, 2, 2, 255}));
    options.only = {{project::Root::content, "TEXTURES"}};
    r = project::build_project(p, options);
    // b.png too: its last build failed (the wrong setting), now it is right.
    check(r.sources.size() == 2 && r.built == 2, "a folder named builds its files (" + std::to_string(r.built) + ")");
    options.only.clear();
    // Library deleted: everything built again, nothing lost.
    fs::remove_all(p.library());
    r = project::build_project(p, options);
    check(r.ok() && r.built == 4, "without Library everything is built again");
}

// Another program's model in a build (assets/model_import.hpp): the files
// its importer looked at count, so a changed .mtl and an image that was
// missing and came build it again; its settings; a broken one fails, says
// why and leaves the last output.
void imported_model_checks(const fs::path& work) {
    std::string error;
    auto p = *project::create_project(work / "models", "Models", "Test_models", error);
    const auto folder = p.content() / "Models" / "wall";
    const std::string obj = "mtllib Wall.mtl\nv 0 0 0\nv 200 0 0\nv 200 100 0\nvt 0 0\nvt 1 0\nvt 1 1\nusemtl Paint\nf 1/1 2/2 3/3\n";
    write(folder / "wall.obj", obj);
    write(folder / "wall.mtl", "newmtl Paint\nKd 1 0 0\n");
    const auto out = work / "out" / "Test_models";
    project::BuildOptions options{.output = out, .jobs = 2, .version = "test"};
    project::BuildReport r;
    const project::Source source{project::Root::content, "Models/wall/wall.obj"};
    const auto built = [&](const project::SourceState::State state) {
        r = project::build_project(p, options);
        const auto it = std::find_if(r.sources.begin(), r.sources.end(), [&](const auto& s) { return s.source == source; });
        return it != r.sources.end() && it->state == state;
    };
    const auto notes = [&](const assets::ImportText text) {
        for (const auto& s : r.sources)
            if (s.source == source) return std::any_of(s.notes.begin(), s.notes.end(), [&](const auto& n) { return n.text == text; });
        return false;
    };
    const auto model = [&] {
        std::string e;
        const auto c = assets::read_container(read(out / "Models" / "wall" / "wall.obj.orc"), e);
        auto m = c ? assets::model_from_container(*c, e) : std::nullopt;
        check(m && !m->images.empty(), "the model built: " + e);
        return m && !m->images.empty() ? std::move(*m) : assets::Model{.images = {""}};
    };
    using State = project::SourceState::State;
    check(built(State::built) && r.failed == 0, "an OBJ is built");
    check(notes(assets::ImportText::unit_centimetres) && std::abs(model().bounds_high[0] - 2.0f) < 1e-4f, "200 of its units are 2 m, and said");
    check(model().images[0] == "wall.obj.colour0.png" && fs::exists(out / "Models" / "wall" / "wall.obj.colour0.png.orc"), "its material's colour beside it");
    check(built(State::skipped) && r.built == 0, "nothing changed, nothing built");
    // Its .mtl changed, its name in other letters.
    write(folder / "wall.mtl", "newmtl Paint\nKd 1 0 0\nmap_Kd Paint.png\n");
    check(built(State::built) && notes(assets::ImportText::texture_missing), "a changed .mtl builds its model; the image it misses is said");
    check(built(State::skipped), "a missing image is no reason to build again");
    // The image comes: the hot reload names only it.
    write(folder / "paint.png", formats::encode_png(1, 1, {9, 9, 9, 255}));
    options.only = {{project::Root::content, "Models/wall/paint.png"}};
    check(built(State::built) && !notes(assets::ImportText::texture_missing) && model().images[0] == "Paint.png", "the image came: the model with it");
    options.only.clear();
    check(built(State::skipped) && r.built == 0, "all of it built");
    write(folder / "paint.png", formats::encode_png(1, 1, {8, 8, 8, 255}));
    check(built(State::built) && r.built == 2, "an image it looks at (is any of it clear) changed: the model with it");
    // Settings.
    write(folder / "wall.obj.import.json5", "{ unit: \"m\", up: \"z\", on_ground: true }");
    check(built(State::built) && !notes(assets::ImportText::unit_centimetres), "its settings: nothing to guess");
    const auto lying = model();
    check(std::abs(lying.bounds_high[0] - 100.0f) < 1e-3f && std::abs(lying.bounds_low[0] + 100.0f) < 1e-3f && std::abs(lying.bounds_low[1]) < 1e-3f
              && std::abs(lying.bounds_high[1]) < 1e-3f && std::abs(lying.bounds_high[2] - 50.0f) < 1e-3f,
          "metres, z up, on the ground in the middle: " + std::to_string(lying.bounds_low[0]) + " " + std::to_string(lying.bounds_high[1]) + " "
              + std::to_string(lying.bounds_high[2]));
    // A broken one.
    write(folder / "wall.obj", "just words\n");
    check(built(State::failed) && notes(assets::ImportText::not_obj) && fs::exists(out / "Models" / "wall" / "wall.obj.orc"), "a broken OBJ fails, says why, its last output kept");
    write(folder / "wall.obj", obj);
    check(built(State::built), "mended");
}

// Shared materials (project/materials.hpp): written out into the models'
// own files with their maps found from there, instead of the model's own
// ones; a changed one builds the models it lies on again, not their meshes.
void shared_material_checks(const fs::path& work) {
    std::string error;
    auto p = *project::create_project(work / "shared", "Shared", "Test_shared", error);
    const auto content = p.content();
    write(content / "Models" / "wall" / "wall.obj", "mtllib wall.mtl\nv 0 0 0\nv 2 0 0\nv 2 1 0\nv 0 1 0\nusemtl Paint\nf 1 2 3\nusemtl Glass\nf 1 3 4\n");
    write(content / "Models" / "wall" / "wall.mtl", "newmtl Paint\nKd 1 0 0\nNs 100\nnewmtl Glass\nKd 0 0 1\nNs 500\n");
    write(content / "Materials" / "steel.material.json5",
          "{ format: \"openrts-material/1\", base_color: null, base_color_factor: [0.5, 0.5, 0.5], metallic: 1, roughness: 0.3, normal: \"maps/scratches.png\" }");
    write(content / "Models" / "wall" / "wall.obj.material.json5",
          "{ format: \"openrts-shape-material/1\", primitives: [ { match: { name: \"Paint\" }, material: \"../../Materials/steel.material.json5\", roughness: 0.4 } ] }");
    const auto out = work / "out" / "Test_shared";
    project::BuildOptions options{.output = out, .jobs = 2, .version = "test"};
    project::BuildReport r;
    using State = project::SourceState::State;
    const auto of = [](const std::string& source) { return project::Source{project::Root::content, source}; };
    const auto state = [&](const std::string& source) {
        const auto it = std::find_if(r.sources.begin(), r.sources.end(), [&](const auto& s) { return s.source == of(source); });
        return it != r.sources.end() ? std::optional(it->state) : std::nullopt;
    };
    const auto build = [&] { r = project::build_project(p, options); };
    const std::string model = "Models/wall/wall.obj", own = model + ".material.json5", steel = "Materials/steel.material.json5";
    const auto entries = [&] { return formats::parse_shape_material(read(out / "Models" / "wall" / "wall.obj.material.json5"), "Models/wall/wall.obj.material.json5"); };
    const auto patches = [&] {
        std::string e;
        const auto c = assets::read_container(read(out / "Models" / "wall" / "wall.obj.orc"), e);
        const auto m = c ? assets::model_from_container(*c, e) : std::nullopt;
        check(m.has_value() && m->materials.size() == 2, "the model built: " + e);
        return m ? m->material_patches : std::vector<formats::MaterialPatch>{};
    };
    build();
    check(r.failed == 0 && state(own) == State::built && state(steel) == State::built, "a model's file with a shared material, and the shared one, are built");
    auto written = entries();
    check(written.ok() && written.warnings.empty() && written.primitives.size() == 1 && !written.primitives[0].material, "the game reads it cleanly");
    if (written.primitives.size() == 1) {
        const auto& patch = written.primitives[0].patch;
        check(patch.metallic == 1.0f && patch.roughness == 0.4f && patch.specular == 1.0f, "its numbers, the entry's own over them");
        check(patch.normal && patch.normal->path == "../../Materials/maps/scratches.png", "its map found from the model's folder: " + (patch.normal ? patch.normal->path : ""));
        check(patch.base_color && patch.base_color->path == "../../Materials/steel.material.png" && patch.base_color_factor == std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f},
              "no picture: its colour's");
    }
    {
        std::string e;
        const auto c = assets::read_container(read(out / "Materials" / "steel.material.png.orc"), e);
        const auto picture = c ? assets::texture_from_container(*c, e) : std::nullopt;
        check(picture && !picture->image.pixels.empty() && picture->image.pixels[0] == 186 && picture->image.pixels[3] == 255,
              "the colour's picture: 0.5 is 186 of 255 as a texture has it: " + e);
    }
    const auto parts = patches();
    check(parts.size() == 2 && parts[0].empty() != parts[1].empty(), "the part's own material gave way, the other's stayed");
    build();
    check(r.built == 0 && r.failed == 0, "nothing changed, nothing built");
    // The shared one changed: the model's file with it, the mesh not.
    write(content / "Materials" / "steel.material.json5", "{ format: \"openrts-material/1\", base_color_factor: [0.2, 0.2, 0.2], metallic: 1, roughness: 0.2 }");
    options.only = {of(steel)};
    build();
    check(state(own) == State::built && state(model) == State::skipped && state(steel) == State::carried, "a changed one: the models it lies on again, their meshes as they were");
    written = entries();
    check(written.primitives.size() == 1 && !written.primitives[0].patch.base_color && (*written.primitives[0].patch.base_color_factor)[0] == 0.2f
              && !fs::exists(out / "Materials" / "steel.material.png.orc"),
          "without a word of a picture: the part's own, tinted; the colour's picture gone");
    // A number of the model's own file changed: that file, not the mesh.
    write(content / "Models" / "wall" / "wall.obj.material.json5",
          "{ format: \"openrts-shape-material/1\", primitives: [ { match: { name: \"Paint\" }, material: \"../../Materials/steel.material.json5\", roughness: 0.5 } ] }");
    options.only = {of(own)};
    build();
    check(state(own) == State::built && state(model) != State::built && !entries().primitives.empty() && entries().primitives[0].patch.roughness == 0.5f, "a number of its own: its file alone");
    // Gone, and back.
    fs::rename(content / "Materials" / "steel.material.json5", content / "Materials" / "brass.txt");
    options.only.clear();
    build();
    const auto told = [&] {
        for (const auto& s : r.sources)
            if (s.source == of(own)) return std::any_of(s.notes.begin(), s.notes.end(), [](const auto& n) { return n.text == assets::ImportText::shared_missing; });
        return false;
    };
    check(told() && state(model) == State::built && !patches().empty() && !patches()[0].empty() && !patches()[1].empty(), "a shared one that is gone is said, the part's own back");
    fs::rename(content / "Materials" / "brass.txt", content / "Materials" / "steel.material.json5");
    options.only = {of(steel)};
    build();
    check(!told() && state(model) == State::built && state(own) == State::built, "it came back: the model with it");
    // No memory while the shared one is read, or it breaks there: the model's
    // file alone fails, in words, and is built once it can be.
    write(content / "Models" / "wall" / "wall.obj.material.json5",
          "{ format: \"openrts-shape-material/1\", primitives: [ { match: { name: \"Paint\" }, material: \"../../Materials/steel.material.json5\", roughness: 0.6 } ] }");
    options.only = {of(own)};
    for (const bool memory : {true, false}) {
        options.model_read = [memory](const fs::path& file) {
            if (file.filename() != "steel.material.json5") return;
            if (memory) throw std::bad_alloc();
            throw std::runtime_error("the disk went away");
        };
        build();
        const auto failed = std::find_if(r.sources.begin(), r.sources.end(), [&](const auto& s) { return s.source == of(own); });
        check(r.failed == 1 && failed != r.sources.end() && failed->state == State::failed
                  && failed->message.find(memory ? assets::import_text(assets::ImportText::too_big) : "the disk went away") != std::string::npos,
              "a shared one that breaks the reader: its model's file fails alone" + (failed != r.sources.end() ? ", " + failed->message : ""));
        check(!entries().primitives.empty() && entries().primitives[0].patch.roughness == 0.5f, "the last good one stays");
    }
    options.model_read = nullptr;
    build();
    check(state(own) == State::built && !entries().primitives.empty() && entries().primitives[0].patch.roughness == 0.6f, "and later it is built");

    check(project::rebased_path("a.png", "Materials/", "Models/wall/") == "../../Materials/a.png" && project::rebased_path("..\\t\\a.png", "Materials/", "") == "t/a.png"
              && project::rebased_path("a.png", "Models/", "Models/") == "a.png" && project::rebased_path("../../../GLOBAL/a.ace", "Materials/", "Models/") == "../../../GLOBAL/a.ace"
              && project::rebased_path("a.png", "Models/x/", "Models/wall/") == "../x/a.png",
          "a path from another folder");
    check(project::material_model("Models/wagon.GLB.material.json5") == "Models/wagon.GLB" && project::material_model("Materials/steel.material.json5").empty(),
          "whose file it is");
}

// One model with the files beside it in a project of its own, built again
// after each change of them.
struct ModelProject {
    project::Project p;
    project::BuildOptions options;
    std::string source; // under Content/
    project::SourceState last;
    std::string did; // what the last build said

    ModelProject(const fs::path& work, const std::string& id, const std::string& model) : source("Models/" + model) {
        std::string error;
        p = *project::create_project(work / id, id, id, error);
        options = {.output = work / "out" / id, .jobs = 2, .version = "test"};
    }
    // Under Content/Models/.
    [[nodiscard]] fs::path file(const std::string& name) const { return p.content() / "Models" / core::utf8_path(name); }
    // What became of it: "built", "skipped", "failed"; "" not asked for.
    std::string build(const std::vector<std::string>& only = {}) {
        options.only.clear();
        for (const auto& name : only) options.only.push_back({project::Root::content, name});
        const auto r = project::build_project(p, options);
        const auto it = std::find_if(r.sources.begin(), r.sources.end(), [&](const auto& s) { return s.source == project::Source{project::Root::content, source}; });
        last = it != r.sources.end() ? *it : project::SourceState{};
        using State = project::SourceState::State;
        did = it == r.sources.end()          ? r.error
              : last.state == State::built   ? "built"
              : last.state == State::skipped ? "skipped"
              : last.state == State::failed  ? "failed"
                                             : "carried";
        return did;
    }
    [[nodiscard]] bool says(const assets::ImportText text) const {
        return std::any_of(last.notes.begin(), last.notes.end(), [&](const auto& n) { return n.text == text; });
    }
    // A built file beside the model's: "wall.obj.colour0.png.orc".
    [[nodiscard]] std::string output(const std::string& name) const {
        return read(options.output / core::utf8_path(source.substr(0, source.rfind('/') + 1) + name));
    }
    [[nodiscard]] assets::Model model() const {
        std::string e;
        const auto c = assets::read_container(output(source.substr(source.rfind('/') + 1) + ".orc"), e);
        auto m = c ? assets::model_from_container(*c, e) : std::nullopt;
        check(m.has_value(), source + ", its built model: " + e);
        return m ? std::move(*m) : assets::Model{};
    }
    [[nodiscard]] std::string image() const {
        const auto m = model();
        return m.images.empty() ? std::string() : m.images[0];
    }
};

// The files beside a model: each place its importer would look in counts,
// whatever comes there, goes, moves or changes, and when.
void files_beside_models_checks(const fs::path& work) {
    using assets::ImportText;
    const auto wall = [](const std::string& libraries) {
        return "# units: m\n" + libraries + "v 0 0 0\nv 2 0 0\nv 2 1 0\nvt 0 0\nvt 1 0\nvt 1 1\nusemtl a\nf 1/1 2/2 3/3\n";
    };
    const auto red = formats::encode_png(1, 1, {255, 0, 0, 255}), green = formats::encode_png(1, 1, {0, 255, 0, 255});

    { // An image that comes later, to the folder the model names.
        ModelProject m(work, "Image_later", "wall/wall.obj");
        write(m.file("wall/wall.obj"), wall("mtllib wall.mtl\n"));
        write(m.file("wall/wall.mtl"), "newmtl a\nmap_Kd pics/Paint.png\n");
        check(m.build() == "built" && m.says(ImportText::texture_missing), "a model without its image");
        check(m.build() == "skipped", "an image still not there is no reason to build again");
        const auto image = m.file("wall/pics/paint.png");
        write(image, red);
        m.build({"Models/wall/pics"});
        check(m.did == "built" && !m.says(ImportText::texture_missing) && m.image() == "pics/Paint.png", "its image came, the folder named: " + m.image());
        check(m.build() == "skipped", "with its image: nothing to do");
        fs::remove(image);
        check(m.build() == "built" && m.says(ImportText::texture_missing), "its image gone");
        write(image, red);
        m.build();
        check(m.did == "built" && !m.says(ImportText::texture_missing) && m.image() == "pics/Paint.png", "its image back, all of it built: " + m.image());
        // The same image elsewhere: the model names the other place.
        write(m.file("wall/paint.png"), red);
        fs::remove(image);
        m.build();
        check(m.did == "built" && m.image() == "Paint.png", "its image beside it instead: " + m.image());
        write(image, green);
        m.build({"Models/wall/pics/paint.png"});
        check(m.did == "built" && m.image() == "pics/Paint.png", "a nearer one came: " + m.image());
    }
    // Its materials later: in a folder, the second of two, one nobody names.
    struct Later {
        std::string id, libraries, file;
    };
    for (const auto& l : {Later{"Library_folder", "mtllib materials\\wall.mtl\n", "materials/wall.mtl"}, Later{"Library_second", "mtllib one.mtl two.mtl\n", "two.mtl"}, Later{"Library_own", "", "wall.mtl"}}) {
        for (const bool named : {true, false}) {
            ModelProject m(work, l.id + (named ? "_named" : "_all"), "wall/wall.obj");
            write(m.file("wall/wall.obj"), wall(l.libraries));
            write(m.file("wall/one.mtl"), "newmtl b\nKd 0 0 1\n");
            check(m.build() == "built" && m.says(ImportText::file_missing), l.id + ": an .mtl that is not there is said");
            check(m.build() == "skipped", l.id + ": and not looked for again");
            write(m.file("wall/" + l.file), "newmtl a\nKd 0 1 0\n");
            check(m.build(named ? std::vector<std::string>{"Models/wall/" + l.file} : std::vector<std::string>{}) == "built" && !m.says(ImportText::file_missing) && !m.says(ImportText::material_missing),
                  l.id + (named ? ": it came, named" : ": it came, all of it built"));
            check(m.build() == "skipped", l.id + ": with it nothing to do");
        }
    }
    { // A file saved while the model is being built: that is the next build's.
        ModelProject m(work, "Saved_meanwhile", "wall/wall.obj");
        write(m.file("wall/wall.obj"), wall("mtllib wall.mtl\n"));
        write(m.file("wall/wall.mtl"), "newmtl a\nKd 1 0 0\n");
        bool saved = false;
        m.options.model_read = [&](const fs::path& file) {
            if (file.extension() == ".mtl" && !std::exchange(saved, true)) write(file, "newmtl a\nKd 0 1 0\n");
        };
        check(m.build() == "built" && saved, "a build with its .mtl saved meanwhile");
        const auto before = m.output("wall.obj.colour0.png.orc");
        check(m.build() == "built" && !before.empty() && m.output("wall.obj.colour0.png.orc") != before, "what was saved meanwhile is built after");
        check(m.build() == "skipped", "and once");
        // The same of an image it looks into, and of a buffer.
        write(m.file("wall/paint.png"), red);
        write(m.file("wall/wall.mtl"), "newmtl a\nmap_Kd paint.png\n");
        saved = false;
        m.options.model_read = [&](const fs::path& file) {
            if (file.extension() == ".png" && !std::exchange(saved, true)) write(file, green);
        };
        check(m.build() == "built" && saved && m.build() == "built" && m.build() == "skipped", "an image saved meanwhile");
        ModelProject g(work, "Buffer_meanwhile", "part/part.gltf");
        auto bin = model_files::gltf_parts().bin;
        write(g.file("part/part.gltf"), model_files::make_gltf());
        write(g.file("part/part.bin"), bin);
        saved = false;
        g.options.model_read = [&](const fs::path& file) {
            if (file.extension() != ".bin" || std::exchange(saved, true)) return;
            bin[15] = '\x40'; // the second corner's x: 1 to 3
            bin[14] = '\x40';
            write(file, bin);
        };
        g.build();
        check(g.did == "built" && saved && g.model().bounds_high[0] < 2.0f, "a buffer saved meanwhile, " + g.last.message);
        check(g.build() == "built" && g.model().bounds_high[0] > 2.5f && g.build() == "skipped", "is built after: " + std::to_string(g.model().bounds_high[0]));
    }
    { // No memory for one model, or its importer breaks: it alone fails, in words.
        ModelProject m(work, "Fails_alone", "wall/wall.obj");
        write(m.file("wall/wall.obj"), wall("mtllib wall.mtl\n"));
        write(m.file("wall/wall.mtl"), "newmtl a\nKd 1 0 0\n");
        write(m.file("fine.obj"), wall(""));
        for (const bool memory : {true, false}) {
            m.options.model_read = [memory](const fs::path&) {
                if (memory) throw std::bad_alloc();
                throw std::runtime_error("an importer broke");
            };
            check(m.build() == "failed" && m.says(memory ? ImportText::too_big : ImportText::damaged), "a model that breaks: " + m.did + " " + m.last.message);
        }
        check(!read(m.options.output / "Models" / "fine.obj.orc").empty() && m.output("wall.obj.orc").empty(), "the others are built");
        m.options.model_read = nullptr;
        check(m.build() == "built" && m.build() == "skipped", "and it, when it can be: " + m.last.message);
    }
    { // A glTF's buffer, on the disk in other letters: changed, cut short, gone, back.
        ModelProject m(work, "Buffer", "part/part.gltf");
        const auto bin = model_files::gltf_parts().bin;
        write(m.file("part/part.gltf"), model_files::make_gltf("Данные\\\\Кузов.bin"));
        const auto buffer = m.file("part/данные/кузов.BIN");
        write(buffer, bin);
        m.build();
        check(m.did == "built", "a buffer in Cyrillic, its path with a backslash: " + m.last.message);
        check(m.build() == "skipped", "and nothing to do then");
        auto longer = bin;
        longer[14] = longer[15] = '\x40';
        write(buffer, longer);
        m.build({"Models/part/данные/кузов.BIN"});
        check(m.did == "built" && m.model().bounds_high[0] > 2.5f, "changed: " + m.last.message);
        write(buffer, bin.substr(0, bin.size() / 2));
        m.build();
        check(m.did == "failed" && !m.last.message.empty() && !m.last.notes.empty(), "cut short, a failure in words: " + m.last.message);
        fs::remove(buffer);
        m.build();
        check(m.did == "failed" && m.says(ImportText::file_missing), "gone: " + m.last.message);
        check(m.model().bounds_high[0] > 2.5f, "its last good model kept");
        write(buffer, bin);
        m.build({"Models/part/данные"});
        check(m.did == "built" && m.model().bounds_high[0] < 2.0f, "back: " + m.last.message);
    }
    { // Names in other letters, Cyrillic too, as the game compares them.
        ModelProject m(work, "Letters", "вагон/Вагон.obj");
        write(m.file("вагон/Вагон.obj"), wall("mtllib ВАГОН.mtl\n"));
        write(m.file("вагон/вагон.MTL"), "newmtl a\nmap_Kd Текстуры\\Кузов.png\n");
        write(m.file("вагон/текстуры/кузов.PNG"), red);
        m.build();
        check(m.did == "built" && m.last.notes.empty() && core::fold_case(m.image()) == "текстуры/кузов.png", "found in other letters: " + m.image() + " " + m.last.message);
        check(m.build() == "skipped", "in other letters: nothing to do");
        write(m.file("вагон/текстуры/кузов.PNG"), green);
        check(m.build({"Models/ВАГОН/текстуры/кузов.PNG"}) == "built" && m.build() == "skipped", "in other letters: a change of it");
    }
    { // A folder of images moved as a whole: the watcher names only it.
        ModelProject m(work, "Folder_moved", "wall/wall.obj");
        write(m.file("wall/wall.obj"), wall("mtllib wall.mtl\n"));
        write(m.file("wall/wall.mtl"), "newmtl a\nmap_Kd textures/paint.png\n");
        write(m.file("wall/textures/paint.png"), red);
        m.build();
        check(m.did == "built" && m.last.notes.empty(), "a model with a folder of images: " + m.last.message);
        fs::rename(m.file("wall/textures"), m.file("spare"));
        check(m.build({"Models/wall/textures", "Models/spare"}) == "built" && m.says(ImportText::texture_missing), "the folder moved away");
        fs::rename(m.file("spare"), m.file("wall/textures"));
        check(m.build({"Models/wall/textures", "Models/spare"}) == "built" && m.last.notes.empty(), "and back");
        check(m.build({"Models/other"}).empty(), "another folder is not its");
    }
    { // A texture of RTS's own kind inside an FBX.
        ModelProject m(work, "Carried_ace", "wall/wall.fbx");
        const auto ace = formats::encode_ace(4, 4, std::vector<std::uint8_t>(4 * 4 * 4, 255), {});
        write(m.file("wall/wall.fbx"), model_files::binary_fbx(model_files::make_fbx({.image = "paint.ace", .image_bytes = ace.bytes})));
        m.build();
        check(m.did == "built" && m.last.notes.empty() && m.image() == "wall.fbx.image0.ace", "an .ace an FBX carries: " + m.image() + " " + m.last.message);
        std::string e;
        const auto c = assets::read_container(m.output("wall.fbx.image0.ace.orc"), e);
        const auto texture = c ? assets::texture_from_container(*c, e) : std::nullopt;
        check(texture && texture->image.width == 4 && texture->image.height == 4, "built as a texture beside the model: " + e);
    }
    { // Out of the project: not read, said as missing.
        ModelProject m(work, "Outward", "wall/wall.obj");
        write(work / "Outward" / "outside.mtl", "newmtl a\nKd 0 1 0\n");
        write(work / "Outward" / "secret.png", red);
        write(m.file("wall/wall.obj"), wall("mtllib ../../../outside.mtl ..\\..\\..\\outside.mtl wall.mtl\n"));
        write(m.file("wall/wall.mtl"),
              "newmtl a\nmap_Kd ../../../secret.png\nmap_Ke " + core::path_text(fs::absolute(work / "Outward" / "secret.png")) + "\nmap_Bump //server/share/secret.png\nmap_Pr \\\\server\\share\\secret.png\n");
        std::vector<fs::path> opened;
        m.options.model_read = [&](const fs::path& file) { opened.push_back(file); };
        m.build();
        check(m.did == "built" && m.says(ImportText::texture_missing), "paths that lead out of the project: " + m.last.message);
        check(opened.size() == 1 && opened[0].filename() == "wall.mtl", "nothing out of it is opened: " + std::to_string(opened.size()));
        ModelProject g(work, "Outward_buffer", "part/part.gltf");
        write(work / "Outward_buffer" / "outside.bin", model_files::gltf_parts().bin);
        for (const std::string uri : {"../../../outside.bin", "..%2F..%2F..%2Foutside.bin", "//server/share/outside.bin", "%5C%5Cserver/share/outside.bin", "C:/outside.bin", "file:///C:/outside.bin"}) {
            write(g.file("part/part.gltf"), model_files::make_gltf(uri));
            g.build();
            check(g.did == "failed" && !g.last.notes.empty(), "a buffer out of the project, " + uri + ": " + g.last.message);
        }
    }
}

// A project's route described by itself (testers 2026-12-09, v0.66.0: a
// new project's built route had no .trk, and the editor started on it
// closed at once): the build makes <id>.trk when no source gives one and
// drops it once one does; the route scene a new project gets in the editor
// gives the same file.
void own_route_checks(const fs::path& work) {
    std::string error;
    auto p = *project::create_project(work / "own-trk", "Своя", "Own_route", error);
    p.start_tile_x = -6085;
    p.start_tile_z = 14945;
    const auto out = work / "out" / "Own_route";
    project::BuildOptions options{.output = out, .jobs = 2, .version = "test"};
    auto r = project::build_project(p, options);
    auto made = formats::parse_route_definition(read(out / "Own_route.trk"));
    check(r.ok() && made.ok() && made.route_id == "Own_route" && made.name == "Своя" && made.start && made.start->tile_x == -6085 &&
              made.start->tile_z == 14945,
          "a project without a .trk: the build makes its own (" + r.error + made.error + ")");
    auto manifest = project::read_manifest(read(out / "route.orc"), error);
    check(manifest && manifest->description == read(out / "Own_route.trk"), "and the manifest describes the route by it");
    // A source's .trk of another name: the project's own goes.
    write(p.content() / "Other.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Other ) )\n");
    r = project::build_project(p, options);
    check(r.ok() && !fs::exists(out / "Own_route.trk") && fs::exists(out / "Other.trk"), "a source's .trk: the project's own is dropped");
    // The editor's new project: its route scene makes <id>.trk, kept by later builds.
    fs::remove(p.content() / "Other.trk");
    check(project::write_route_scene(p, error) && fs::exists(p.scenes() / "route.scene.json5"), "a route scene is written: " + error);
    r = project::build_project(p, options);
    made = formats::parse_route_definition(read(out / "Own_route.trk"));
    check(r.ok() && r.built == 1 && made.ok() && made.route_id == "Own_route" && made.start && made.start->tile_x == -6085,
          "the route scene's .trk (" + std::to_string(r.built) + " built)");
    check(std::abs(made.speed_limit - 120.0f / 3.6f) < 0.01f && std::abs(made.temp_restricted_speed - 25.0f / 3.6f) < 0.01f,
          "a new route's speeds: 120 km/h, 25 at a restriction (" + std::to_string(made.speed_limit) + ")");
    r = project::build_project(p, options);
    check(r.ok() && r.built == 0 && fs::exists(out / "Own_route.trk"), "and a build with nothing changed keeps it");
}

// Terrain/ (3.2): a tile's description built with its images, an image
// changed (a partial build names it) builds its tile again, the height
// sampler reads the built tile.
void terrain_checks(const fs::path& work) {
    std::string error;
    auto p = *project::create_project(work / "terrain-proj", "Terrain", "Terrain_route", error);
    write(p.content() / "Terrain_route.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Terrain_route ) )\n");
    auto tile = assets::flat_terrain_tile(3, -2, 150.0);
    tile.layers = {{.material = "MATERIALS/grass.material.json5"}};
    const auto sources = assets::terrain_tile_sources(tile);
    write(p.terrain() / "3_-2.terrain.json5", sources.description);
    for (const auto& [name, bytes] : sources.files) write(p.terrain() / name, bytes);
    // A .terrain.json5 among the content is carried as any file.
    write(p.content() / "notes" / "old.terrain.json5", "{}");
    const auto out = work / "terrain-out" / "Terrain_route";
    project::BuildOptions options{.output = out, .jobs = 2, .version = "test"};
    auto r = project::build_project(p, options);
    check(r.ok() && count(r, project::SourceState::State::built) == 1 && fs::exists(out / "Terrain" / "3_-2.terrain.json5.orc") && !fs::exists(out / "Terrain" / "3_-2.height.png"),
          "a terrain tile built, its images not carried: " + r.error + " (" + std::to_string(r.built) + " built, " + std::to_string(r.failed) + " failed" +
              [&] {
                  std::string all;
                  for (const auto& s : r.sources) all += "; " + project::shown_name(s.source) + " " + std::to_string(static_cast<int>(s.state)) + " " + s.message;
                  return all;
              }() + ")");
    check(fs::exists(out / "notes" / "old.terrain.json5"), "a .terrain.json5 outside Terrain/ carried");
    {
        std::string e;
        const auto c = assets::read_container(read(out / "Terrain" / "3_-2.terrain.json5.orc"), e);
        const auto t = c ? assets::terrain_tile_from_container(*c, e) : std::nullopt;
        check(t && t->tile_x == 3 && t->tile_z == -2 && t->layers.size() == 1 && std::abs(t->height(7, 9) - 150.0f) < 0.006f, "the built tile read: " + e);
    }
    r = project::build_project(p, options);
    check(r.built == 0, "a terrain tile unchanged is skipped");
    // Its heights edited elsewhere (25 m up, the same floor in the
    // description): the image named, the tile built again.
    tile.heights.assign(tile.heights.size(), 2500);
    write(p.terrain() / "3_-2.height.png", assets::terrain_tile_sources(tile).files.at("3_-2.height.png"));
    options.only = {{project::Root::terrain, "3_-2.height.png"}};
    r = project::build_project(p, options);
    check(r.built == 1 && r.sources.size() == 1, "a terrain image changed builds its tile (" + std::to_string(r.built) + ")");
    options.only.clear();
    // The sampler on the built route (its own tile; MSTS's TILES where none).
    {
        core::Vfs vfs;
        vfs.mount_directory(out);
        vfs.build_index();
        const assets::HeightField ground(assets::HeightField::route_tiles(vfs, core::VirtualPath{}));
        const auto h = ground.height(3, -2, 10.0, -20.0);
        check(h && std::abs(*h - 175.0f) < 0.006f, "the sampler reads the built tile");
        check(!ground.height(4, -2, 10.0, -20.0), "no ground where there is no tile");
    }
    // A broken image: the tile fails, its last output stays.
    write(p.terrain() / "3_-2.height.png", "not a png");
    r = project::build_project(p, options);
    check(r.failed == 1 && fs::exists(out / "Terrain" / "3_-2.terrain.json5.orc"), "a broken terrain image fails its tile, the last output kept");
}

// A glTF's axes (3.1): mirrored unless its settings say.
void import_settings_checks() {
    std::string error;
    const auto plain = project::parse_import_settings("{ scale: 2 }", error);
    check(plain && plain->mirror_z && plain->scale == 2.0f, "mirrored by default");
    const auto kept = project::parse_import_settings("{ mirror_z: false }", error);
    check(kept && !kept->mirror_z, "mirror_z: false keeps the axes");
    check(!project::parse_import_settings("{ mirror_z: 1 }", error) && error.find("mirror_z") != std::string::npos, "a wrong mirror_z refused");
    // Another program's models: units, axes; what the editor writes read back.
    const auto inches = project::parse_import_settings("{ unit: 'in', up: 'z', two_sided: true, on_ground: true }", error);
    check(inches && std::abs(inches->unit - 0.0254f) < 1e-6f && inches->up == assets::UpAxis::z && inches->two_sided && inches->on_ground, "inches, z up: " + error);
    check(!project::parse_import_settings("{ unit: 'mile' }", error) && error.find("unit") != std::string::npos, "an unknown unit refused");
    check(!project::parse_import_settings("{ unit: 0 }", error), "a unit of nothing refused");
    check(!project::parse_import_settings("{ up: 'x' }", error) && error.find("up") != std::string::npos, "x up refused");
    check(project::import_settings_text({}).empty(), "nothing to write of the defaults");
    project::ImportSettings all;
    all.unit = 0.01f;
    all.up = assets::UpAxis::y;
    all.scale = 0.5f;
    all.two_sided = all.on_ground = true;
    all.mirror_z = all.mipmaps = false;
    all.lod_distances = {50.0f, 300.0f};
    all.max_size = 1024;
    const auto again = project::parse_import_settings(project::import_settings_text(all), error);
    check(again && again->unit == all.unit && again->up == all.up && again->scale == all.scale && again->two_sided && again->on_ground && !again->mirror_z
              && !again->mipmaps && again->lod_distances == all.lod_distances && again->max_size == all.max_size,
          "written and read back: " + error);
    all = {};
    all.unit = 0.37f;
    const auto odd = project::parse_import_settings(project::import_settings_text(all), error);
    check(odd && std::abs(odd->unit - 0.37f) < 1e-6f, "a unit without a name: " + error);
}

void atomic_checks(const fs::path& work) {
    const auto file = work / "atomic" / "x.orc";
    check(project::write_file_atomically(file, "first"), "written");
    check(project::write_file_atomically(file, "second, longer"), "written over");
    check(read(file) == "second, longer", "the whole new text");
    // A write that cannot be finished (the target is a folder) leaves the
    // old one and no temporary file.
    fs::create_directories(work / "atomic" / "folder.orc");
    check(!project::write_file_atomically(work / "atomic" / "folder.orc", "x"), "a write over a folder fails");
    std::size_t temporaries = 0;
    for (const auto& e : fs::directory_iterator(work / "atomic"))
        if (e.path().filename().string().find(".tmp-") != std::string::npos) ++temporaries;
    check(temporaries == 0, "no temporary file left");
}

// A route's shared content (docs/editor.md, 2.4).
void route_content_checks(const fs::path& work) {
    const auto root = work / "content-install";
    const std::string tile_text = "SIMISA@@@@@@@@@@JINX0w0t______\n\nTr_Worldfile (\n)\n";
    write(root / "ROUTES" / "Plain" / "Plain.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Plain ) Name ( \"Plain\" ) )\n");
    write(root / "ROUTES" / "Plain" / "WORLD" / "w-000001+000002.w", tile_text);
    std::string error;
    auto p = *project::create_project(work / "content-project", "Built", "Built_route", error);
    write(p.content() / "Built_route.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Built_route ) Name ( \"Built\" ) )\n");
    const auto built = project::build_project(p, {.installation = root});
    check(built.ok(), "the content's route built: " + built.error);

    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    vfs.build_index();
    const auto plain_path = *core::VirtualPath::parse("ROUTES/Plain");
    const auto plain = assets::RouteContent::open(vfs, plain_path);
    check(plain == assets::RouteContent::open(vfs, *core::VirtualPath::parse("routes/plain")), "one shared object per route");
    check(plain->kind() == assets::RouteContent::Kind::msts && !plain->content_hash(), "an RTS route has no build hash");
    check(plain->world_tiles().size() == 1 && plain->world_tile_file(-1, 2), "its world tiles listed");
    const auto first = plain->world_tile(-1, 2);
    const auto again = plain->world_tile(-1, 2);
    check(first && first == again && plain->stats().read == 1 && plain->stats().cached == 1, "a tile is read once");
    const auto file = *core::VirtualPath::parse("ROUTES/Plain/WORLD/w-000001+000002.w");
    check(assets::RouteContent::for_world_file(vfs, file) == plain, "a world file finds its route");
    check(!plain->world_tile(5, 5), "no tile, nothing");

    const auto other = assets::RouteContent::open(vfs, *core::VirtualPath::parse("ROUTES/Built_route"));
    check(other->kind() == assets::RouteContent::Kind::openrts && other->content_hash() == built.hash, "a built route: its manifest's hash");
    check(other->manifest() && other->manifest()->id == "Built_route" && other->manifest()->build == 1, "its manifest's id and build");
    const auto definition = other->definition();
    check(definition && definition->name == "Built", "its description: " + (definition ? definition->name : std::string("none")));
}

void mount_checks(const fs::path& work) {
    const auto root = work / "install";
    write(root / "ROUTES" / "Installed" / "Installed.trk", "rts");
    write(root / "ROUTES_OPENRTS" / "Built" / "route.orc", "built");
    write(root / "ROUTES_OPENRTS" / "Installed" / "route.orc", "clash");
    write(root / "ROUTES_OPENRTS" / "Packed" / "x.txt", "packed");
    std::string error;
    check(project::pack_built_route(root / "ROUTES_OPENRTS" / "Packed", error), "a built route is packed: " + error);
    fs::remove_all(root / "ROUTES_OPENRTS" / "Packed");
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    check(vfs.exists(*core::VirtualPath::parse("ROUTES/Built/route.orc")), "ROUTES_OPENRTS/<id> shows as ROUTES/<id>");
    check(!vfs.exists(*core::VirtualPath::parse("ROUTES/Installed/route.orc")), "never over an installed route");
    const auto packed = vfs.read(*core::VirtualPath::parse("ROUTES/Packed/x.txt"));
    check(packed && *packed == "packed", "a packed route is mounted as well");
    // A project built while the game or the launcher runs: mounted then,
    // once, the watched index seeing it.
    check(core::mount_new_built_routes(vfs, root) == 0, "nothing new: nothing mounted");
    write(root / "ROUTES_OPENRTS" / "Later" / "route.orc", "later");
    check(core::mount_new_built_routes(vfs, root) == 1, "a route built later is mounted");
    const auto later = vfs.read(*core::VirtualPath::parse("ROUTES/Later/route.orc"));
    check(later && *later == "later", "the route built later shows as ROUTES/<id>");
    check(vfs.exists(*core::VirtualPath::parse("ROUTES/Built/route.orc")), "the routes there before stay");
    check(core::mount_new_built_routes(vfs, root) == 0, "a route is mounted once");
}

// A real shape with lights built and loaded back as the game loads it.
void content_checks(const fs::path& work, const fs::path& rts) {
    const fs::path shapes = rts / "ROUTES" / "Kuban_RTS" / "SHAPES";
    if (!fs::exists(shapes / "JKU15_1Lamp.s")) {
        std::cout << "Kuban_RTS: not installed, skipped\n";
        return;
    }
    std::string error;
    auto p = *project::create_project(work / "real", "Real", "Real_route", error);
    fs::copy_file(shapes / "JKU15_1Lamp.s", p.content() / "SHAPES" / "JKU15_1Lamp.s");
    fs::copy_file(shapes / "JKU15_1Lamp.sd", p.content() / "SHAPES" / "JKU15_1Lamp.sd");
    const auto root = work / "real-install";
    fs::create_directories(root / "ROUTES");
    const auto r = project::build_project(p, {.installation = root});
    check(r.ok() && count(r, project::SourceState::State::built) == 1, "the shape built: " + r.error);
    check(fs::exists(root / "ROUTES_OPENRTS" / "Real_route" / "SHAPES" / "JKU15_1Lamp.s.orc") && !fs::exists(root / "ROUTES_OPENRTS" / "Real_route" / "SHAPES" / "JKU15_1Lamp.s"),
          "into ROUTES_OPENRTS, the .s left out");
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    const auto path = *core::VirtualPath::parse("ROUTES/Real_route/SHAPES/JKU15_1Lamp.s");
    check(assets::exists(vfs, path) && !vfs.exists(path), "the game sees the shape as there");
    const auto loaded = assets::load_msts_shape(vfs, path);
    check(loaded.from == assets::LoadedModel::From::built && loaded.model.ok() && !loaded.model.draws.empty(), "it loads the built model");
    const auto sd = formats::load_shape_description(shapes / "JKU15_1Lamp.sd");
    check(sd.ok() && loaded.model.description.alternative_texture == sd.value->alternative_texture
              && loaded.model.description.lights.size() == sd.value->lights.size() && !loaded.model.description.lights.empty(),
          "with its .sd's data");
}

std::string told(const project::BuildReport& r) {
    std::string all = r.error;
    for (const auto& s : r.sources) all += "; " + project::shown_name(s.source) + " " + std::to_string(static_cast<int>(s.state)) + " " + s.message;
    return all;
}

const project::SourceState* state_of(const project::BuildReport& r, const project::Source& source) {
    const auto it = std::find_if(r.sources.begin(), r.sources.end(), [&](const auto& s) { return s.source == source; });
    return it == r.sources.end() ? nullptr : &*it;
}

// Content's own folders called Scenes, Terrain and Scatter: files like any
// other, told apart from the project's scenes, ground and planting.
void own_folders_checks(const fs::path& work) {
    using project::Root;
    std::string error;
    auto p = *project::create_project(work / "own-proj", "Own folders", "Own_folders", error);
    check(project::write_route_scene(p, error), "its route scene: " + error);
    const auto c = p.content();
    write(c / "Scenes" / "readme.txt", "of Content");
    write(c / "Scenes" / "route.scene.json5", read(p.scenes() / "route.scene.json5"));
    const std::string trees = "{ format: \"openrts-scatter\", version: 1, tile: [0, 0], models: [\"pine.s\"], instances: [[1,0,0,0,0,0]] }";
    write(p.scatter() / "0_0.scatter.json5", trees);
    write(p.scatter() / "notes.txt", "of nobody"); // only the tiles are the build's
    write(c / "Scatter" / "0_0.scatter.json5", trees);
    const auto out = work / "own-out" / "Own_folders";
    project::BuildOptions options{.output = out, .jobs = 2, .version = "test"};
    auto r = project::build_project(p, options);
    const auto *planted = state_of(r, {Root::scatter, "0_0.scatter.json5"}), *carried = state_of(r, {Root::content, "Scatter/0_0.scatter.json5"});
    check(planted && planted->state == project::SourceState::State::built && fs::exists(out / "Scatter" / "0_0.scatter.json5.orc"), "the project's planting is built: " + told(r));
    check(carried && carried->state == project::SourceState::State::carried && read(out / "Scatter" / "0_0.scatter.json5") == trees && !state_of(r, {Root::scatter, "notes.txt"}),
          "Content's file of that name is carried as it is: " + told(r));
    const auto *ours = state_of(r, {Root::scenes, "route.scene.json5"}), *theirs = state_of(r, {Root::content, "Scenes/route.scene.json5"});
    check(ours && ours->state == project::SourceState::State::built && fs::exists(out / "Scenes" / "route.scene.json5.orc"), "the project's scene is built: " + told(r));
    check(theirs && theirs->state == project::SourceState::State::failed && r.failed == 1 && theirs->message.find("Scenes/route.scene.json5") != std::string::npos,
          "a file of Content for the same output fails and says why: " + told(r));
    check(read(out / "Scenes" / "readme.txt") == "of Content", "another one is carried");
    const auto db = read(p.library() / "build.db");
    check(db.find("\"Scenes/route.scene.json5\"") != std::string::npos && db.find("\"Content/Scenes/readme.txt\"") != std::string::npos, "each kept by its own name:\n" + db);
    options.only = {{Root::content, "Scenes"}};
    r = project::build_project(p, options);
    check(r.sources.size() == 2 && !state_of(r, {Root::scenes, "route.scene.json5"}), "that folder of Content alone: " + told(r));
    options.only.clear();
    fs::remove(c / "Scenes" / "route.scene.json5");
    fs::rename(c / "Scenes" / "readme.txt", c / "read me.txt");
    r = project::build_project(p, options);
    check(r.ok() && fs::exists(out / "Scenes" / "route.scene.json5.orc") && !fs::exists(out / "Scenes" / "readme.txt"), "gone from Content/Scenes: the project's scene stays: " + told(r));
    check(r.moved == std::vector<project::MovedOutside>{{"Scenes/readme.txt", {"read me.txt"}}}, "known to have moved");
}

// A glTF's buffer whose name its uri writes in percents: the model is built
// again when it changes.
void buffer_checks(const fs::path& work) {
    std::string error;
    const auto p = *project::create_project(work / "bin-proj", "Buffers", "Buffers_route", error);
    const auto models = p.content() / "Models";
    write(models / "tent.gltf",
          R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [0] } ], "nodes": [ { "mesh": 0 } ],
  "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 } } ] } ],
  "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0] } ],
  "bufferViews": [ { "buffer": 0, "byteLength": 36 } ], "buffers": [ { "byteLength": 36, "uri": "%D0%94%D0%BE%D0%BC%201.bin" } ] })");
    const auto corners = [&](const float high) {
        const float xyz[9] = {0, 0, 0, 1, 0, 0, 0, high, 0};
        write(models / fs::path(u8"Дом 1.bin"), std::string(reinterpret_cast<const char*>(xyz), sizeof xyz));
    };
    corners(2.0f);
    const project::BuildOptions options{.output = work / "bin-out" / "Buffers_route", .jobs = 2, .version = "test"};
    auto r = project::build_project(p, options);
    const auto built = read(options.output / "Models" / "tent.gltf.orc");
    check(r.ok() && !built.empty(), "the tent is built: " + told(r));
    r = project::build_project(p, options);
    check(r.built == 0, "and not again: " + told(r));
    corners(1.5f);
    r = project::build_project(p, options);
    const auto* tent = state_of(r, {project::Root::content, "Models/tent.gltf"});
    check(tent && tent->state == project::SourceState::State::built && read(options.output / "Models" / "tent.gltf.orc") != built, "its buffer changed: built again: " + told(r));
}

#ifdef _WIN32
// A source called the same in another case: what was built of it just now is
// not taken for the old name's and deleted.
void case_checks(const fs::path& work) {
    std::string error;
    const auto p = *project::create_project(work / "case-proj", "Case", "Case_route", error);
    write(p.content() / "Sounds" / "horn.wav", "horn");
    write(p.content() / "Sounds" / "bell.wav", "bell");
    const auto out = work / "case-out" / "Case_route";
    const project::BuildOptions options{.output = out, .jobs = 2, .version = "test"};
    (void)project::build_project(p, options);
    fs::rename(p.content() / "Sounds" / "horn.wav", p.content() / "Sounds" / "Horn.wav");
    fs::rename(p.content() / "Sounds", p.content() / "SOUNDS");
    for (int again = 0; again < 2; ++again) {
        const auto r = project::build_project(p, options);
        check(r.ok() && r.deleted.empty() && r.moved.empty(), "built under another case: " + told(r) + " deleted " + std::to_string(r.deleted.size()));
        check(read(out / "SOUNDS" / "Horn.wav") == "horn" && read(out / "SOUNDS" / "bell.wav") == "bell", "both there");
    }
    fs::remove(p.content() / "SOUNDS" / "Horn.wav");
    const auto r = project::build_project(p, options);
    check(r.deleted.size() == 1 && !fs::exists(out / "SOUNDS" / "Horn.wav") && fs::exists(out / "SOUNDS" / "bell.wav"), "deleted when it is gone");
}

// A folder Windows does not open by its path: a source that failed; what was
// built of its files stays, none of them is taken for gone.
void unread_checks(const fs::path& work) {
    using project::Root;
    std::string error;
    const auto near = work / "deep-near", inside = fs::path("Content") / "Sounds" / std::string(100, 'a');
    // The same project where that folder's path is 270 letters long.
    const auto far_name = std::string(270 - fs::absolute(work).native().size() - inside.native().size() - 2, 'p');
    const auto far_away = work / far_name;
    {
        const auto p = *project::create_project(near, "Deep", "Deep_route", error);
        write(p.root / inside / "one.wav", "one");
        write(p.root / inside / "two.wav", "two");
        write(p.content() / "Sounds" / "near.wav", "near");
        write(p.content() / "Zones" / "last.txt", "last"); // after it by the alphabet
    }
    const auto out = work / "deep-out" / "Deep_route";
    project::BuildOptions options{.output = out, .jobs = 2, .version = "test"};
    auto r = project::build_project(*project::load_project(near, error), options);
    check(r.ok() && r.built == 4, "built whole: " + told(r));
    fs::rename(near, far_away);
    const auto p = *project::load_project(far_away, error);
    write(p.content() / "Zones" / "last.txt", "last, changed");
    const project::Source folder{Root::content, "Sounds/" + std::string(100, 'a')};
    for (int again = 0; again < 2; ++again) {
        r = project::build_project(p, options);
        const auto* state = state_of(r, folder);
        check(state && state->state == project::SourceState::State::failed && !state->message.empty() && r.failed == 1 && !r.ok(), "the folder is told of: " + told(r));
        check(r.deleted.empty() && r.moved.empty() && read(out / "Sounds" / std::string(100, 'a') / "one.wav") == "one", "what was built of it stays: " + std::to_string(r.deleted.size()));
        check(read(out / "Zones" / "last.txt") == "last, changed", "the others are built");
    }
    fs::rename(far_away, near);
    r = project::build_project(*project::load_project(near, error), options);
    check(r.ok() && r.skipped == 4 && r.built == 0 && r.deleted.empty() && r.moved.empty(), "read again: nothing was forgotten: " + told(r));
    // A built route that does not read whole is not packed.
    check(project::pack_built_route(out, error), "packed: " + error);
    const auto long_out = work / (std::string(270 - fs::absolute(work).native().size() - std::string("/Sounds/").size() - 100 - 1, 'o'));
    fs::rename(out, long_out);
    error.clear();
    check(!project::pack_built_route(long_out, error) && error.find("Sounds") != std::string::npos, "not packed without a folder, and says so: " + error);
    fs::rename(long_out, out);
}
#endif

} // namespace

int main(const int argc, char* argv[]) {
    const auto work = openrts::tests::test_temp_folder("openrts-project-test");
    fs::remove_all(work);
    fs::create_directories(work);
    project_file_checks(work);
    build_checks(work);
    imported_model_checks(work);
    shared_material_checks(work);
    files_beside_models_checks(work);
    track_build_checks(work);
    own_route_checks(work);
    terrain_checks(work);
    own_folders_checks(work);
    buffer_checks(work);
#ifdef _WIN32
    unread_checks(work);
    case_checks(work);
#endif
    atomic_checks(work);
    import_settings_checks();
    mount_checks(work);
    route_content_checks(work);
    if (argc > 1) content_checks(work, argv[1]);
    fs::remove_all(work);
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "project build checks passed\n";
    return 0;
}
