// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// How hard the rain and snow fall and the wind near the ground (docs/
// weather.md, "Wind"): the controls the players' World tab, the server's
// window and the dispatcher's console share. On the wire these are
// net::OpenrtsWeatherEffects (0x45D8); here plain values, so the interface
// needs no network.

#include <string>

namespace openrts::ui {

struct WeatherEffectsChoice {
    // 0 as the weather, 1 a drizzle, 2 rain, 3 a downpour, 4 `amount`, 5 a blizzard.
    int strength = 0;
    float amount = 1.0f; // RTS's density times this, 0.1 .. 3 (strength 4)
    bool wind_by_hand = false; // false: the route's environment's wind
    float wind_speed = 5.0f;   // m/s, 0 .. 30 on the slider
    float wind_from = 270.0f;  // the compass bearing it blows from: 0 north, 90 east
};

// What the controls did this frame.
struct WeatherEffectsEdit {
    bool changed = false; // a value changed (a slider: as it is dragged)
    bool active = false;  // a slider is held
    bool done = false;    // a change finished: a pick, or a slider let go
};

// The point of eight a wind blows from, in words ("westerly (from the
// west)"), in the interface language.
[[nodiscard]] const char* wind_point_text(float from_degrees);
// The wind in words: "calm" under 0.5 m/s, else its point and speed
// ("westerly (from the west), 7 m/s").
[[nodiscard]] std::string wind_words(float speed, float from_degrees);

// The strength's combo (with its own number for "my own"), then the wind:
// the environment's or set by hand (its speed, where it blows from, and
// that in words beside them). `environment_wind`: what the route's
// environment blows, in words, shown under "as the route's environment"
// (none: nothing shown).
WeatherEffectsEdit weather_effects_controls(WeatherEffectsChoice& choice, const char* environment_wind = nullptr);

} // namespace openrts::ui
