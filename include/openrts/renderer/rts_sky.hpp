// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <glm/vec4.hpp>

#include <openrts/formats/environment.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/rts_season.hpp>

// Time-of-day sky of the original RTS renderer (rts1.exe 0x417D74), see
// docs/reverse/sky.md. Backend-independent: it turns an environment file and a
// clock into satellite positions, layer fades and the scene's Light[0].
namespace openrts::renderer::rts {

// .trk Environment block condition for a season and weather, e.g. "SummerClear".
[[nodiscard]] const char* environment_condition(Season season, Weather weather) noexcept;

inline constexpr std::int32_t seconds_per_day = 86400;

// RTS config DefaultAmbientLight: lower bound of the sun's ambient colour when
// the environment has no world_environment_ambient_light.
inline constexpr std::uint32_t default_ambient_light = 0x151515;

struct SatelliteState {
    bool visible = false;
    float azimuth_degrees = 0.0f;
    float elevation_degrees = 0.0f;
    float scale = 0.0f;              // quad half size is 100 * scale (sun: * 1.5)
    std::uint32_t direct_colour = 0; // 0xAARRGGBB
    std::uint32_t ambient_colour = 0;
    // openRTS's: the same three colours mixed by weights kept in 0..1
    // (rts_sky.cpp, evaluate_satellite).
    std::uint32_t steady_direct_colour = 0;
    std::uint32_t steady_ambient_colour = 0;
};

struct SkyLayerState {
    bool visible = false;
    bool fading = false;
    float alpha = 1.0f;
    float uv_offset[2]{};
};

struct SkyState {
    std::vector<SatelliteState> satellites;
    std::vector<SkyLayerState> layers;
    bool night = false;
    // How lit the world is, RTS's dword_61D60C (0x408C19): the sun's ambient
    // and direct colours, before the ambient is raised, red, green and blue
    // averaged over the six. NIGHT_AUTO lamps with AutoWhenWorldLit use it.
    float world_lit = 0.0f;
    glm::vec4 clear_colour{0.0f};
    glm::vec4 fog_colour{0.0f};
    float fog_start = 300.0f;
    float fog_end = 500.0f;
    ModelLighting lighting{};
};

[[nodiscard]] glm::vec4 colour_from_argb(std::uint32_t argb);

// Keeps the per-layer UV scroll offsets, which RTS accumulates every frame.
class SkySimulation {
public:
    explicit SkySimulation(const formats::EnvironmentDefinition& environment);

    // `time_of_day` in seconds (with their fraction: RTS steps whole seconds,
    // and the sun and its shadows moved in jumps once a second), `elapsed`
    // frame time in seconds, `camera_tile_z` the camera's MSTS tile Z (RTS
    // derives the sun's culmination from it). `steady_colours`: the
    // satellites' steady colours light the world (openRTS's physically
    // based path), else RTS's own.
    [[nodiscard]] SkyState update(double time_of_day,
                                  float elapsed,
                                  std::int32_t camera_tile_z,
                                  Season season,
                                  bool steady_colours = false);

private:
    const formats::EnvironmentDefinition* environment_;
    std::vector<std::array<float, 2>> uv_offsets_;
};

// The latitude (degrees, north positive) of a route's tile row and its
// local z (metres north of the tile's centre): MSTS's world as Goode's
// homolosine projection.
[[nodiscard]] double route_latitude(std::int32_t tile_z, double z = 0.0);
// The tile row openRTS's own sun (a route with no environment) goes by: the
// route's while it is on that map; off it, or by a pole, 50° north's. A new
// route of the map editor begins at tile 0, which is the south pole: its
// sun stayed 10° up all day.
[[nodiscard]] std::int32_t own_sky_row(std::int32_t tile_z);
// The tile row a latitude has on that map: the sun of a route that lies on
// the globe by a point of its own (formats/route_geo.hpp).
[[nodiscard]] std::int32_t latitude_row(double latitude);

// Pure parts, exposed for tests.
[[nodiscard]] SatelliteState evaluate_satellite(const formats::SkySatellite& satellite,
                                                double time_of_day,
                                                std::int32_t camera_tile_z,
                                                Season season);
[[nodiscard]] SkyLayerState evaluate_layer_fade(const formats::SkyLayer& layer, double time_of_day);

} // namespace openrts::renderer::rts
