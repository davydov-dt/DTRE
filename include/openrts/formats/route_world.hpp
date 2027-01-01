// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/shape_description.hpp>

namespace openrts::formats {

// Edge length of an MSTS world tile, in metres.
inline constexpr double route_tile_size = 2048.0;

// Route-local coordinates stay separate from the tile address. This avoids
// precision loss while a renderer streams a large MSTS/RTS route.
struct RoutePosition {
    std::int32_t tile_x{};
    std::int32_t tile_z{};
    double x{};
    double y{};
    double z{};
};

// A route point tied to its place on the globe (route_geo.hpp): the route's
// map lies round it, undistorted near it. A route without one lies on
// MSTS's map of the world (msts_geo.hpp).
struct GeoAnchor {
    std::int32_t tile_x{};
    std::int32_t tile_z{};
    double x{}; // metres from the tile's centre, east and north
    double z{};
    double latitude{}; // degrees (WGS 84), + north
    double longitude{}; // + east
    static constexpr double most_latitude = 85.0;
    [[nodiscard]] bool valid() const noexcept;
    bool operator==(const GeoAnchor&) const = default;
};

// One entry of the .trk Environment block, e.g. SummerClear -> sun.env.
struct RouteEnvironment {
    std::string condition;
    std::string file;
};

struct RouteDefinition {
    std::string route_id;
    std::string name; // Name: what menus show (MSTS's, RTS's); empty when not given
    std::filesystem::path root;
    std::optional<RoutePosition> start;
    std::vector<RouteEnvironment> environments;
    // SpeedLimit / TempRestrictedSpeed, m/s (0: not given). RTS uses the
    // speed limit for speed posts that end a restriction (0x482680).
    float speed_limit{};
    float temp_restricted_speed{};
    // TimetableTollerance: s late at a stop still on time, for the
    // scenarios' trains without their own (RTS 0x407588; 0 without it).
    float timetable_tolerance{};
    // Electrified ( 1 ): RTS gives an electric engine its own voltage on a
    // route without an .electrotype (docs/electrification.md).
    bool electrified = false;
    // ORTSAddMountRoutePath ( "name" ), openRTS's own, any number of them:
    // other folders of ROUTES whose SHAPES and TEXTURES the route's objects
    // are looked up in too, after its own and before GLOBAL's (the ZDS
    // converter's shared ZDS_General: the game's library converted once;
    // routes that do not mount it never see it). RTS skips the token.
    std::vector<std::string> mounted_routes;
    // ORTSGeoAnchor ( tile_x tile_z x z latitude longitude ), openRTS's own:
    // where the route is on the globe. None: MSTS's map. RTS skips the token.
    std::optional<GeoAnchor> geo_anchor;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// World-file object kinds that place a shape file.
enum class WorldObjectKind {
    static_object,  // Static
    track,          // TrackObj: track section shape (usually GLOBAL/SHAPES)
    gantry,         // Gantry: catenary structures
    collide_object, // CollideObject
    signal,         // Signal
    speed_post,     // Speedpost
    transfer,       // Transfer: a texture laid on the ground (FileName is the texture)
    forest,         // Forest: trees built by RTS (0x4B3C40), no shape file
    level_crossing, // LevelCr: a crossing's shape, gates closed by trains (0x422C18)
    pickup,         // Pickup: a water tower, fuel point ... (drawn at rest)
    car_spawner,    // CarSpawner: road traffic between two road items, no shape file
    dynamic_track,  // Dyntrack: track laid by its sections, no shape file (RTS bends GLOBAL/SHAPES/dyntrack.s)
};

[[nodiscard]] const char* to_string(WorldObjectKind kind) noexcept;

// One head of a world `Signal`: the shape's sub-object and its TDB item.
struct WorldSignalUnit {
    std::uint32_t sub_object{};
    std::uint32_t track_item{}; // TrItemId (the second value; the first is the database, 0 = TDB)
};

// A Dyntrack's piece: TrackSection ( SectionCurve ( curved ) UiD a b ), five
// of them, those with UiD 4294967295 unused. A straight: a = its length (m);
// a curve: a = its angle (radians, + to the right), b = its radius (m)
// (MSTS's world file, as Open Rails reads it; PROBABLE for RTS).
struct DynamicTrackSection {
    bool curved = false;
    std::uint32_t section{}; // its TrackSection number in the route's tsection.dat
    float a{}, b{};
    [[nodiscard]] bool used() const noexcept { return section != 0xFFFFFFFFu; }
    [[nodiscard]] float length() const noexcept { return curved ? (a < 0.0f ? -a : a) * b : a; }
};

// openRTS's own: track laid along any curve (the editor's track scene,
// docs/editor.md stage 4: clothoids, vertical curves, cant), its centre
// line sampled. Each sample: its distance along, its place from the
// object's origin in the route's axes (x east, y up, z north; such an
// object is not turned), its heading (radians from north towards east),
// its grade (rise per metre) and its roll (radians, + the left rail up).
// `hash` tells one curve from another (the model made once a curve).
struct TrackCurveSample {
    float s{};
    std::array<float, 3> position{};
    float heading{};
    float grade{};
    float roll{};
};
struct TrackCurve {
    std::vector<TrackCurveSample> samples;
    std::uint64_t hash{};
};

// openRTS's own: the overhead contact line over a stretch of track, and its
// masts (the editor's track scene, track/catenary.hpp): round bars along
// their points, in the object's space (the route's axes from its place;
// such an object is not turned). A bar's radius runs evenly from its first
// point to its last. `hash` tells one from another (the model made once).
enum class CatenaryStuff : std::uint8_t { contact, messenger, dropper, concrete, steel, insulator };
struct CatenaryBar {
    CatenaryStuff stuff{};
    float radius_from{}, radius_to{}; // m
    std::uint32_t first{}, count{};   // of CatenaryShape::points
};
struct CatenaryShape {
    std::vector<std::array<float, 3>> points;
    std::vector<CatenaryBar> bars;
    std::uint64_t hash{};
};

// openRTS's own: a road, a platform or a fence of the editor's track scene
// (track/road.hpp): a mesh made of it, in the object's space, its parts by
// what they are made of and by the distance they are seen from (`level` 0
// the nearest; `level_distances` how far each is drawn). A vertex's `uv` is
// metres over the surface (the picture's scale is the renderer's), `across`
// its place in the wear over the whole surface: 0..1 across it, one 64 m
// along. A part with a `material` (from 1: of `materials`, files of the
// route) is drawn with it. `footprint`: the ground it covers, boxes in
// plan. `hash` tells one from another (the model made once).
//
// A `block` of the map editor's (scene/block.hpp, assets/block_model.hpp)
// is one too: its materials are the faces', one with no file the plain
// look; it is a model like any other (its shadow, no season of its own).
enum class StructureStuff : std::uint8_t {
    asphalt, slabs, gravel, dirt, // a road's own surface
    shoulder,                     // beside it, and its slopes
    paint,                        // white lines
    concrete, planks,             // a level crossing's deck
    platform_asphalt, platform_slabs, paving, // a platform's top
    edging,                       // its coping, its steps
    yellow, tactile,              // the line and the strip along its edge
    wall, steel,                  // under it, its railing
    fence_panel, fence_mesh,      // a fence's concrete, its wires (one sees through them)
    sheet_green, sheet_brown, sheet_grey // its corrugated sheets
};
struct StructureVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv{};
    std::array<float, 2> across{};
};
struct StructurePart {
    StructureStuff stuff{};
    std::uint8_t level{};
    std::uint8_t material{}; // 0: the stuff's own look
    std::uint32_t first{}, count{}; // of StructureShape::indices
};
struct StructureMaterial {
    std::string file; // from the route's folder
    float metres = 4.0f; // its picture covers
};
struct StructureBox {
    std::array<float, 2> centre{}; // x, z
    std::array<float, 2> along{0.0f, 1.0f};
    float half_length{}, half_width{};
};
struct StructureShape {
    std::vector<StructureVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<StructurePart> parts;
    std::vector<StructureMaterial> materials;
    std::vector<float> level_distances; // m
    std::vector<StructureBox> footprint;
    std::uint64_t hash{};
    bool block = false;
};

struct WorldObjectPlacement {
    WorldObjectKind kind = WorldObjectKind::static_object;
    std::uint32_t uid{};
    std::filesystem::path shape_file;
    RoutePosition position;
    std::array<float, 4> rotation{0.f, 0.f, 0.f, 1.f};
    // Its scale along its own axes: 1 in MSTS's files (no Matrix3x3 read);
    // an openRTS scene's object may set it (docs/editor.md, 3.1).
    std::array<float, 3> scale{1.f, 1.f, 1.f};
    // Signals: SignalSubObj (bit n = sub-object n shown) and the heads.
    std::uint32_t signal_sub_objects{};
    std::vector<WorldSignalUnit> signal_units;
    // CollideFlags (RTS 0x41B6D0, object +60): non-zero without bit 2 makes
    // the object an obstacle for derailed cars (RTS 0x58A630).
    std::uint32_t collide_flags{};
    // StaticFlags (hex, object +56): 0x40000 Terrain and 0x200000 Global
    // decide the object's draw pass (rts1.exe 0x4E0BFC).
    std::uint32_t static_flags{};
    // A transfer's Width and Height in metres (RTS's default 100).
    float transfer_width = 100.0f;
    float transfer_height = 100.0f;
    // Forest (rts1.exe 0x41B6D0, built by 0x4B3C40): TreeTexture, Area (100 x
    // 100 m), ScaleRange (read; RTS does not use it), Population (at most
    // 10000), TreeSize. RTS builds it only with TreeTexture, ScaleRange,
    // Population and TreeSize all given (`forest_complete`).
    std::string tree_texture;
    std::array<float, 2> forest_area{100.0f, 100.0f};
    std::array<float, 2> scale_range{};
    std::uint32_t population{};
    std::array<float, 2> tree_size{};
    bool forest_complete = false;
    // LevelCr: LevelCrParameters ( time distance ) (25 s, 50 m), CrashProbability,
    // LevelCrData ( flags tracks ), LevelCrTiming ( initial serious anim ) (60,
    // 60, 5 s); TrItemId ( 0 n ) a rail item, ( 1 n ) a road item.
    std::array<float, 2> crossing_parameters{25.0f, 50.0f};
    float crash_probability{};
    std::uint32_t crossing_flags{};
    std::uint32_t crossing_tracks{};
    std::array<float, 3> crossing_timing{60.0f, 60.0f, 5.0f};
    std::vector<std::uint32_t> rail_items;
    std::vector<std::uint32_t> road_items; // a car spawner's too: start, end
    // CarSpawner: CarFrequency (30 s), CarAvSpeed (20 m/s).
    float car_frequency = 30.0f;
    float car_average_speed = 20.0f;
    // Speedpost (the game writes its number on it; MSTS speedpost.dat):
    // Speed_Digit_Tex (0-9 in a 4 x 4 grid), Speed_Sign_Shape ( n then n
    // plates: x y z in the shape and its turn about Y, radians ),
    // Speed_Text_Size ( height, advance, raise ) in metres.
    std::string speed_digit_texture;
    std::vector<std::array<float, 4>> speed_signs;
    std::array<float, 3> speed_text_size{};
    // openRTS's (no world file has it): each plate's text in
    // Speed_Sign_Shape's order, a two-sided post's (a kilometre post's
    // kilometre that ends on each side); none: the game writes its item's
    // number on every plate, as RTS does.
    std::vector<std::string> speed_sign_texts;
    // Pickup (MSTS): PickupType ( type value ), SpeedRange ( min max ) m/s,
    // PickupCapacity ( stock rate ).
    std::uint16_t pickup_type{};
    float pickup_type_value{};
    std::array<float, 2> pickup_speed_range{};
    std::array<float, 2> pickup_capacity{};
    // Dyntrack: its sections in order (the used ones), Elevation (read).
    std::vector<DynamicTrackSection> dynamic_track;
    float elevation{};
    // A Dyntrack of openRTS's own: laid along this curve instead of the
    // sections (never in a .w; the editor's live world).
    std::shared_ptr<const TrackCurve> track_curve;
    // A Gantry of openRTS's own: this contact line, no shape file (never in
    // a .w either).
    std::shared_ptr<const CatenaryShape> catenary;
    // openRTS's own: a road's, a platform's or a fence's mesh (StructureShape).
    std::shared_ptr<const StructureShape> structure;
    // The object's fields openRTS does not read (VDbId, StaticDetailLevel,
    // ...), as the file has them: kept by the converter's scenes.
    std::vector<std::string> other_fields;
    // openRTS's own: the object's lamps (an openRTS scene's Light
    // components, docs/editor.md 3.1), in its space; a .w has none. With no
    // shape_file the object is its lamps alone.
    std::vector<ShapeLight> lights;
};

struct WorldTile {
    std::int32_t tile_x{};
    std::int32_t tile_z{};
    // Every object with a shape file, in file order.
    std::vector<WorldObjectPlacement> objects;
    // The file's other blocks inside Tr_Worldfile (VDbIdCount, ViewDbSphere,
    // objects of kinds openRTS does not place), as written: kept by the
    // converter's scenes.
    std::vector<std::string> other_blocks;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// The tile of a name w+XXXXXX+ZZZZZZ.<any>: the world file .w and its
// sounds .ws beside it.
[[nodiscard]] std::optional<std::pair<std::int32_t, std::int32_t>>
parse_world_tile_name(std::string_view filename);
// The tile of a world file w+XXXXXX+ZZZZZZ.w only (not its .ws sounds).
[[nodiscard]] std::optional<std::pair<std::int32_t, std::int32_t>>
parse_world_file_name(std::string_view filename);
[[nodiscard]] RouteDefinition load_route_definition(const std::filesystem::path& route_root);
[[nodiscard]] WorldTile load_world_tile(const std::filesystem::path& file);

// Parsing from decoded file contents; `filename` gives the tile address.
[[nodiscard]] RouteDefinition parse_route_definition(std::string_view trk_bytes);

// The .trk written back (docs/editor.md, 2.5: a converted route's Route
// component): the blocks parse_route_definition reads, from `route`, and the
// file's other top-level blocks as they were (route_file_other_blocks: a
// .trk's blocks inside Tr_RouteFile but those). UTF-8 text; utf16_file_bytes
// makes it an MSTS file (UTF-16LE with its BOM).
[[nodiscard]] std::vector<std::string> route_file_other_blocks(std::string_view trk_bytes, std::string* error = nullptr);
[[nodiscard]] std::string route_file_text(const RouteDefinition& route, const std::vector<std::string>& other_blocks);
[[nodiscard]] std::string utf16_file_bytes(std::string_view utf8);
[[nodiscard]] WorldTile parse_world_tile(std::string_view bytes, std::string_view filename);

// Through the content VFS: `route` is the route folder (ROUTES/<name>); the
// .trk is `<name>.trk`, or the only .trk in the folder.
[[nodiscard]] RouteDefinition load_route_definition(const core::Vfs& vfs, const core::VirtualPath& route);
// A route's ORTSAddMountRoutePath folders path-mounted onto it
// (Vfs::mount_path ROUTES/<name> -> the route): the shared content its
// .trk names shows under its own folders; the index rebuilt when any.
// Each one's id (0: not mounted, `error` says why).
struct RouteMount {
    std::string name;
    std::size_t id{};
    std::string error;
};
std::vector<RouteMount> mount_route_paths(core::Vfs& vfs, const core::VirtualPath& route);
[[nodiscard]] WorldTile load_world_tile(const core::Vfs& vfs, const core::VirtualPath& file);

} // namespace openrts::formats
