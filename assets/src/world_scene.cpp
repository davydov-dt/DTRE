// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/world_scene.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <unordered_set>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>

#include <openrts/assets/block_model.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/track/components.hpp>

namespace openrts::assets {

using formats::WorldObjectKind;
using formats::WorldObjectPlacement;

void describe(reflect::Type<MstsObject>& type) {
    type.name("MstsObject");
    type.choice("kind", &MstsObject::kind,
                {{WorldObjectKind::static_object, "static"},
                 {WorldObjectKind::track, "track"},
                 {WorldObjectKind::gantry, "gantry"},
                 {WorldObjectKind::collide_object, "collide_object"},
                 {WorldObjectKind::signal, "signal"},
                 {WorldObjectKind::speed_post, "speed_post"},
                 {WorldObjectKind::transfer, "transfer"},
                 {WorldObjectKind::forest, "forest"},
                 {WorldObjectKind::level_crossing, "level_crossing"},
                 {WorldObjectKind::pickup, "pickup"},
                 {WorldObjectKind::car_spawner, "car_spawner"},
                 {WorldObjectKind::dynamic_track, "dynamic_track"}},
                {.label = "MSTS kind"});
    type.field("static_flags", &MstsObject::static_flags, {.label = "StaticFlags"});
    type.field("collide_flags", &MstsObject::collide_flags, {.label = "CollideFlags"});
    type.field("other", &MstsObject::other, {.label = "Other .w fields"});
}

void describe(reflect::Type<MstsTrackItems>& type) {
    type.name("MstsTrackItems");
    type.field("rail_items", &MstsTrackItems::rail_items, {.label = "Rail items"});
    type.field("road_items", &MstsTrackItems::road_items, {.label = "Road items"});
}

void describe(reflect::Type<MstsWorldFile>& type) {
    type.name("MstsWorldFile");
    type.field("other", &MstsWorldFile::other, {.label = "Other .w blocks"});
}

void describe(reflect::Type<MstsSignalUnit>& type) {
    type.name("MstsSignalUnit");
    type.field("sub_object", &MstsSignalUnit::sub_object, {.label = "Sub-object"});
    type.field("track_item", &MstsSignalUnit::track_item, {.label = "Track item"});
}

void describe(reflect::Type<MstsSignal>& type) {
    type.name("MstsSignal");
    type.field("sub_objects", &MstsSignal::sub_objects, {.label = "Sub-objects shown"});
    type.field("units", &MstsSignal::units, {.label = "Heads"});
}

void describe(reflect::Type<MstsTransfer>& type) {
    type.name("MstsTransfer");
    type.field("width", &MstsTransfer::width, {.label = "Width", .unit = "m"});
    type.field("height", &MstsTransfer::height, {.label = "Height", .unit = "m"});
}

void describe(reflect::Type<Forest>& type) {
    type.name("Forest");
    type.field("tree_texture", &Forest::tree_texture, {.label = "Tree texture"});
    type.field("area", &Forest::area, {.label = "Area", .unit = "m"});
    type.field("scale_range", &Forest::scale_range, {.label = "Scale range"});
    type.field("population", &Forest::population, {.label = "Trees"});
    type.field("tree_size", &Forest::tree_size, {.label = "Tree size", .unit = "m"});
    type.field("complete", &Forest::complete, {.label = "Built by the game"});
}

void describe(reflect::Type<MstsLevelCrossing>& type) {
    type.name("MstsLevelCrossing");
    type.field("parameters", &MstsLevelCrossing::parameters, {.label = "Warning time and distance"});
    type.field("crash_probability", &MstsLevelCrossing::crash_probability, {.label = "Crash probability"});
    type.field("flags", &MstsLevelCrossing::flags, {.label = "Flags"});
    type.field("tracks", &MstsLevelCrossing::tracks, {.label = "Tracks"});
    type.field("timing", &MstsLevelCrossing::timing, {.label = "Timing", .unit = "s"});
    type.field("rail_items", &MstsLevelCrossing::rail_items, {.label = "Rail items"});
    type.field("road_items", &MstsLevelCrossing::road_items, {.label = "Road items"});
}

void describe(reflect::Type<MstsCarSpawner>& type) {
    type.name("MstsCarSpawner");
    type.field("frequency", &MstsCarSpawner::frequency, {.label = "Car every", .unit = "s"});
    type.field("average_speed", &MstsCarSpawner::average_speed, {.label = "Average speed", .unit = "m/s"});
    type.field("road_items", &MstsCarSpawner::road_items, {.label = "Road items"});
}

void describe(reflect::Type<MstsSpeedSign>& type) {
    type.name("MstsSpeedSign");
    type.field("x", &MstsSpeedSign::x, {.label = "X", .unit = "m"});
    type.field("y", &MstsSpeedSign::y, {.label = "Y", .unit = "m"});
    type.field("z", &MstsSpeedSign::z, {.label = "Z", .unit = "m"});
    type.field("turn", &MstsSpeedSign::turn, {.label = "Turn", .unit = "rad"});
}

void describe(reflect::Type<MstsSpeedPost>& type) {
    type.name("MstsSpeedPost");
    type.field("digit_texture", &MstsSpeedPost::digit_texture, {.label = "Digits' texture"});
    type.field("signs", &MstsSpeedPost::signs, {.label = "Plates"});
    type.field("text_size", &MstsSpeedPost::text_size, {.label = "Text size", .unit = "m"});
}

void describe(reflect::Type<MstsPickup>& type) {
    type.name("MstsPickup");
    // Not "type": that key names the component in a scene's text (a pickup
    // of type 7 on an installed route did not load, 2026-12-12).
    type.field("pickup_type", &MstsPickup::type, {.label = "Pickup type"});
    type.field("type_value", &MstsPickup::type_value, {.label = "Type value"});
    type.field("speed_range", &MstsPickup::speed_range, {.label = "Speed range", .unit = "m/s"});
    type.field("capacity", &MstsPickup::capacity, {.label = "Capacity"});
}

void describe(reflect::Type<MstsDyntrackSection>& type) {
    type.name("MstsDyntrackSection");
    type.field("curved", &MstsDyntrackSection::curved, {.label = "Curved"});
    type.field("section", &MstsDyntrackSection::section, {.label = "Section"});
    type.field("a", &MstsDyntrackSection::a, {.label = "Length or angle"});
    type.field("b", &MstsDyntrackSection::b, {.label = "Radius", .unit = "m"});
}

void describe(reflect::Type<MstsDyntrack>& type) {
    type.name("MstsDyntrack");
    type.field("sections", &MstsDyntrack::sections, {.label = "Sections"});
    type.field("elevation", &MstsDyntrack::elevation, {.label = "Elevation"});
}

void describe(reflect::Type<RouteEnvironmentEntry>& type) {
    type.name("RouteEnvironmentEntry");
    type.field("condition", &RouteEnvironmentEntry::condition, {.label = "Season and weather"});
    type.field("file", &RouteEnvironmentEntry::file, {.label = "Environment file"});
}

void describe(reflect::Type<Route>& type) {
    type.name("Route");
    type.field("file", &Route::file, {.label = "Route file"});
    type.field("route_id", &Route::route_id, {.label = "RouteID"});
    type.field("name", &Route::name, {.label = "Name"});
    type.field("has_start", &Route::has_start, {.label = "Has a start"});
    type.field("start_tile_x", &Route::start_tile_x, {.label = "Start tile X"});
    type.field("start_tile_z", &Route::start_tile_z, {.label = "Start tile Z"});
    type.field("start_x", &Route::start_x, {.label = "Start X", .unit = "m"});
    type.field("start_z", &Route::start_z, {.label = "Start Z", .unit = "m"});
    type.field("environments", &Route::environments, {.label = "Environments"});
    type.field("speed_limit", &Route::speed_limit, {.label = "Speed limit", .unit = "m/s"});
    type.field("temp_restricted_speed", &Route::temp_restricted_speed, {.label = "Temporary restriction", .unit = "m/s"});
    type.field("timetable_tolerance", &Route::timetable_tolerance, {.label = "Timetable tolerance", .unit = "s"});
    type.field("electrified", &Route::electrified, {.label = "Electrified"});
    type.field("mounted_routes", &Route::mounted_routes, {.label = "Mounted routes"});
    type.field("other", &Route::other, {.label = "Other .trk blocks"});
}

void describe(reflect::Type<RouteAnchor>& type) {
    type.name("RouteAnchor");
    type.choice("map", &RouteAnchor::map, {{RouteMap::own, "own_point"}, {RouteMap::msts, "msts_map"}}, {.label = "Tied by"});
    type.field("tile_x", &RouteAnchor::tile_x, {.label = "Tile X"});
    type.field("tile_z", &RouteAnchor::tile_z, {.label = "Tile Z"});
    type.field("x", &RouteAnchor::x, {.label = "X in the tile", .unit = "m", .min = -2048.0, .max = 2048.0});
    type.field("z", &RouteAnchor::z, {.label = "Z in the tile", .unit = "m", .min = -2048.0, .max = 2048.0});
    type.field("latitude", &RouteAnchor::latitude, {.label = "Latitude", .unit = "deg", .min = -85.0, .max = 85.0});
    type.field("longitude", &RouteAnchor::longitude, {.label = "Longitude", .unit = "deg", .min = -180.0, .max = 180.0});
}

namespace {

[[nodiscard]] std::optional<formats::GeoAnchor> anchor_of(const scene::Object& object) {
    const auto* a = object.get<RouteAnchor>();
    if (!a || a->map != RouteMap::own) return std::nullopt;
    const formats::GeoAnchor anchor{
        .tile_x = a->tile_x, .tile_z = a->tile_z, .x = a->x, .z = a->z, .latitude = a->latitude, .longitude = a->longitude};
    return anchor.valid() ? std::optional(anchor) : std::nullopt;
}

} // namespace

std::optional<formats::GeoAnchor> scene_geo_anchor(const scene::Scene& scene) {
    for (const auto* object : scene.ordered())
        if (object->active && object->get<Route>()) return anchor_of(*object);
    return std::nullopt;
}

std::unique_ptr<scene::Scene> route_to_scene(const formats::RouteDefinition& route, const std::string& file,
                                             const std::vector<std::string>& other) {
    auto out = std::make_unique<scene::Scene>();
    auto& object = out->create(route.name.empty() ? route.route_id : route.name);
    auto& r = object.add<Route>();
    r.file = file;
    r.route_id = route.route_id;
    r.name = route.name;
    if (route.start) {
        r.has_start = true;
        r.start_tile_x = route.start->tile_x;
        r.start_tile_z = route.start->tile_z;
        r.start_x = route.start->x;
        r.start_z = route.start->z;
    }
    for (const auto& e : route.environments) r.environments.push_back({e.condition, e.file});
    r.speed_limit = route.speed_limit;
    r.temp_restricted_speed = route.temp_restricted_speed;
    r.timetable_tolerance = route.timetable_tolerance;
    r.electrified = route.electrified;
    r.mounted_routes = route.mounted_routes;
    r.other = other;
    if (const auto& a = route.geo_anchor) {
        auto& anchor = object.add<RouteAnchor>();
        anchor.tile_x = a->tile_x;
        anchor.tile_z = a->tile_z;
        anchor.x = a->x;
        anchor.z = a->z;
        anchor.latitude = a->latitude;
        anchor.longitude = a->longitude;
    }
    return out;
}

std::optional<RouteFile> scene_route_file(const scene::Scene& scene) {
    for (const auto* object : scene.ordered()) {
        const auto* r = object->get<Route>();
        if (!r || !object->active) continue;
        formats::RouteDefinition d;
        d.route_id = r->route_id;
        d.name = r->name;
        if (r->has_start) d.start = formats::RoutePosition{r->start_tile_x, r->start_tile_z, r->start_x, 0.0, r->start_z};
        for (const auto& e : r->environments) d.environments.push_back({e.condition, e.file});
        d.speed_limit = r->speed_limit;
        d.temp_restricted_speed = r->temp_restricted_speed;
        d.timetable_tolerance = r->timetable_tolerance;
        d.electrified = r->electrified;
        d.mounted_routes = r->mounted_routes;
        d.geo_anchor = anchor_of(*object);
        auto file = r->file.empty() ? r->route_id + ".trk" : r->file;
        return RouteFile{std::move(file), formats::utf16_file_bytes(formats::route_file_text(d, r->other))};
    }
    return std::nullopt;
}

void register_world_components(scene::Registry& registry) {
    scene::register_scene_components(registry);
    registry.add<MstsObject>();
    registry.add<MstsTrackItems>();
    registry.add<MstsSignal>();
    registry.add<MstsTransfer>();
    registry.add<Forest>();
    registry.add<MstsLevelCrossing>();
    registry.add<MstsCarSpawner>();
    registry.add<MstsSpeedPost>();
    registry.add<MstsPickup>();
    registry.add<MstsDyntrack>();
    registry.add<Route>();
    registry.add<RouteAnchor>();
    registry.add<MstsWorldFile>();
    // The track scene's (Scenes/track.scene.json5, docs/editor.md stage 4).
    track::register_track_components(registry);
}

const scene::Registry& world_registry() {
    static const scene::Registry registry = [] {
        scene::Registry r;
        register_world_components(r);
        return r;
    }();
    return registry;
}

namespace {

std::string utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path from_utf8(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

} // namespace

std::unique_ptr<scene::Scene> world_tile_to_scene(const formats::WorldTile& tile) {
    auto out = std::make_unique<scene::Scene>();
    out->reserve(tile.objects.size());
    const WorldObjectPlacement defaults;
    for (const auto& p : tile.objects) {
        std::string name = utf8(p.shape_file.filename());
        if (name.empty()) name = formats::to_string(p.kind);
        auto& object = out->create(name + " #" + std::to_string(p.uid));
        auto& t = object.transform();
        t.position = {p.position.x, p.position.y, p.position.z};
        // The rotation applied: the file's QDirection conjugated (signs only).
        t.rotation = glm::quat(p.rotation[3], -p.rotation[0], -p.rotation[1], -p.rotation[2]);
        auto& link = object.add<scene::MstsLink>();
        link.tile_x = p.position.tile_x;
        link.tile_z = p.position.tile_z;
        link.uid = p.uid;
        if (!p.shape_file.empty()) object.add<scene::Model>().file.path = utf8(p.shape_file);
        auto& msts = object.add<MstsObject>();
        msts.kind = p.kind;
        msts.static_flags = p.static_flags;
        msts.collide_flags = p.collide_flags;
        msts.other = p.other_fields;
        // A kind's own values, when the file gave any.
        if (p.signal_sub_objects != 0 || !p.signal_units.empty()) {
            auto& s = object.add<MstsSignal>();
            s.sub_objects = p.signal_sub_objects;
            for (const auto& u : p.signal_units) s.units.push_back({u.sub_object, u.track_item});
        }
        if (p.transfer_width != defaults.transfer_width || p.transfer_height != defaults.transfer_height
            || p.kind == WorldObjectKind::transfer) {
            auto& s = object.add<MstsTransfer>();
            s.width = p.transfer_width;
            s.height = p.transfer_height;
        }
        if (p.kind == WorldObjectKind::forest || !p.tree_texture.empty() || p.population != 0 || p.forest_complete
            || p.forest_area != defaults.forest_area || p.scale_range != defaults.scale_range || p.tree_size != defaults.tree_size) {
            auto& s = object.add<Forest>();
            s.tree_texture = p.tree_texture;
            s.area = p.forest_area;
            s.scale_range = p.scale_range;
            s.population = p.population;
            s.tree_size = p.tree_size;
            s.complete = p.forest_complete;
        }
        const bool crossing = p.kind == WorldObjectKind::level_crossing || p.crossing_parameters != defaults.crossing_parameters
                              || p.crash_probability != 0.0f || p.crossing_flags != 0 || p.crossing_tracks != 0
                              || p.crossing_timing != defaults.crossing_timing;
        const bool spawner = p.kind == WorldObjectKind::car_spawner || p.car_frequency != defaults.car_frequency
                             || p.car_average_speed != defaults.car_average_speed;
        // A crossing's and a spawner's items are in their own components.
        if (!crossing && (!p.rail_items.empty() || (!spawner && !p.road_items.empty()))) {
            auto& s = object.add<MstsTrackItems>();
            s.rail_items = p.rail_items;
            if (!spawner) s.road_items = p.road_items;
        }
        if (crossing) {
            auto& s = object.add<MstsLevelCrossing>();
            s.parameters = p.crossing_parameters;
            s.crash_probability = p.crash_probability;
            s.flags = p.crossing_flags;
            s.tracks = p.crossing_tracks;
            s.timing = p.crossing_timing;
            s.rail_items = p.rail_items;
            s.road_items = p.road_items;
        }
        if (spawner) {
            auto& s = object.add<MstsCarSpawner>();
            s.frequency = p.car_frequency;
            s.average_speed = p.car_average_speed;
            s.road_items = p.road_items;
        }
        if (p.kind == WorldObjectKind::speed_post || !p.speed_digit_texture.empty() || !p.speed_signs.empty()
            || p.speed_text_size != defaults.speed_text_size) {
            auto& s = object.add<MstsSpeedPost>();
            s.digit_texture = p.speed_digit_texture;
            for (const auto& sign : p.speed_signs) s.signs.push_back({sign[0], sign[1], sign[2], sign[3]});
            s.text_size = p.speed_text_size;
        }
        if (p.kind == WorldObjectKind::pickup || p.pickup_type != 0 || p.pickup_type_value != 0.0f
            || p.pickup_speed_range != defaults.pickup_speed_range || p.pickup_capacity != defaults.pickup_capacity) {
            auto& s = object.add<MstsPickup>();
            s.type = p.pickup_type;
            s.type_value = p.pickup_type_value;
            s.speed_range = p.pickup_speed_range;
            s.capacity = p.pickup_capacity;
        }
        if (p.kind == WorldObjectKind::dynamic_track || !p.dynamic_track.empty() || p.elevation != 0.0f) {
            auto& s = object.add<MstsDyntrack>();
            for (const auto& d : p.dynamic_track) s.sections.push_back({d.curved, d.section, d.a, d.b});
            s.elevation = p.elevation;
        }
    }
    if (!tile.other_blocks.empty()) out->create(".w blocks").add<MstsWorldFile>().other = tile.other_blocks;
    return out;
}

formats::WorldTile scene_to_world_tile(const scene::Scene& scene, const std::int32_t tile_x, const std::int32_t tile_z) {
    formats::WorldTile tile;
    tile.tile_x = tile_x;
    tile.tile_z = tile_z;
    const auto objects = scene.ordered();
    tile.objects.reserve(objects.size());
    for (const auto* object : objects) {
        if (const auto* file = object->get<MstsWorldFile>())
            tile.other_blocks.insert(tile.other_blocks.end(), file->other.begin(), file->other.end());
        if (auto p = placement_of(*object, tile_x, tile_z)) tile.objects.push_back(std::move(*p));
    }
    return tile;
}

void link_prefab_parts(scene::Scene& scene, const std::int32_t tile_x, const std::int32_t tile_z) {
    std::vector<scene::Object*> fresh, linked;
    std::unordered_set<std::uint32_t> taken;
    for (auto* object : scene.ordered()) {
        const auto* link = object->get<scene::MstsLink>();
        const bool here = link && link->tile_x == tile_x && link->tile_z == tile_z;
        if (!object->get<scene::PrefabPart>()) {
            if (here) taken.insert(link->uid);
        } else if (object->get<MstsObject>() || object->get<scene::Light>()) {
            (here && link->uid >= prefab_uid_base && link->uid <= (prefab_uid_base | prefab_uid_mask) ? linked : fresh).push_back(object);
        }
    }
    for (auto* object : linked)
        if (!taken.insert(object->get<scene::MstsLink>()->uid).second) fresh.push_back(object);
    for (auto* object : fresh) {
        auto uid = prefab_uid_base | (static_cast<std::uint32_t>(object->id()) & prefab_uid_mask);
        while (!taken.insert(uid).second) uid = prefab_uid_base | ((uid + 1) & prefab_uid_mask);
        auto& link = object->add<scene::MstsLink>();
        link.tile_x = tile_x;
        link.tile_z = tile_z;
        link.uid = uid;
    }
}

bool tied_to_track(const WorldObjectKind kind) noexcept {
    switch (kind) {
    case WorldObjectKind::track:
    case WorldObjectKind::signal:
    case WorldObjectKind::speed_post:
    case WorldObjectKind::level_crossing:
    case WorldObjectKind::pickup:
    case WorldObjectKind::car_spawner:
    case WorldObjectKind::dynamic_track:
        return true;
    default:
        return false;
    }
}

formats::ShapeLight shape_light(const scene::Light& light, const std::string& name) {
    formats::ShapeLight lamp;
    const float reach = (std::max)(light.range, 0.1f);
    const bool cone = light.kind == scene::LightKind::cone;
    // A cone along the object's +Z; a sphere's reach below it.
    lamp.points_to = cone ? std::array{0.0f, 0.0f, reach} : std::array{0.0f, -reach, 0.0f};
    const float spread = cone ? reach * std::tan(glm::radians(std::clamp(light.half_angle, 0.5f, 89.0f))) : reach;
    lamp.radius = {spread, spread};
    const auto byte = [&](const float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v * light.intensity, 0.0f, 1.0f) * 255.0f)); };
    lamp.colour = 0xFF000000u | byte(light.colour.r) << 16 | byte(light.colour.g) << 8 | byte(light.colour.b);
    lamp.flags = cone ? "light_cone running" : "light_sphere running";
    lamp.name = name;
    return lamp;
}

namespace {

// The turn taking +Z to `d` (a unit vector), the shortest.
glm::quat aim_rotation(const glm::vec3& d) {
    const float c = d.z;
    if (c > 0.999999f) return glm::identity<glm::quat>();
    if (c < -0.999999f) return glm::quat(0.0f, 1.0f, 0.0f, 0.0f); // half a turn about X
    const glm::vec3 axis = glm::cross(glm::vec3{0.0f, 0.0f, 1.0f}, d);
    const float s = std::sqrt((1.0f + c) * 2.0f);
    return glm::normalize(glm::quat(s * 0.5f, axis.x / s, axis.y / s, axis.z / s));
}

} // namespace

void set_model_lamp(scene::Object& object, const formats::ShapeLight& lamp, const std::uint32_t index) {
    const glm::vec3 position{lamp.position[0], lamp.position[1], lamp.position[2]};
    const glm::vec3 to{lamp.points_to[0], lamp.points_to[1], lamp.points_to[2]};
    const float aim = glm::length(to - position);
    auto& t = object.transform();
    t.position = glm::dvec3(position);
    t.rotation = aim > 1e-6f ? aim_rotation((to - position) / aim) : glm::identity<glm::quat>();
    t.scale = glm::vec3{1.0f};
    auto* m = object.get<scene::ModelLamp>();
    if (!m) m = &object.add<scene::ModelLamp>();
    m->index = index;
    m->name = lamp.name;
    const auto channel = [&](const int shift) { return static_cast<float>((lamp.colour >> shift) & 0xFFu) / 255.0f; };
    m->colour = {channel(16), channel(8), channel(0)};
    m->alpha = channel(24);
    m->flags = lamp.flags;
    m->aim = aim;
    m->radius = {lamp.radius[0], lamp.radius[1]};
    m->distance = lamp.distance;
    m->attenuation = {lamp.attenuation[1], lamp.attenuation[2], lamp.attenuation[0]}; // the file's order
    m->spot_exponent = lamp.spot_exponent;
    m->source_radius = lamp.source_radius;
    m->auto_when_world_lit = lamp.auto_when_world_lit;
    m->light_fade = lamp.light_fade;
    m->array_count = lamp.array_count;
    m->array_step = {lamp.array_step[0], lamp.array_step[1], lamp.array_step[2]};
    m->candela = lamp.candela;
    m->lumens = lamp.lumens;
    m->kelvin = lamp.kelvin;
    m->shadow_priority = lamp.shadow_priority;
}

formats::ShapeLight model_lamp_light(const scene::Object& object) {
    formats::ShapeLight lamp;
    const auto* m = object.get<scene::ModelLamp>();
    if (!m) return lamp;
    const auto& t = object.transform();
    const glm::vec3 position(t.position);
    const glm::vec3 to = position + glm::normalize(t.rotation * glm::vec3{0.0f, 0.0f, 1.0f}) * (std::max)(m->aim, 0.0f);
    lamp.position = {position.x, position.y, position.z};
    // To 0.01 mm: the turn's float bits left out.
    const auto mm = [](const float v) { return static_cast<float>(std::round(static_cast<double>(v) * 1e5) / 1e5); };
    lamp.points_to = {mm(to.x), mm(to.y), mm(to.z)};
    const auto byte = [](const float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    lamp.colour = byte(m->alpha) << 24 | byte(m->colour.r) << 16 | byte(m->colour.g) << 8 | byte(m->colour.b);
    lamp.name = m->name;
    lamp.flags = m->flags;
    lamp.radius = {m->radius.x, m->radius.y};
    lamp.distance = m->distance;
    lamp.attenuation = {m->attenuation.z, m->attenuation.x, m->attenuation.y};
    lamp.spot_exponent = m->spot_exponent;
    lamp.source_radius = m->source_radius;
    lamp.auto_when_world_lit = m->auto_when_world_lit;
    lamp.light_fade = m->light_fade;
    lamp.array_count = m->array_count;
    lamp.array_step = {m->array_step.x, m->array_step.y, m->array_step.z};
    lamp.candela = m->candela;
    lamp.lumens = m->lumens;
    lamp.kelvin = m->kelvin;
    lamp.shadow_priority = m->shadow_priority;
    return lamp;
}

std::optional<WorldObjectPlacement> placement_of(const scene::Object& object, const std::int32_t tile_x, const std::int32_t tile_z) {
    const auto* msts = object.get<MstsObject>();
    const auto* light = object.get<scene::Light>();
    if ((!msts && !light) || !object.active_in_hierarchy()) return std::nullopt;
    {
        WorldObjectPlacement p;
        if (msts) {
            p.kind = msts->kind;
            p.static_flags = msts->static_flags;
            p.collide_flags = msts->collide_flags;
            p.other_fields = msts->other;
        }
        if (light) p.lights.push_back(shape_light(*light, object.name));
        // A root's own transform, to the bit; under a parent, with its.
        const auto pose = object.parent() ? scene::world_pose(object)
                                          : scene::Pose{object.transform().position, object.transform().rotation, object.transform().scale};
        p.position.x = pose.position.x;
        p.position.y = pose.position.y;
        p.position.z = pose.position.z;
        p.rotation = {-pose.rotation.x, -pose.rotation.y, -pose.rotation.z, pose.rotation.w};
        p.scale = {pose.scale.x, pose.scale.y, pose.scale.z};
        if (const auto* link = object.get<scene::MstsLink>()) {
            p.position.tile_x = link->tile_x;
            p.position.tile_z = link->tile_z;
            p.uid = link->uid;
        } else {
            p.position.tile_x = tile_x;
            p.position.tile_z = tile_z;
        }
        if (const auto* model = object.get<scene::Model>(); model && msts) p.shape_file = from_utf8(model->file.path);
        if (const auto* block = object.get<scene::Block>(); block && msts) p.structure = block_shape(*block);
        if (const auto* s = object.get<MstsSignal>()) {
            p.signal_sub_objects = s->sub_objects;
            for (const auto& u : s->units) p.signal_units.push_back({u.sub_object, u.track_item});
        }
        if (const auto* s = object.get<MstsTransfer>()) {
            p.transfer_width = s->width;
            p.transfer_height = s->height;
        }
        if (const auto* s = object.get<Forest>()) {
            p.tree_texture = s->tree_texture;
            p.forest_area = s->area;
            p.scale_range = s->scale_range;
            p.population = s->population;
            p.tree_size = s->tree_size;
            p.forest_complete = s->complete;
        }
        if (const auto* s = object.get<MstsTrackItems>()) {
            p.rail_items = s->rail_items;
            p.road_items = s->road_items;
        }
        if (const auto* s = object.get<MstsLevelCrossing>()) {
            p.crossing_parameters = s->parameters;
            p.crash_probability = s->crash_probability;
            p.crossing_flags = s->flags;
            p.crossing_tracks = s->tracks;
            p.crossing_timing = s->timing;
            p.rail_items = s->rail_items;
            p.road_items = s->road_items;
        }
        if (const auto* s = object.get<MstsCarSpawner>()) {
            p.car_frequency = s->frequency;
            p.car_average_speed = s->average_speed;
            p.road_items = s->road_items;
        }
        if (const auto* s = object.get<MstsSpeedPost>()) {
            p.speed_digit_texture = s->digit_texture;
            for (const auto& sign : s->signs) p.speed_signs.push_back({sign.x, sign.y, sign.z, sign.turn});
            p.speed_text_size = s->text_size;
        }
        if (const auto* s = object.get<MstsPickup>()) {
            p.pickup_type = s->type;
            p.pickup_type_value = s->type_value;
            p.pickup_speed_range = s->speed_range;
            p.pickup_capacity = s->capacity;
        }
        if (const auto* s = object.get<MstsDyntrack>()) {
            for (const auto& d : s->sections) p.dynamic_track.push_back({d.curved, d.section, d.a, d.b});
            p.elevation = s->elevation;
        }
        return p;
    }
}

std::string tile_scene_name(const std::int32_t tile_x, const std::int32_t tile_z) {
    return std::to_string(tile_x) + "_" + std::to_string(tile_z) + ".scene.json5";
}

std::optional<std::pair<std::int32_t, std::int32_t>> parse_tile_scene_name(std::string_view name) {
    for (const std::string_view tail : {std::string_view(".scene.json5.orc"), std::string_view(".scene.json5")}) {
        if (name.size() > tail.size() && name.substr(name.size() - tail.size()) == tail) {
            name.remove_suffix(tail.size());
            break;
        }
    }
    const auto bar = name.find('_');
    if (bar == std::string_view::npos || bar == 0 || bar + 1 >= name.size()) return std::nullopt;
    const auto number = [](std::string_view text) -> std::optional<std::int32_t> {
        bool minus = false;
        if (!text.empty() && (text[0] == '-' || text[0] == '+')) {
            minus = text[0] == '-';
            text.remove_prefix(1);
        }
        if (text.empty() || text.size() > 9) return std::nullopt;
        std::int32_t v = 0;
        for (const char c : text) {
            if (c < '0' || c > '9') return std::nullopt;
            v = v * 10 + (c - '0');
        }
        return minus ? -v : v;
    };
    const auto x = number(name.substr(0, bar)), z = number(name.substr(bar + 1));
    if (!x || !z) return std::nullopt;
    return std::pair{*x, *z};
}

namespace {

template <typename T>
bool bits(const T& a, const T& b) {
    return std::memcmp(&a, &b, sizeof(T)) == 0;
}
template <typename T, std::size_t N>
bool bits(const std::array<T, N>& a, const std::array<T, N>& b) {
    return std::memcmp(a.data(), b.data(), sizeof(T) * N) == 0;
}

} // namespace

bool same_placement(const WorldObjectPlacement& a, const WorldObjectPlacement& b, std::string* what) {
    std::ostringstream diff;
    const auto check = [&](const bool same, const char* name) {
        if (!same) diff << (diff.tellp() > 0 ? ", " : "") << name;
    };
    check(a.kind == b.kind, "kind");
    check(a.uid == b.uid, "uid");
    check(a.shape_file == b.shape_file, "shape_file");
    check(a.position.tile_x == b.position.tile_x && a.position.tile_z == b.position.tile_z, "tile");
    check(bits(a.position.x, b.position.x) && bits(a.position.y, b.position.y) && bits(a.position.z, b.position.z), "position");
    check(bits(a.rotation, b.rotation), "rotation");
    check(bits(a.scale, b.scale), "scale");
    check(a.signal_sub_objects == b.signal_sub_objects, "signal_sub_objects");
    check(a.signal_units.size() == b.signal_units.size()
              && std::equal(a.signal_units.begin(), a.signal_units.end(), b.signal_units.begin(),
                            [](const auto& x, const auto& y) { return x.sub_object == y.sub_object && x.track_item == y.track_item; }),
          "signal_units");
    check(a.collide_flags == b.collide_flags, "collide_flags");
    check(a.static_flags == b.static_flags, "static_flags");
    check(bits(a.transfer_width, b.transfer_width) && bits(a.transfer_height, b.transfer_height), "transfer");
    check(a.tree_texture == b.tree_texture && bits(a.forest_area, b.forest_area) && bits(a.scale_range, b.scale_range)
              && a.population == b.population && bits(a.tree_size, b.tree_size) && a.forest_complete == b.forest_complete,
          "forest");
    check(bits(a.crossing_parameters, b.crossing_parameters) && bits(a.crash_probability, b.crash_probability)
              && a.crossing_flags == b.crossing_flags && a.crossing_tracks == b.crossing_tracks && bits(a.crossing_timing, b.crossing_timing),
          "crossing");
    check(a.rail_items == b.rail_items && a.road_items == b.road_items, "items");
    check(bits(a.car_frequency, b.car_frequency) && bits(a.car_average_speed, b.car_average_speed), "car_spawner");
    check(a.speed_digit_texture == b.speed_digit_texture && a.speed_signs.size() == b.speed_signs.size()
              && std::equal(a.speed_signs.begin(), a.speed_signs.end(), b.speed_signs.begin(), [](const auto& x, const auto& y) { return bits(x, y); })
              && bits(a.speed_text_size, b.speed_text_size),
          "speed_post");
    check(a.pickup_type == b.pickup_type && bits(a.pickup_type_value, b.pickup_type_value) && bits(a.pickup_speed_range, b.pickup_speed_range)
              && bits(a.pickup_capacity, b.pickup_capacity),
          "pickup");
    check(a.dynamic_track.size() == b.dynamic_track.size()
              && std::equal(a.dynamic_track.begin(), a.dynamic_track.end(), b.dynamic_track.begin(),
                            [](const auto& x, const auto& y) { return x.curved == y.curved && x.section == y.section && bits(x.a, y.a) && bits(x.b, y.b); })
              && bits(a.elevation, b.elevation)
              && (a.track_curve == b.track_curve || (a.track_curve && b.track_curve && a.track_curve->hash == b.track_curve->hash)),
          "dynamic_track");
    check(a.catenary == b.catenary || (a.catenary && b.catenary && a.catenary->hash == b.catenary->hash), "catenary");
    check(a.structure == b.structure || (a.structure && b.structure && a.structure->hash == b.structure->hash), "structure");
    check(a.other_fields == b.other_fields, "other_fields");
    check(a.lights == b.lights, "lights");
    if (what) *what = diff.str();
    return diff.tellp() == 0;
}

} // namespace openrts::assets
