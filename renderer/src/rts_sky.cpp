// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/rts_sky.hpp>

#include <openrts/formats/msts_geo.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <glm/common.hpp>

namespace openrts::renderer::rts {
namespace {

constexpr double pi = 3.141592653589793;

// Tiles with Z at or above this are on RTS's "northern" branch of the
// azimuth formula.
constexpr std::int32_t northern_tile_z = 12384;

[[nodiscard]] std::uint8_t channel(const std::uint32_t argb, const int shift) {
    return static_cast<std::uint8_t>((argb >> shift) & 0xFF);
}

// Weighted sum of three colours per channel, stored as RTS does: values from
// 256 up saturate to 255, smaller ones (including negative) are truncated to a byte.
[[nodiscard]] std::uint32_t blend_colours(const std::uint32_t (&colours)[3], const double (&weights)[3]) {
    std::uint32_t result = 0xFF000000u;
    for (const int shift : {0, 8, 16}) {
        const auto value = static_cast<std::int64_t>(channel(colours[0], shift) * weights[0]
                                                     + channel(colours[1], shift) * weights[1]
                                                     + channel(colours[2], shift) * weights[2]);
        const auto byte = value < 256 ? static_cast<std::uint8_t>(value) : std::uint8_t{255};
        result |= static_cast<std::uint32_t>(byte) << shift;
    }
    return result;
}

[[nodiscard]] glm::vec3 sun_direction(const float azimuth_degrees, const float elevation_degrees) {
    return rts_sun_direction(azimuth_degrees, elevation_degrees);
}

} // namespace

const char* environment_condition(const Season season, const Weather weather) noexcept {
    static constexpr const char* conditions[4][3] = {
        {"SpringClear", "SpringSnow", "SpringRain"},
        {"SummerClear", "SummerSnow", "SummerRain"},
        {"AutumnClear", "AutumnSnow", "AutumnRain"},
        {"WinterClear", "WinterSnow", "WinterRain"},
    };
    return conditions[static_cast<int>(season) % 4][static_cast<int>(weather) % 3];
}

glm::vec4 colour_from_argb(const std::uint32_t argb) {
    constexpr float scale = 1.0f / 255.0f;
    return {channel(argb, 16) * scale, channel(argb, 8) * scale, channel(argb, 0) * scale, channel(argb, 24) * scale};
}

double route_latitude(const std::int32_t tile_z, const double z) {
    // MSTS's world is Goode's homolosine projection of a sphere of
    // 6370997 m, its upper edge 8673000 m north, tile row 16385 there, 2048 m
    // tiles (a tile's local 0 its centre): sinusoidal up to 40°44'11.8",
    // Mollweide above it (moved 0.0528035274542 R towards the equator).
    // Routes placed where they are agree: Novokuznetsk's start 53.73°
    // (53.75°), Pavlovsk's 51.2° (the town 50.45°), Kuban's 44.3° (45°).
    constexpr double radius = 6370997.0;
    const double y = 8673000.0 - (16385.0 - tile_z) * 2048.0 + 1024.0 + z;
    if (std::abs(y) <= 0.710987989993 * radius) return y / radius * 180.0 / pi;
    const double moved = y + (y >= 0.0 ? 0.0528035274542 : -0.0528035274542) * radius;
    const double theta = std::asin(std::clamp(moved / (1.4142135623731 * radius), -1.0, 1.0));
    const double sine = std::clamp((2.0 * theta + std::sin(2.0 * theta)) / pi, -1.0, 1.0);
    return std::asin(sine) * 180.0 / pi;
}

std::int32_t own_sky_row(const std::int32_t tile_z) {
    constexpr std::int32_t fifty_north = 14848;
    return std::abs(route_latitude(tile_z)) < 75.0 ? tile_z : fifty_north;
}

std::int32_t latitude_row(const double latitude) {
    // By the map's middle meridian, never off it.
    const auto place = formats::msts_route_position(std::clamp(latitude, -89.0, 89.0), 30.0);
    return place ? place->tile_z : own_sky_row(0);
}

SatelliteState evaluate_satellite(const formats::SkySatellite& satellite,
                                  const double time_of_day,
                                  const std::int32_t camera_tile_z,
                                  const Season season) {
    SatelliteState state;
    const bool northern = camera_tile_z >= northern_tile_z;
    const double rise_position = satellite.rise_position;

    // Twilight margin around rise and set.
    auto margin = std::abs(satellite.set_time - satellite.rise_time) / 10;
    margin = northern ? static_cast<std::int32_t>((180.0 - rise_position) / 90.0 * margin)
                      : static_cast<std::int32_t>(margin * ((rise_position - 180.0) / 90.0));

    auto now = time_of_day;
    if (satellite.rise_time < 0 && now - seconds_per_day > satellite.rise_time) now -= seconds_per_day;
    if (!(satellite.rise_time - margin <= now && margin + satellite.set_time >= now)) return state;
    state.visible = true;

    const double half = std::abs(satellite.set_time - satellite.rise_time) / 2;
    const auto culmination = static_cast<std::int32_t>(satellite.rise_time + half);
    const double height = 1.0 - std::abs(culmination - now) / half; // 1 at culmination, 0 at rise/set
    const double low = 1.0 - height;

    if (northern) {
        state.azimuth_degrees = static_cast<float>(now <= culmination ? (180.0 - rise_position) * height + rise_position
                                                                      : rise_position * low + 180.0);
    } else {
        state.azimuth_degrees = static_cast<float>(now <= culmination ? rise_position - rise_position * low
                                                                      : -height * rise_position);
    }

    // The noon height: the tile row's own latitude, the season's 22.5° up
    // or down as RTS's. RTS takes the row as a crude latitude
    // ((0x4000 - row) * 0.0225°): some 5.5° too far north everywhere, and a
    // route placed high up the map (Uspensk, row 15540: 71° by it, 64.4°
    // by the projection) got a winter sun under the horizon all day, a dusk
    // at noon (testers 2026-11-29). RTS lights its day by the environment's
    // colours whatever the sun's height; here the light is the sun's, so
    // while the file's day lasts it climbs 10° at least.
    double culmination_elevation = 90.0 - std::abs(route_latitude(camera_tile_z));
    if (season == Season::summer) {
        culmination_elevation += 22.5;
    } else if (season == Season::winter) {
        culmination_elevation -= 22.5;
    }
    culmination_elevation = std::clamp(culmination_elevation, 10.0, 90.0);
    state.elevation_degrees = static_cast<float>(std::sin(height * pi / 2.0) * culmination_elevation);
    state.scale = static_cast<float>((satellite.low_scale * low + satellite.high_scale * height) * 0.01);

    // Colour weights for rise, high and set colours.
    double weights[3]{};
    if (margin == 0) {
        weights[1] = 1.0; // RTS would divide by zero here
    } else if (satellite.rise_time > now) {
        weights[0] = 1.0 - static_cast<double>(satellite.rise_time - now) / margin;
    } else if (satellite.set_time < now) {
        weights[2] = 1.0 - static_cast<double>(now - satellite.set_time) / margin;
    } else if (std::abs(now - culmination) >= 3 * margin) {
        if (now >= culmination) {
            weights[1] = static_cast<double>(satellite.set_time - now) / margin;
            weights[2] = 1.0 - weights[1];
        } else {
            weights[1] = static_cast<double>(now - satellite.rise_time) / margin;
            weights[0] = 1.0 - weights[1];
        }
    } else {
        weights[1] = 1.0;
    }
    state.ambient_colour = blend_colours(satellite.ambient_colours, weights);
    state.direct_colour = blend_colours(satellite.direct_colours, weights);

    // openRTS's colours. RTS's weights above leave 0..1 for most of the day
    // when the margin is short (a sun rising near the south: rise_position
    // 166, Pavlovsk's 13 min): past 3 margins from noon its high colour is
    // weighted by the time since the rise over the margin (Pavlovsk at 9:00
    // 11.6, the rise colour -10.6), the channels saturating or wrapping
    // round: the direct colour blue in the morning, pink at 10:30, cyan
    // after 15:00 (testers 2026-12-09). RTS hides most of it: its ambient
    // saturates white by the same weights, and its shaders light by the
    // larger of the two; openRTS's physically based light takes the direct
    // colour as the sun's. Here each weight stays in 0..1: the rise colour
    // gives way to the high one over the margin after the rise, the high
    // one to the set one over the margin before the set.
    double steady[3]{};
    const double span = std::abs(static_cast<double>(margin));
    if (span == 0.0) {
        steady[1] = 1.0;
    } else if (now < satellite.rise_time) {
        steady[0] = std::clamp(1.0 - (satellite.rise_time - now) / span, 0.0, 1.0);
    } else if (now > satellite.set_time) {
        steady[2] = std::clamp(1.0 - (now - satellite.set_time) / span, 0.0, 1.0);
    } else if (now - satellite.rise_time < span) {
        steady[1] = (now - satellite.rise_time) / span;
        steady[0] = 1.0 - steady[1];
    } else if (satellite.set_time - now < span) {
        steady[1] = (satellite.set_time - now) / span;
        steady[2] = 1.0 - steady[1];
    } else {
        steady[1] = 1.0;
    }
    state.steady_ambient_colour = blend_colours(satellite.ambient_colours, steady);
    state.steady_direct_colour = blend_colours(satellite.direct_colours, steady);
    return state;
}

SkyLayerState evaluate_layer_fade(const formats::SkyLayer& layer, const double time_of_day) {
    SkyLayerState state;
    auto now = time_of_day;
    if (layer.fade_in_start < 0 && layer.fade_in_start + seconds_per_day < now) now -= seconds_per_day;

    if (layer.fade_in_start != 0 && layer.fade_in_end > now) {
        const auto duration = static_cast<double>(layer.fade_in_end - layer.fade_in_start);
        auto value = duration != 0.0 ? (layer.fade_in_end - now) / duration : 0.0;
        value = value <= 1.0 ? 1.0 - value : 0.0;
        state.alpha = static_cast<float>(value);
        state.fading = true;
    }
    if (layer.fade_out_start != 0 && layer.fade_out_start < now) {
        const auto duration = static_cast<double>(layer.fade_out_end - layer.fade_out_start);
        auto value = duration != 0.0 ? (now - layer.fade_out_start) / duration : 0.0;
        value = value <= 1.0 ? 1.0 - value : 0.0;
        state.alpha = static_cast<float>(value);
        state.fading = true;
    }
    state.visible = state.alpha > 0.0f;
    return state;
}

SkySimulation::SkySimulation(const formats::EnvironmentDefinition& environment)
    : environment_(&environment), uv_offsets_(environment.sky_layers.size(), {0.0f, 0.0f}) {}

SkyState SkySimulation::update(const double time_of_day,
                               const float elapsed,
                               const std::int32_t camera_tile_z,
                               const Season season,
                               const bool steady_colours) {
    SkyState state;
    const auto& environment = *environment_;

    for (const auto& satellite : environment.satellites) {
        state.satellites.push_back(evaluate_satellite(satellite, time_of_day, camera_tile_z, season));
    }
    if (!environment.satellites.empty()) {
        const auto& sun_definition = environment.satellites.front();
        auto now = time_of_day;
        if (sun_definition.rise_time < 0 && now - seconds_per_day > sun_definition.rise_time) now -= seconds_per_day;
        state.night = sun_definition.rise_time > now || sun_definition.set_time < now;
    }

    // The first satellite is the sun and provides Light[0] and the sky colours.
    // How lit the world is stays RTS's (the lamps NIGHT_AUTO switches on).
    if (!state.satellites.empty()) {
        const auto rts_direct = colour_from_argb(state.satellites.front().direct_colour);
        const auto rts_ambient = colour_from_argb(state.satellites.front().ambient_colour);
        state.world_lit = (rts_ambient.r + rts_ambient.g + rts_ambient.b + rts_direct.r + rts_direct.g + rts_direct.b) / 6.0f;
    }
    if (steady_colours) {
        for (auto& satellite : state.satellites) {
            satellite.direct_colour = satellite.steady_direct_colour;
            satellite.ambient_colour = satellite.steady_ambient_colour;
        }
    }
    const auto sun = state.satellites.empty() ? SatelliteState{} : state.satellites.front();
    const auto direct = colour_from_argb(sun.direct_colour);
    auto ambient = colour_from_argb(sun.ambient_colour);
    const auto ambient_floor = colour_from_argb(environment.ambient_light.value_or(default_ambient_light));
    ambient = glm::vec4{glm::max(glm::vec3{ambient}, glm::vec3{ambient_floor}), ambient.w};

    state.lighting.sun_diffuse = direct;
    state.lighting.sun_ambient = ambient;
    state.lighting.sun_direction = sun_direction(sun.azimuth_degrees, sun.elevation_degrees);
    state.clear_colour = direct;

    const float fog_fade = sun.elevation_degrees >= -0.04f ? 1.0f : (std::max)(sun.elevation_degrees * 0.5f + 1.0f, 0.0f);
    state.fog_colour = direct * fog_fade;

    state.fog_end = 500.0f;
    for (std::size_t i = 0; i < environment.sky_layers.size(); ++i) {
        const auto& layer = environment.sky_layers[i];
        auto fade = evaluate_layer_fade(layer, time_of_day);

        if (!layer.shader.frames.empty() && layer.shader.frames.front().has_uv_scroll) {
            const auto& frame = layer.shader.frames.front();
            for (int axis = 0; axis < 2; ++axis) {
                auto& offset = uv_offsets_[i][axis];
                offset += frame.uv_scroll[axis] * elapsed;
                if (std::fabs(offset) > 2.0f) offset = std::fmod(offset, 2.0f);
            }
        }
        fade.uv_offset[0] = uv_offsets_[i][0];
        fade.uv_offset[1] = uv_offsets_[i][1];

        if (fade.visible && !layer.edge_steps.empty()) {
            state.fog_end = (std::max)(state.fog_end, static_cast<float>(layer.edge_steps.back().radius) - 100.0f);
        }
        state.layers.push_back(fade);
    }
    return state;
}

} // namespace openrts::renderer::rts
