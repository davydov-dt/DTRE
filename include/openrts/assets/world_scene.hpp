// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A world tile as a scene and back (docs/editor.md, 2.5 and 2.4's bridge):
// the converter makes Scenes/tiles/<x>_<z>.scene.json5 of each WORLD/*.w;
// a built route keeps the built scenes, and RouteContent turns them back
// into the placements the game reads (formats::WorldTile), the streamer,
// signals, crossings, the server ... unchanged.
//
// Each placement is one object: its Transform (the position in the tile's
// metres, the rotation applied: the conjugate of the file's QDirection, as
// route_space.cpp has it), MstsLink (tile, UiD), Model (its shape file,
// when it has one), MstsObject (its kind and flags), MstsTrackItems (its
// items of the track, no crossing's and no spawner's) and the kind's own
// component with every value the file gave (MstsSignal, MstsTransfer,
// Forest, MstsLevelCrossing, MstsCarSpawner, MstsSpeedPost, MstsPickup,
// MstsDyntrack). Back, a placement is exactly the one read: the same bits
// (tests: every tile of the installed routes).

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>

namespace openrts::assets {

struct MstsObject;
struct MstsTrackItems;
struct MstsSignalUnit;
struct MstsSignal;
struct MstsTransfer;
struct Forest;
struct MstsLevelCrossing;
struct MstsCarSpawner;
struct MstsSpeedSign;
struct MstsSpeedPost;
struct MstsPickup;
struct MstsDyntrackSection;
struct MstsDyntrack;
struct RouteEnvironmentEntry;
struct Route;
struct RouteAnchor;
struct MstsWorldFile;
void describe(reflect::Type<MstsWorldFile>& type);
void describe(reflect::Type<RouteEnvironmentEntry>& type);
void describe(reflect::Type<Route>& type);
void describe(reflect::Type<RouteAnchor>& type);
void describe(reflect::Type<MstsObject>& type);
void describe(reflect::Type<MstsTrackItems>& type);
void describe(reflect::Type<MstsSignalUnit>& type);
void describe(reflect::Type<MstsSignal>& type);
void describe(reflect::Type<MstsTransfer>& type);
void describe(reflect::Type<Forest>& type);
void describe(reflect::Type<MstsLevelCrossing>& type);
void describe(reflect::Type<MstsCarSpawner>& type);
void describe(reflect::Type<MstsSpeedSign>& type);
void describe(reflect::Type<MstsSpeedPost>& type);
void describe(reflect::Type<MstsPickup>& type);
void describe(reflect::Type<MstsDyntrackSection>& type);
void describe(reflect::Type<MstsDyntrack>& type);

// What a .w block it was, and the flags every kind has.
struct MstsObject final : scene::ComponentOf<MstsObject> {
    formats::WorldObjectKind kind = formats::WorldObjectKind::static_object;
    std::uint32_t static_flags{};
    std::uint32_t collide_flags{};
    // Its fields openRTS does not read, as the .w had them.
    std::vector<std::string> other;
};

// The TDB's (rail) and the RDB's (road) items a speed post, a platform, a
// siding or a pickup is tied to (TrItemId). A level crossing's are in
// MstsLevelCrossing, a car spawner's in MstsCarSpawner; until 2026-12-25
// every kind's were in MstsLevelCrossing, and a scene that has them there
// is read as before.
struct MstsTrackItems final : scene::ComponentOf<MstsTrackItems> {
    std::vector<std::uint32_t> rail_items;
    std::vector<std::uint32_t> road_items;
};

// The tile's .w blocks that are no placement (VDbIdCount, ViewDbSphere,
// kinds openRTS does not place), as written: one object of the tile's
// scene holds them.
struct MstsWorldFile final : scene::ComponentOf<MstsWorldFile> {
    std::vector<std::string> other;
};

struct MstsSignalUnit {
    std::uint32_t sub_object{};
    std::uint32_t track_item{};
    bool operator==(const MstsSignalUnit&) const = default;
};
struct MstsSignal final : scene::ComponentOf<MstsSignal> {
    std::uint32_t sub_objects{};
    std::vector<MstsSignalUnit> units;
};

struct MstsTransfer final : scene::ComponentOf<MstsTransfer> {
    float width = 100.0f;
    float height = 100.0f;
};

// Trees built by the game (RTS's forest).
struct Forest final : scene::ComponentOf<Forest> {
    std::string tree_texture;
    std::array<float, 2> area{100.0f, 100.0f};
    std::array<float, 2> scale_range{};
    std::uint32_t population{};
    std::array<float, 2> tree_size{};
    bool complete = false;
};

struct MstsLevelCrossing final : scene::ComponentOf<MstsLevelCrossing> {
    std::array<float, 2> parameters{25.0f, 50.0f};
    float crash_probability{};
    std::uint32_t flags{};
    std::uint32_t tracks{};
    std::array<float, 3> timing{60.0f, 60.0f, 5.0f};
    std::vector<std::uint32_t> rail_items;
    std::vector<std::uint32_t> road_items;
};

struct MstsCarSpawner final : scene::ComponentOf<MstsCarSpawner> {
    float frequency = 30.0f;
    float average_speed = 20.0f;
    std::vector<std::uint32_t> road_items;
};

struct MstsSpeedSign {
    float x{}, y{}, z{}, turn{};
    bool operator==(const MstsSpeedSign&) const = default;
};
struct MstsSpeedPost final : scene::ComponentOf<MstsSpeedPost> {
    std::string digit_texture;
    std::vector<MstsSpeedSign> signs;
    std::array<float, 3> text_size{};
};

struct MstsPickup final : scene::ComponentOf<MstsPickup> {
    std::uint16_t type{};
    float type_value{};
    std::array<float, 2> speed_range{};
    std::array<float, 2> capacity{};
};

struct MstsDyntrackSection {
    bool curved = false;
    std::uint32_t section{};
    float a{}, b{};
    bool operator==(const MstsDyntrackSection&) const = default;
};
struct MstsDyntrack final : scene::ComponentOf<MstsDyntrack> {
    std::vector<MstsDyntrackSection> sections;
    float elevation{};
};

struct RouteEnvironmentEntry {
    std::string condition;
    std::string file;
    bool operator==(const RouteEnvironmentEntry&) const = default;
};
// The route itself (Scenes/route.scene.json5): what its .trk held. The
// build writes the .trk of it (`file`), the game reads that; the .trk's
// blocks the game does not read are kept as they were (`other`).
struct Route final : scene::ComponentOf<Route> {
    std::string file; // the .trk's name, "Kuban_RTS.trk"
    std::string route_id;
    std::string name;
    bool has_start = false;
    std::int32_t start_tile_x{}, start_tile_z{};
    double start_x{}, start_z{};
    std::vector<RouteEnvironmentEntry> environments;
    float speed_limit{};           // m/s
    float temp_restricted_speed{}; // m/s
    float timetable_tolerance{};   // s
    bool electrified = false;
    std::vector<std::string> mounted_routes;
    std::vector<std::string> other;
};

// Where the route is on the globe (docs/editor.md, stage 7), beside its
// Route: a point of its own, a route place tied to a latitude and a
// longitude (formats/route_geo.hpp), or MSTS's map said on purpose. A route
// scene without one (every one written before it) lies on MSTS's map.
enum class RouteMap : std::uint8_t { own, msts };
struct RouteAnchor final : scene::ComponentOf<RouteAnchor> {
    RouteMap map = RouteMap::own;
    std::int32_t tile_x{}, tile_z{};
    double x{}, z{}; // metres from the tile's centre
    double latitude{}, longitude{};
};
// The route's point a scene has (nullopt: MSTS's map).
[[nodiscard]] std::optional<formats::GeoAnchor> scene_geo_anchor(const scene::Scene& scene);

// A .trk as the route's scene (one object with its Route), and the .trk's
// bytes of a scene's Route (nullopt: no Route in it).
[[nodiscard]] std::unique_ptr<scene::Scene> route_to_scene(const formats::RouteDefinition& route, const std::string& file,
                                                           const std::vector<std::string>& other);
struct RouteFile {
    std::string file;  // its name
    std::string bytes; // UTF-16LE, as MSTS writes them
};
[[nodiscard]] std::optional<RouteFile> scene_route_file(const scene::Scene& scene);

// The scene's own components and these.
void register_world_components(scene::Registry& registry);
// One registry with them all (made once).
[[nodiscard]] const scene::Registry& world_registry();

// A tile's placements as a scene (the objects in file order, roots), and
// back. `error`: what the scene lacks to be a tile (an object without its
// MstsObject is not a placement and is left out).
[[nodiscard]] std::unique_ptr<scene::Scene> world_tile_to_scene(const formats::WorldTile& tile);
[[nodiscard]] formats::WorldTile scene_to_world_tile(const scene::Scene& scene, std::int32_t tile_x, std::int32_t tile_z);
// One object's placement as scene_to_world_tile makes it: its pose with its
// parents' (a root's its own, to the bit), its scale; nullopt when it is no
// placement (no MstsObject, or it or a parent not active).
[[nodiscard]] std::optional<formats::WorldObjectPlacement> placement_of(const scene::Object& object, std::int32_t tile_x,
                                                                         std::int32_t tile_z);
// The parts of a tile's prefab copies (scene/prefab.hpp) that are
// placements: each given its link, a UiD of its own from 0x20000000 up, made
// of the part's id (the next free one on a clash), so the editor and the
// built route have the same. Those with one of this tile keep it. (The
// tile's own objects are numbered from 1, the track scene's from
// 0x40000000: track/placements.hpp; the models a build makes of a tile's
// blocks, project/block_models.hpp, from 0x60000000.)
inline constexpr std::uint32_t prefab_uid_base = 0x20000000u;
inline constexpr std::uint32_t prefab_uid_mask = 0x1FFFFFFFu;
inline constexpr std::uint32_t block_uid_base = 0x60000000u;
[[nodiscard]] constexpr bool merged_blocks_uid(const std::uint32_t uid) noexcept { return uid >= block_uid_base && uid < 0x80000000u; }
void link_prefab_parts(scene::Scene& scene, std::int32_t tile_x, std::int32_t tile_z);
// A model's lamp on its child object (scene::ModelLamp, docs/editor.md
// 3.1): its Transform the lamp's place in the model (at its position, aimed
// along +Z at its PointsTo) and the rest of the lamp's fields; and back.
void set_model_lamp(scene::Object& object, const formats::ShapeLight& lamp, std::uint32_t index);
[[nodiscard]] formats::ShapeLight model_lamp_light(const scene::Object& object);

// The kinds the track database (or the road one) refers to: their objects
// stay where they are till the editor's track stages (docs/editor.md, 3.1).
[[nodiscard]] bool tied_to_track(formats::WorldObjectKind kind) noexcept;

// Scenes/tiles/<x>_<z>.scene.json5: the tile's scene file name, and the
// tile of a name.
[[nodiscard]] std::string tile_scene_name(std::int32_t tile_x, std::int32_t tile_z);
[[nodiscard]] std::optional<std::pair<std::int32_t, std::int32_t>> parse_tile_scene_name(std::string_view name);

// Two placements the same (every value, floats by their bits).
[[nodiscard]] bool same_placement(const formats::WorldObjectPlacement& a, const formats::WorldObjectPlacement& b, std::string* what = nullptr);

} // namespace openrts::assets
