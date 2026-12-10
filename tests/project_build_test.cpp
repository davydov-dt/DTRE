// Projects and building them into routes (docs/editor.md, 2.3): the
// project file, the build's rules, skipping what has not changed, a new
// rule version, deleted sources, import settings, the manifest, the atomic
// write, the mounting of ROUTES_OPENRTS. With an RTS root: a real shape
// built with its .sd and loaded back through the VFS.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include <openrts/assets/container.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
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
    }
    write(work / "bad" / "project.json5", "{ format: \"openrts-project/1\", id: \"x\", colour: 3 }");
    check(!project::load_project(work / "bad", error).has_value() && error.find("line 1") != std::string::npos, "an unknown field is told with its place: " + error);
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
    options.only = {"TEXTURES/a.png"};
    r = project::build_project(p, options);
    check(r.sources.size() == 1 && r.built == 1 && fs::exists(out / "TEXTURES" / "b.png.orc"), "a partial build touches only its file");
    // A folder named: the files in it.
    write(content / "TEXTURES" / "a.png", formats::encode_png(1, 1, {2, 2, 2, 255}));
    options.only = {"TEXTURES"};
    r = project::build_project(p, options);
    // b.png too: its last build failed (the wrong setting), now it is right.
    check(r.sources.size() == 2 && r.built == 2, "a folder named builds its files (" + std::to_string(r.built) + ")");
    options.only.clear();
    // Library deleted: everything built again, nothing lost.
    fs::remove_all(p.library());
    r = project::build_project(p, options);
    check(r.ok() && r.built == 4, "without Library everything is built again");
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
                  for (const auto& s : r.sources) all += "; " + s.source + " " + std::to_string(static_cast<int>(s.state)) + " " + s.message;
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
    options.only = {"Terrain/3_-2.height.png"};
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

} // namespace

int main(const int argc, char* argv[]) {
    const auto work = openrts::tests::test_temp_folder("openrts-project-test");
    fs::remove_all(work);
    fs::create_directories(work);
    project_file_checks(work);
    build_checks(work);
    own_route_checks(work);
    terrain_checks(work);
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
