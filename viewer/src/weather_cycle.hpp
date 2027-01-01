// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's dynamic weather (docs/weather.md, "Dynamic weather"; testers'
// proposal 2026-11-17): the clouds' cover, the rain or snow and the
// thunderstorms change by themselves over the game's time, from a climate
// (the season's or the player's own), and can be changed by hand in the
// game. RTS has a weather fixed for the whole game.
//
// The weather is a function of the game's time and a seed, as the lightning
// is (lightning.hpp): whoever has the same seed and clock has the same
// weather, so a server can later give it to every player with no package
// but the seed. Single player for now.

#include <cstdint>
#include <optional>
#include <vector>

#include <openrts/formats/environment.hpp>
#include <openrts/renderer/rts_season.hpp>
#include <openrts/renderer/rain_left.hpp>

namespace openrts::viewer {

// The weather at a moment.
struct WeatherMix {
    float cloud = 0.42f;       // the clouds' cover, 0..1
    float precipitation = 0.0f; // 0 none .. 1 heavy (rain, or snow in winter)
    float storm = 0.0f;        // 0 .. 1 a thunderstorm's strength (lightning, darker clouds)
    bool snow = false;         // what falls: snow (winter) or rain
};

// How a place's weather goes.
struct WeatherClimate {
    float cloudiness = 0.5f; // the clouds' usual cover when nothing falls, 0..1
    float wet = 0.3f;        // the share of spells with rain or snow, 0..1
    float storms = 0.2f;     // the share of rains that are thunderstorms, 0..1 (none in winter)
};

// The season's climate (by_season): winter overcast with snow, spring and
// autumn rainy, summer clearer with thunderstorms.
[[nodiscard]] WeatherClimate season_climate(renderer::rts::Season season) noexcept;

struct WeatherSettings {
    bool dynamic = false;  // off: the weather chosen stays (as RTS)
    bool by_season = true; // the season's climate, else `climate`
    WeatherClimate climate;
    float spell_minutes = 45.0f;  // a weather lasts about this long, game minutes (10..240)
    float change_minutes = 12.0f; // it turns into the next over this long (1..60, at most half a spell)
};

// The weather `seed` gives at game time `time` (s since the cycle began):
// spells of about `spell_minutes` (each starting up to half a spell late),
// each turning into the next over `change_minutes`.
[[nodiscard]] WeatherMix weather_at(double time, std::uint64_t seed, const WeatherSettings& settings, renderer::rts::Season season);

// What the scene makes of a mix: RTS's weather (its environment file,
// textures, falling drops, sound, the rails) once 8 % of the precipitation
// falls, and a thunderstorm once its strength is 0.3 with rain.
[[nodiscard]] renderer::rts::Weather rts_weather(const WeatherMix& mix) noexcept;
[[nodiscard]] bool storming(const WeatherMix& mix) noexcept;
// The cover the sky shows: the mix's clouds, closed ahead of what falls
// (the rain or snow comes under a grey sky, not out of a fair one while a
// change blends both at one pace): most of the way by the time it begins
// to fall, all of it (rain 90 %, snow 95 %, storm 97 %) soon after.
[[nodiscard]] float sky_cover(const WeatherMix& mix) noexcept;
// Smoothly between two mixes (t 0..1).
[[nodiscard]] WeatherMix blend(const WeatherMix& a, const WeatherMix& b, float t) noexcept;

// The game's weather: its settings, seed and clock, and a change asked by
// hand (the panel's "now"): the weather goes to `forced` over a change,
// holds it a spell, and goes back to the cycle over another change.
struct WeatherCycle {
    WeatherSettings settings;
    std::uint64_t seed = 1;
    double time = 0.0; // game seconds the cycle has run
    std::optional<WeatherMix> forced;
    WeatherMix forced_from;
    double forced_at = 0.0;
    // The weather shown (the scene eases it towards `now`, so a setting
    // changed by hand does not jump), for the panel.
    WeatherMix shown;
    bool shown_valid = false;

    [[nodiscard]] WeatherMix now(renderer::rts::Season season) const { return at(time, season); }
    // At another moment of its clock (what was forced since: not yet).
    [[nodiscard]] WeatherMix at(double then, renderer::rts::Season season) const;
    // How wet the rain of the last two hours left the ground, 0..1: the
    // heaviest of it, drying evenly over the two (the mist's, mist.hpp). By
    // the cycle's own clock, so a player who has just joined has the same.
    [[nodiscard]] float lately(renderer::rts::Season season) const;
    // What its rain has left on the ground (the wet surfaces', wet_places.hpp),
    // likewise.
    [[nodiscard]] renderer::RainLeft rain_left(renderer::rts::Season season) const;
    // Ask for `target` from now on (from what is shown).
    void force(const WeatherMix& target);
    // Game seconds until the cycle's next spell begins to come (none while forced).
    [[nodiscard]] std::optional<double> next_change() const;
};

// The one the panel and the scene share.
[[nodiscard]] WeatherCycle& weather_cycle();

// The wind near the ground (docs/weather.md, "Wind"; 2026-12-20, the user):
// the route's environment's, or set by hand.
struct WindChoice {
    bool by_hand = false; // false: the environment's
    float speed = 5.0f;   // m/s
    float from = 270.0f;  // the compass bearing it blows from, degrees: 0 north, 90 east
};
// RTS's environments blow (1 0 0) at 3 m/s: a wind set by hand is written
// so, its direction speed / 3 long (scene_wind).
inline constexpr float rts_wind_speed = 3.0f;
// The layers the scene's rain, snow, smoke and snow dust take (x east, z
// north). The environment's as they are; `speed_only` >= 0 (--wind) their
// speed so, their direction kept (none: one along x up to 1000 m). Set by
// hand: one layer blowing from `from` at `speed`, up to the environment's
// lowest layer that blows (200 m, RTS's usual, without one); its direction
// speed / rts_wind_speed long, its speed rts_wind_speed: the smoke takes the
// direction alone (rts1.exe 0x50D3B4), the rain and snow the direction
// times the speed, so both follow the speed set.
[[nodiscard]] std::vector<formats::EnvWindLayer> scene_wind(const std::vector<formats::EnvWindLayer>& environment, const WindChoice& choice,
                                                           float speed_only = -1.0f);
// What a layer blows (its direction times its speed): m/s, and the bearing
// it blows from (0 north, 90 east); none when still.
struct WindAt {
    float speed{};
    float from{};
};
[[nodiscard]] std::optional<WindAt> layer_wind(const formats::EnvWindLayer& layer);
// The environment's lowest layer that blows: none when all are still.
[[nodiscard]] std::optional<WindAt> environment_wind(const std::vector<formats::EnvWindLayer>& environment);

} // namespace openrts::viewer
