// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The mist (openRTS's own, the new renderer; docs/experimental-effects.md,
// "The mist"): a damp haze in all the air, and a layer of mist lying on the
// ground, thinning with height, uneven, slowly drifting. The aerial
// perspective (common/effects_main.wgsl) draws both, the lamps' light in the
// air (lamp_air.hpp) lights both. Here, without the video card: how thick it
// is by the weather, the hour and the season.
//
// The same for every player of a network game: only the server's clock,
// season and weather go into it, its drift goes by the game's time, its
// waves stand on the route's ground, and nothing is random.

#include <array>
#include <cstddef>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <openrts/renderer/rts_season.hpp>

namespace openrts::renderer {

// When the sun rises and sets, s of the day: the route's environment's (its
// file's, the same for everyone). Nought both: the season's at the middle
// latitudes.
struct SunHours {
    double rise = 0.0, set = 0.0;
};

struct AirWeather {
    rts::Season season = rts::Season::summer;
    double time_of_day = 0.0;   // s
    SunHours sun;
    float cloud = 0.42f;        // the clouds' cover, 0..1
    float precipitation = 0.0f; // 0 none, 1 rain or snow, up to 3 a blizzard
    bool snow = false;
    float wet = 0.0f;           // what the rain of the last two hours left, 0..1 (WeatherCycle::lately)
    float haze = 0.0f;          // the Atmosphere's haze beyond the Earth's clear air, per metre (FogRing::haze)
};

// How damp the night's air is, 0 (day) .. 1: it cools and grows damp from
// the sunset on, most at the sunrise, dry again some three hours after; an
// autumn's night the dampest, a winter's the driest.
[[nodiscard]] float night_damp(rts::Season season, double time_of_day, const SunHours& sun = {}) noexcept;
// How much a morning it is, 0..1: from some two hours before the sunrise to
// two and a half after it; a winter's a fifth.
[[nodiscard]] float morning_damp(rts::Season season, double time_of_day, const SunHours& sun = {}) noexcept;

// The mist's thickness (extinction per metre: 3 over the visibility in
// metres, the WMO's) and its layer's height.
struct Mist {
    float air = 0.0f;     // in all the air, over the clear day's
    float ground = 0.0f;  // the layer's at the ground
    float height = 15.0f; // m: the layer thins by e over this
    float most = 2.5f;    // the layer's greatest optical depth: the land far off stays seen
    float patches = 0.0f; // a morning's low patches where they are densest (ground_mist.hpp)
    float glow = 0.0f;    // the damp air that shines towards a low sun there, per metre
    float dew = 0.0f;     // on the grass and all that lies open (ground_mist.hpp), 0..1
    [[nodiscard]] bool any() const noexcept { return air > 0.0f || ground > 0.0f; }
};
// None on a clear or fairly cloudy day.
[[nodiscard]] Mist mist_of(const AirWeather& weather) noexcept;

// Mist as the scene draws it: its thickness, the ground it lies on (its
// height in the scene, m) and its waves at the eye.
struct MistWaves {
    static constexpr std::size_t count = 3;
    std::array<glm::vec2, count> way{}; // radians a metre, x and z
    std::array<float, count> phase{};   // at the eye, 0 .. 2 pi
    std::array<float, count> share{};   // how far each thins and thickens the layer
};
struct SceneMist {
    Mist mist;
    float base = 0.0f;
    MistWaves waves;
};
// So many times as thick (the player's strength, 0..3).
[[nodiscard]] SceneMist scaled_mist(SceneMist mist, float strength) noexcept;
// The layer's unevenness round a point of the route (m from its zero tile's
// middle, x east, z north) at a time of day (s): three slow waves 90 to 310 m
// long. Whole turns a day, so midnight does not show.
[[nodiscard]] MistWaves mist_waves(double x, double z, double time_of_day) noexcept;

// The layer gathers from about so far on (m, mist_near in the shader): at a
// distance d it is as thick as over d x d / (d + this) of it.
inline constexpr float mist_near = 90.0f;
// The optical depth of the layer, under its Mist::most, between an eye at the height `eye` (the
// scene's, m) and `ray` from it: what the shader works out (common/mist.wgsl).
[[nodiscard]] float mist_depth(const SceneMist& mist, float eye, const glm::vec3& ray) noexcept;

} // namespace openrts::renderer
