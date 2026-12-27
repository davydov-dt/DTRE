// A world tile as a scene and back (docs/editor.md, 2.5): every placement
// the same, bit for bit, through the scene's JSON5 text and its built form.
// With an RTS root: every .w of every installed route.

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/core.hpp>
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
    // A speed post's items of the track are its own, no level crossing's
    // (an Inspector's card "MSTS level crossing" on a post, 2026-12-25).
    formats::WorldObjectPlacement p;
    p.kind = formats::WorldObjectKind::speed_post;
    p.uid = 17;
    p.speed_digit_texture = "digits.ace";
    p.rail_items = {435, 436};
    p.road_items = {7};
    tile.objects.push_back(p);
    formats::WorldObjectPlacement c;
    c.kind = formats::WorldObjectKind::level_crossing;
    c.uid = 18;
    c.rail_items = {21, 22};
    c.road_items = {23};
    tile.objects.push_back(c);
    check(round_trip(tile, "the made tile"), "the made tile round trip");
    const auto scene = assets::world_tile_to_scene(tile);
    for (auto* object : scene->ordered()) {
        const auto* msts = object->get<assets::MstsObject>();
        if (!msts) continue;
        const bool crossing = msts->kind == formats::WorldObjectKind::level_crossing;
        check((object->get<assets::MstsLevelCrossing>() != nullptr) == crossing, object->name + ": a crossing's component on a crossing alone");
        check((object->get<assets::MstsTrackItems>() != nullptr) == (msts->kind == formats::WorldObjectKind::speed_post),
              object->name + ": the post's items in their own component");
        if (msts->kind != formats::WorldObjectKind::speed_post) continue;
        // As converted before: the post's items in a crossing's component.
        object->remove(*object->get<assets::MstsTrackItems>());
        object->add<assets::MstsLevelCrossing>().rail_items = p.rail_items;
        object->get<assets::MstsLevelCrossing>()->road_items = p.road_items;
    }
    const auto old = assets::scene_to_world_tile(*scene, tile.tile_x, tile.tile_z);
    std::string what;
    check(old.objects.size() == tile.objects.size() && assets::same_placement(old.objects[5], tile.objects[5], &what), "a scene converted before: " + what);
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

// Where a route is on the globe: MSTS's map leaves its scene as it was
// written before; its own point goes through the scene and the .trk; MSTS's
// map said on purpose is none; one that is no good neither.
void anchor_checks() {
    formats::RouteDefinition route;
    route.route_id = route.name = "A";
    route.start = formats::RoutePosition{.tile_x = 3, .tile_z = 4};
    const auto plain = assets::route_to_scene(route, "A.trk", {});
    check(scene::save_scene(*plain).find("RouteAnchor") == std::string::npos && !assets::scene_geo_anchor(*plain), "no place: nothing written of it");
    route.geo_anchor = formats::GeoAnchor{.tile_x = 3, .tile_z = 4, .x = 1.5, .z = -20.0, .latitude = 53.76, .longitude = -87.13};
    const auto tied = assets::route_to_scene(route, "A.trk", {});
    const auto loaded = scene::load_scene(scene::save_scene(*tied), assets::world_registry());
    check(loaded.ok() && assets::scene_geo_anchor(*loaded.scene) == route.geo_anchor, "its point through the scene: " + loaded.error);
    if (!loaded.ok()) return;
    const auto file = assets::scene_route_file(*loaded.scene);
    check(file && formats::parse_route_definition(file->bytes).geo_anchor == route.geo_anchor, "and into the .trk");
    for (auto* root : loaded.scene->roots())
        if (auto* a = root->get<assets::RouteAnchor>()) a->map = assets::RouteMap::msts;
    const auto off = assets::scene_route_file(*loaded.scene);
    check(!assets::scene_geo_anchor(*loaded.scene) && off && !formats::parse_route_definition(off->bytes).geo_anchor, "MSTS's map on purpose");
    for (auto* root : loaded.scene->roots())
        if (auto* a = root->get<assets::RouteAnchor>()) a->map = assets::RouteMap::own, a->latitude = 88.0;
    check(!assets::scene_geo_anchor(*loaded.scene), "past 85 degrees: none");
}

// A model of the route's own with a Cyrillic name is found by a scene's name,
// and by one garbled as the scenes converted before 2026-12-25 have it.
void names_check() {
    std::error_code ec;
    const auto root = fs::temp_directory_path() / "openrts-world-scene-names";
    const auto shapes = root / "ROUTES" / "r" / "SHAPES";
    fs::remove_all(root, ec);
    fs::create_directories(shapes, ec);
    { std::ofstream(shapes / core::utf8_path("Дом.s")) << "s"; }
    const assets::ContentResolver resolver(assets::ContentRoots{.installation_root = root});
    const assets::AssetContext context{.route_name = "r"};
    check(resolver.resolve_shape(core::utf8_path("Дом.s"), context).found(), "a Cyrillic name is found");
    check(resolver.resolve_shape(fs::path(std::string("Дом.s")), context).found(), "and one an older conversion garbled");
    check(!resolver.resolve_shape(core::utf8_path("Нет.s"), context).found(), "one that is not there is not");
    fs::remove_all(root, ec);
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
    names_check();
    anchor_checks();
    if (argc > 3) built_checks(argv[1], argv[2], argv[3]);
    else if (argc > 1) route_checks(argv[1]);
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "world scene checks passed\n";
    return 0;
}
