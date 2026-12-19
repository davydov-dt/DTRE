// A world tile as a scene and back (docs/editor.md, 2.5): every placement
// the same, bit for bit, through the scene's JSON5 text and its built form.
// With an RTS root: every .w of every installed route.

#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/scene/scene_file.hpp>

using namespace openrts;
namespace fs = std::filesystem;

namespace {

int failures = 0;
int routes_checked = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    if (failures < 30) std::cerr << "FAIL: " << message << "\n";
}

// Through the text and the built form; false with what differs.
bool round_trip(const formats::WorldTile& tile, const std::string& where) {
    const auto scene = assets::world_tile_to_scene(tile);
    const auto text = scene::save_scene(*scene);
    auto from_text = scene::load_scene(text, assets::world_registry());
    if (!from_text.ok()) {
        check(false, where + ": the text does not load: " + from_text.error);
        return false;
    }
    check(from_text.warnings.empty(), where + ": warnings: " + (from_text.warnings.empty() ? "" : from_text.warnings.front()));
    const auto built = scene::build_scene(*from_text.scene);
    auto from_built = scene::load_built_scene(built, assets::world_registry());
    if (!from_built.ok()) {
        check(false, where + ": the built form does not load: " + from_built.error);
        return false;
    }
    for (const auto* s : {from_text.scene.get(), from_built.scene.get()}) {
        const auto back = assets::scene_to_world_tile(*s, tile.tile_x, tile.tile_z);
        check(back.other_blocks == tile.other_blocks, where + ": the other blocks differ");
        if (back.objects.size() != tile.objects.size()) {
            check(false, where + ": " + std::to_string(back.objects.size()) + " objects back of " + std::to_string(tile.objects.size()));
            return false;
        }
        for (std::size_t i = 0; i < tile.objects.size(); ++i) {
            std::string what;
            if (!assets::same_placement(tile.objects[i], back.objects[i], &what)) {
                check(false, where + ": object " + std::to_string(tile.objects[i].uid) + " (" + formats::to_string(tile.objects[i].kind) + "): " + what);
                return false;
            }
        }
    }
    return true;
}

void unit_checks() {
    formats::WorldTile tile;
    tile.tile_x = -6085;
    tile.tile_z = 14945;
    formats::WorldObjectPlacement a;
    a.kind = formats::WorldObjectKind::signal;
    a.uid = 12;
    a.shape_file = u8"Светофор.s";
    a.position = {-6085, 14945, 101.25, -3.5, -0.0};
    a.rotation = {0.0f, -0.70710677f, 0.0f, 0.70710677f};
    a.signal_sub_objects = 5;
    a.signal_units = {{0, 77}, {2, 78}};
    a.static_flags = 0x40000;
    tile.objects.push_back(a);
    formats::WorldObjectPlacement f;
    f.kind = formats::WorldObjectKind::forest;
    f.uid = 13;
    f.tree_texture = "tree.ace";
    f.population = 300;
    f.forest_complete = true;
    f.tree_size = {3.0f, 9.5f};
    tile.objects.push_back(f);
    formats::WorldObjectPlacement s;
    s.kind = formats::WorldObjectKind::car_spawner;
    s.uid = 14;
    s.road_items = {4, 9};
    s.car_frequency = 12.5f;
    tile.objects.push_back(s);
    formats::WorldObjectPlacement d;
    d.kind = formats::WorldObjectKind::dynamic_track;
    d.uid = 15;
    d.dynamic_track = {{false, 40000, 25.0f, 0.0f}, {true, 40001, -0.1f, 500.0f}};
    tile.objects.push_back(d);
    // A pickup of a type other than 0: its field once named "type" clashed
    // with the component's own key (an installed route's, 2026-12-12).
    formats::WorldObjectPlacement u;
    u.kind = formats::WorldObjectKind::pickup;
    u.uid = 16;
    u.pickup_type = 7;
    u.pickup_type_value = 1.0f;
    tile.objects.push_back(u);
    check(round_trip(tile, "the made tile"), "the made tile round trip");
    check(assets::parse_tile_scene_name("-6085_14945.scene.json5") == std::pair<std::int32_t, std::int32_t>{-6085, 14945}
              && assets::parse_tile_scene_name(assets::tile_scene_name(3, -4) + ".orc") == std::pair<std::int32_t, std::int32_t>{3, -4}
              && !assets::parse_tile_scene_name("x.scene.json5"),
          "tile scene names");
}

bool same_route(const formats::RouteDefinition& a, const formats::RouteDefinition& b, std::string& what) {
    const auto bits = [](const auto& x, const auto& y) { return std::memcmp(&x, &y, sizeof x) == 0; };
    if (a.route_id != b.route_id) what += " route_id";
    if (a.name != b.name) what += " name";
    if (a.start.has_value() != b.start.has_value()
        || (a.start && (a.start->tile_x != b.start->tile_x || a.start->tile_z != b.start->tile_z || !bits(a.start->x, b.start->x) || !bits(a.start->z, b.start->z))))
        what += " start";
    if (a.environments.size() != b.environments.size()) what += " environments";
    else
        for (std::size_t i = 0; i < a.environments.size(); ++i)
            if (a.environments[i].condition != b.environments[i].condition || a.environments[i].file != b.environments[i].file) what += " environment";
    if (!bits(a.speed_limit, b.speed_limit) || !bits(a.temp_restricted_speed, b.temp_restricted_speed)) what += " speeds";
    if (!bits(a.timetable_tolerance, b.timetable_tolerance)) what += " tolerance";
    if (a.electrified != b.electrified) what += " electrified";
    if (a.mounted_routes != b.mounted_routes) what += " mounts";
    return what.empty();
}

// A .trk through the Route component and back: the same values, and its
// other blocks the same.
void route_file_check(const core::Vfs& vfs, const core::VirtualPath& route) {
    core::VirtualPath trk;
    for (const auto& entry : vfs.list(route))
        if (!entry.directory && core::fold_case(entry.path.extension()) == ".trk") trk = entry.path;
    if (trk.str().empty()) return;
    const auto bytes = vfs.read(trk);
    if (!bytes) return;
    const auto original = formats::parse_route_definition(*bytes);
    if (!original.ok()) return;
    std::string error;
    const auto other = formats::route_file_other_blocks(*bytes, &error);
    check(error.empty(), trk.str() + ": " + error);
    const auto scene = assets::route_to_scene(original, std::string(trk.filename()), other);
    auto loaded = scene::load_scene(scene::save_scene(*scene), assets::world_registry());
    if (!loaded.ok()) {
        check(false, trk.str() + ": the route scene does not load: " + loaded.error);
        return;
    }
    const auto file = assets::scene_route_file(*loaded.scene);
    if (!file) {
        check(false, trk.str() + ": no route file of the scene");
        return;
    }
    check(file->file == trk.filename(), trk.str() + ": named " + file->file);
    const auto back = formats::parse_route_definition(file->bytes);
    std::string what;
    check(back.ok() && same_route(original, back, what), trk.str() + ": differs:" + what + " " + back.error);
    check(formats::route_file_other_blocks(file->bytes) == other, trk.str() + ": other blocks differ");
    ++routes_checked;
}

void route_checks(const fs::path& root) {
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    vfs.build_index();
    const auto started = std::chrono::steady_clock::now();
    std::size_t tiles = 0, objects = 0;
    for (const auto& route : vfs.list(*core::VirtualPath::parse("ROUTES"))) {
        if (!route.directory) continue;
        route_file_check(vfs, route.path);
        const auto world = route.path.resolve(std::string_view("WORLD"));
        if (!world) continue;
        for (const auto& entry : vfs.list(*world)) {
            if (entry.directory || !formats::parse_world_file_name(entry.path.filename())) continue;
            const auto tile = formats::load_world_tile(vfs, entry.path);
            if (!tile.ok()) continue;
            ++tiles;
            objects += tile.objects.size();
            round_trip(tile, entry.path.str());
        }
    }
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::cout << tiles << " tiles, " << objects << " objects through scenes and back in " << seconds << " s; " << routes_checked
              << " .trk files through the Route component\n";
    check(tiles > 0, "no world tile found");
}

// A converted and built route (openrts-route-convert, openrts-build) against
// its original: every tile through RouteContent, the same placements.
void built_checks(const fs::path& root, const std::string& route, const fs::path& built) {
    core::Vfs original;
    core::mount_installation(original, root, core::load_installation_config(root));
    original.build_index();
    core::Vfs converted;
    converted.mount_directory(built, {.mount_point = *core::VirtualPath::parse("ROUTES/Built")});
    converted.build_index();
    const auto a = assets::RouteContent::open(original, *core::VirtualPath::parse("ROUTES/" + route));
    const auto b = assets::RouteContent::open(converted, *core::VirtualPath::parse("ROUTES/Built"));
    check(b->kind() == assets::RouteContent::Kind::openrts, "the built route has no manifest");
    const auto tiles_a = a->world_tiles(), tiles_b = b->world_tiles();
    check(tiles_a.size() == tiles_b.size(), "tiles: " + std::to_string(tiles_a.size()) + " and " + std::to_string(tiles_b.size()));
    std::size_t objects = 0;
    for (const auto& [key, file] : tiles_a) {
        const auto ta = a->world_tile(key.first, key.second);
        const auto tb = b->world_tile(key.first, key.second);
        if (!tb) {
            check(false, file.str() + ": not in the built route");
            continue;
        }
        check(tb->ok(), file.str() + ": " + tb->error);
        if (ta->objects.size() != tb->objects.size()) {
            check(false, file.str() + ": objects " + std::to_string(ta->objects.size()) + " and " + std::to_string(tb->objects.size()));
            continue;
        }
        for (std::size_t i = 0; i < ta->objects.size(); ++i) {
            std::string what;
            if (!assets::same_placement(ta->objects[i], tb->objects[i], &what)) check(false, file.str() + ": object " + std::to_string(i) + ": " + what);
        }
        objects += ta->objects.size();
        // A walk over the route (signals, the server) reads the same.
        const auto walked = b->read_world_tile(tiles_b.at(key));
        check(walked.objects.size() == ta->objects.size(), file.str() + ": read_world_tile");
    }
    std::cout << tiles_a.size() << " tiles, " << objects << " objects the same in the built route\n";
}

} // namespace

int main(const int argc, char* argv[]) {
    unit_checks();
    if (argc > 3) built_checks(argv[1], argv[2], argv[3]);
    else if (argc > 1) route_checks(argv[1]);
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "world scene checks passed\n";
    return 0;
}
