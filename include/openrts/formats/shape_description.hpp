// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/cargo.hpp>

namespace openrts::formats {

// ESD_Alternative_Texture bits (MSTS): an image is taken from a subfolder
// of the folder it is found in (TEXTURES\NIGHT, ...) when that applies.
inline constexpr std::uint32_t alternative_snow = 0x1;        // SNOW in winter, or snowing outside summer
inline constexpr std::uint32_t alternative_snow_track = 0x2;  // as snow
inline constexpr std::uint32_t alternative_spring = 0x4;      // SPRING
inline constexpr std::uint32_t alternative_autumn = 0x8;      // AUTUMN
inline constexpr std::uint32_t alternative_winter = 0x10;     // WINTER
inline constexpr std::uint32_t alternative_spring_snow = 0x20;
inline constexpr std::uint32_t alternative_autumn_snow = 0x40;
inline constexpr std::uint32_t alternative_winter_snow = 0x80;
inline constexpr std::uint32_t alternative_night = 0x100;     // NIGHT at night

// A light source of a shape (RTS ESD_LightSources): as a cab's LightSources,
// in the shape's space. RTS lights the scene with it (lights.glsl).
struct ShapeLight {
    std::array<float, 3> position{}, points_to{};
    std::array<float, 2> radius{};      // Radius ( rX rZ ): half sizes at the PointsTo plane
    std::uint32_t colour = 0xFFFFFFFFu; // AARRGGBB
    std::string flags;                  // lower case: light_cone light_sphere night_auto night_only ...
    float distance{};                   // Distance: lit within this far of the camera, m (0: not given)
    std::array<float, 3> attenuation{2.0f, 0.6f, 0.4f}; // kind (2 linear), start share, length share
    float spot_exponent{};
    float source_radius{};
    // NIGHT_AUTO: > 0 lit while the world is at most this lit (RTS 0x4B0284,
    // SkyState::world_lit), else lit at night.
    float auto_when_world_lit{};
    float light_fade{}; // LightFade's first value, s
    // LightArray ( n dx dy dz ): n lamps, each the one before moved by
    // (dx, dy, dz) in the shape's space (a platform's row of lamps); 0 or 1:
    // one lamp.
    std::uint32_t array_count{};
    std::array<float, 3> array_step{};
    // openRTS's photometric lamp (renderer/photometric.hpp; the experimental
    // path): ORTSCandela, ORTSLumens, ORTSKelvin; 0 not given.
    float candela{}, lumens{}, kelvin{};
    // Projection ( size ): the generated projection texture's size, 16..1024,
    // 128 by default (RTSFileReference, LightSource static); CompressToDXT ():
    // the generated texture in DXT.
    std::uint32_t projection = 128;
    bool compress_to_dxt = false;
    // openRTS's own label (ORTSName ( "..." )), to tell lamps apart in the
    // inspector; RTS skips it.
    std::string name;
    // openRTS: ORTSShadowPriority ( n ), 0..5: how much it wants one of the
    // lamps' shadow maps (SceneEffects::choose_lamp_shadows). 0 never (it
    // lights but throws no shadow: a gantry's small side lamps), 1 ordinary
    // (not given), 2 a station lamp whose shadow falls into the cab, 5 a
    // floodlight over most of a station. ORTSNoShadow ( 1 ) reads as 0.
    int shadow_priority = 1;

    [[nodiscard]] bool operator==(const ShapeLight&) const = default;
};

// A box the engineer walks on, climbs or is stopped by (RTS 0x4BB7BC,
// docs/reverse/walking.md): ESD_Complex_Box ( rx ry rz tx ty tz x1 y1 z1 x2
// y2 z2 ), the box between the corners turned by rx, ry, rz degrees (Rx·Ry·Rz,
// in RTS's own frame, X negated) and moved by (tx, ty, tz) in the shape's;
// an ESD_Bounding_Box ( x1 y1 z1 x2 y2 z2 ) is one such box, when there is
// no ESD_Complex. As the file writes them; low and high: the corners sorted.
struct WalkBox {
    std::array<float, 3> rotation{};    // degrees, as written
    std::array<float, 3> translation{}; // as written
    std::array<float, 3> low{}, high{}; // the corners, sorted per axis
};

struct PickupObject {
    std::array<std::uint32_t, 2> types{};
    std::string cargo;
    std::array<float, 2> capacity{};
    std::array<float, 2> speed{};
    float length = 2.0f;
    std::array<float, 6> area{};
    bool has_area = false;
    std::vector<std::array<float, 3>> points;
    std::array<float, 2> animation{};
    std::uint32_t crane_type{};
    bool crane_oriented = false;
};

struct ShapeDescription {
    std::filesystem::path shape_file;
    std::uint32_t alternative_texture{}; // ESD_Alternative_Texture bits
    // ESD_Detail_Level ( i ): the minimal detail level at which the shape is
    // shown (RTSFileFormat.dat: "минимальный уровень детализации, при котором
    // отображается модель"). All 0..10 in the content; 0 in most.
    std::int32_t detail_level{};
    // ESD_Software_DLev ( i ): RTS's software renderer detail level (the
    // reference has no description; 0 is usual, 2 and 3 occur).
    std::int32_t software_detail_level{};
    bool no_visual_obstruction{}; // ESD_No_Visual_Obstruction ()
    bool check_details_visible{}; // ESD_CheckDetailsVisible (): visibility per primitive
    // ESD_Cover_Terrain ( bitmask ): the terrain objects the shape affects:
    // 1 blocks grass, 2 blocks snow, 4 rain pools on it, 8 snow cover on it,
    // 16 shields what is below it from rain (RTSFileFormat.dat).
    std::uint32_t cover_terrain{};
    // ESD_GrassHeight / ESD_SnowHeight ( f ): grass / snow height factors in
    // the shape's bounds; 0 (the default) draws none.
    float grass_height{};
    float snow_height{};
    // ESD_Tunnel ( length borderwidth tunnelwidth tunnelheight mouthlength ):
    // a tunnel mouth's collision volume (MSTS and RTS .sd; 242 shapes).
    std::array<float, 5> tunnel{};
    bool has_tunnel{};
    // ESD_Sphere ( x y z r ): carried by four shapes (birds, deer), all with
    // the same values; its meaning is not known.
    std::array<float, 4> sphere{};
    bool has_sphere{};
    bool sub_object{}; // ESD_SubObj (): the shape has a night sub-object (MSTS)
    bool snapable{};   // ESD_Snapable (): editor snapping hint (MSTS)
    std::vector<ShapeLight> lights;      // ESD_LightSources
    std::vector<WalkBox> boxes;          // ESD_Complex, else ESD_Bounding_Box
    std::optional<PickupObject> pickup_object; // our cargo_system's
    std::optional<PickupDescription> pickup;   // cargo_view.hpp: the shape is a pickup
    // ESD_Dyntrack ( ShapeLength ( m ) CurveSubdivision ( m ) ): the shape is
    // the piece of track RTS bends along dynamic track (GLOBAL/SHAPES/
    // dyntrack.s: 20 m, cut every 5 m on a curve).
    float dyntrack_length{};
    float dyntrack_subdivision{};
};

struct ShapeDescriptionResult {
    std::optional<ShapeDescription> value;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return value.has_value(); }
};

// Reads the model filename from the root Shape(...) node of an MSTS/RTS
// text SD file, its ESD_Alternative_Texture and ESD_LightSources.
[[nodiscard]] ShapeDescriptionResult parse_shape_description(std::string_view text);
[[nodiscard]] ShapeDescriptionResult load_shape_description(const std::filesystem::path& file);
[[nodiscard]] ShapeDescriptionResult load_shape_description(const core::Vfs& vfs, const core::VirtualPath& file);

// `lights` as a LightSources ( n LightSource ( ... ) ... ) block (the .sd's
// ESD_LightSources syntax), each line led by `indent`: openRTS's override of
// a shape keeps its lamps so (shape_override.hpp).
[[nodiscard]] std::string write_shape_lights(const std::vector<ShapeLight>& lights, std::string_view indent = {});

} // namespace openrts::formats
