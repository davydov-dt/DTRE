// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The air of openRTS's own sky (native_sky.hpp): how much of each thing that
// colours the sky and the sunsets there is, as a share of the Earth's on a
// clear day (the defaults: the sky as it always was). A Graphics setting
// (viewer/src/atmosphere_ui.cpp: presets and sliders); read each frame, so
// a change shows at once (the sky's table is drawn every frame).
//
// What sets the colours (docs/experimental-effects.md, "The sky's air:
// atmosphere settings"): the air's molecules scatter blue light most (Rayleigh, as
// 1/wavelength^4), so the sky is blue and a low sun, its light crossing
// some 40 times the air of a high one, is left orange and red; haze and
// dust (aerosol: Mie) scatter all colours nearly alike, whiten the sky and
// dim the sun, the smaller their particles the more they redden it; soot
// takes light without scattering it; ozone takes orange and yellow-green
// (its Chappuis band), keeping the twilight's zenith blue; and a layer of
// droplets high up in the stratosphere (after a volcano) is still lit by
// the reddened sun after it has set and glows pink and purple.

#include <cstddef>

namespace openrts::renderer {

struct Atmosphere {
    // The share of haze's extinction it absorbs on the Earth's clear day:
    // 1 - 3.996 / 4.40 (Mie scattering over extinction, Hillaire 2020).
    static constexpr float earth_haze_absorption = 0.0918182f;

    float air = 1.0f;                // the air's molecules (Rayleigh), times the Earth's: the sky's blue
    float haze = 1.0f;               // haze and dust near the ground (aerosol, Mie), times the Earth's clear day
    float haze_height = 1200.0f;     // m: its scale height (it thins by e over this)
    float particles = 0.0f;          // their size, as the Angstrom exponent: 0 large (white haze), 2 small (smoke: a red sun); below 0 a blue sun
    float soot = earth_haze_absorption; // the share of the haze's extinction absorbed (soot), not scattered
    float ozone = 1.0f;              // ozone, times the Earth's: the twilight's blue and purple
    float volcanic = 0.0f;           // a stratospheric aerosol layer (volcanic): its optical depth straight up at 550 nm
    float volcanic_height = 20000.0f; // m: its middle

    bool operator==(const Atmosphere&) const = default;
};

// The player's (the sky's next frame reads it).
inline Atmosphere& atmosphere() {
    static Atmosphere air;
    return air;
}

// Each setting's range (the sliders', and what a saved value is held to).
struct AtmosphereRange {
    float low, high;
};
inline constexpr AtmosphereRange atmosphere_air_range{0.25f, 4.0f};
inline constexpr AtmosphereRange atmosphere_haze_range{0.0f, 300.0f};
inline constexpr AtmosphereRange atmosphere_haze_height_range{300.0f, 6000.0f};
inline constexpr AtmosphereRange atmosphere_particles_range{-1.0f, 3.0f};
inline constexpr AtmosphereRange atmosphere_soot_range{0.0f, 0.8f};
inline constexpr AtmosphereRange atmosphere_ozone_range{0.0f, 8.0f};
inline constexpr AtmosphereRange atmosphere_volcanic_range{0.0f, 0.5f};
inline constexpr AtmosphereRange atmosphere_volcanic_height_range{12000.0f, 32000.0f};

// The settings held within their ranges.
[[nodiscard]] Atmosphere clamped(const Atmosphere& air);

// The air as the sky's light sees it: per metre at sea level (the haze at
// the ground, the layers at their peaks), for red, green and blue (680, 550
// and 440 nm, as the Rayleigh coefficients' ratios have them).
struct AtmosphereMedium {
    double rayleigh[3]{};
    double mie_scattering[3]{};
    double mie_extinction[3]{};
    double ozone[3]{};
    double layer[3]{};          // the volcanic layer at its peak (scatters what it takes)
    double haze_height = 1200.0; // m
    double layer_height = 20000.0; // m
    // The Earth's own settings: drawn as the sky always was (8 even steps
    // towards the sun). Any other: 16 steps crowded near the point and 32
    // along the view, out to 600 km: thick low haze and a thin high layer
    // fell between the even steps.
    bool earth = true;
};
[[nodiscard]] AtmosphereMedium atmosphere_medium(const Atmosphere& air);

// The volcanic layer's profile: (1 - x^2)^2 over x = (h - middle) / this,
// smooth so that the steps leave no bands; its column 16/15 of it.
inline constexpr double volcanic_half_width = 7000.0;

// Presets: the Earth's clear day first (the default), then real cases that
// show what the colours come from, then one for fun (their names and what
// they show: viewer/src/atmosphere_ui.cpp).
struct AtmospherePreset {
    const char* id; // earth, haze, smoke, volcano, mountain, raspberry
    Atmosphere air;
};
inline constexpr std::size_t atmosphere_preset_count = 6;
[[nodiscard]] const AtmospherePreset& atmosphere_preset(std::size_t index);
// The preset the settings are; atmosphere_preset_count when none ("custom").
[[nodiscard]] std::size_t matching_atmosphere_preset(const Atmosphere& air);

} // namespace openrts::renderer
