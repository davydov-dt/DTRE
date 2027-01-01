// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own (the new renderer; docs/experimental-effects.md, "Signals
// light the track"): a signal's burning lens as a light source. RTS and
// openRTS until 2026-12-31 drew a signal's light as a glowing spot only: the
// track, the sleepers and the grass before it stayed dark.
//
// How strong: GOST 11947-90 gives the least axial light of a lens set over a
// 10 cd lamp: at a mast red 1560 cd, yellow 3100, green 1950, blue 130, lunar
// white 2500; at a dwarf signal some two thirds of it. In the light of a
// screen's red, green and blue (their weights in the eye 0.21, 0.72, 0.07)
// that is one number for every colour within a factor of 1.4, some 2500 (a
// red lens alone gives three times as much): so a lens gives the scene
// 2500 cd x its own colour, no table of colours.
//
// Where to: a lens is aimed far down the track, its beam a few degrees wide;
// its spreading glass and its insert for a near driver throw a little of the
// light all round the front. Two soft cones stand for the two:
//  - the beam: 600 cd (for white) on the axis, half as bright at 4 degrees,
//    nothing at 8: the flux of 2500 cd over 3.3 degrees. It lights what
//    stands far before the lens and glints on the rails' heads;
//  - the spill: 12 cd, half as bright at 40 degrees, nothing at 60: a faint
//    colour on the ground at the mast's foot, gone some metres on.
// Together some 25 lm of the 125 of a 10 cd lamp.
//
// The hood itself and the shield round the lens (2026-12-31): a third light,
// near the eye only, a small ball in the hood before the glass. The spill
// widens from the glass and leaves the hood's root dark, the very place a
// lens lights most: the ball fills it. It ends just past the hood's wall
// (lens_hood), so what the hood hides stays dark: the hoods of the dark
// lenses next to it, the ground, most of the shield. It has the lens's
// own colour with no white: near a lamp the glints on the glass's rim are
// far brighter than white and would show white in a red lens.
//
// The colour: a lens passes a broad band, not a screen's pure primary: a
// tenth of its light is taken as white, so that the ballast keeps its own.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/photometric.hpp>

namespace openrts::renderer {

// Signals farther from the eye light nothing (m); the light goes out
// softly over the last third.
inline constexpr float signal_lamp_far = 300.0f;
inline constexpr float signal_lamp_fade_from = 200.0f;
// The two cones: the tangents of their half angles and their light on the
// axis for a white lens (cd).
inline constexpr float signal_beam_tangent = 0.14f;
inline constexpr float signal_beam_candela = 600.0f;
inline constexpr float signal_spill_tangent = 1.7f;
inline constexpr float signal_spill_candela = 12.0f;
// The spill is seen near only: gone at this distance from the eye (m).
inline constexpr float signal_spill_far = 120.0f;
// Their reach (m): where their light falls to this (the scene's units), at
// most signal_lamp_reach.
inline constexpr float signal_lamp_least = 0.0013f;
inline constexpr float signal_lamp_reach = 150.0f;
// A hood's light: a hood's radius from its lamp (the scene's units), whole up
// to the first distance from the eye, gone at the second (m).
inline constexpr float signal_hood_light = 8.0f;
inline constexpr float signal_hood_fade_from = 50.0f;
inline constexpr float signal_hood_far = 80.0f;
// The share of a lens's light taken as white.
inline constexpr float signal_lamp_white = 0.1f;

// A lens burning, in the scene's space.
struct SignalLens {
    glm::vec3 at{};                    // in front of its glass
    glm::vec3 facing{0.0f, 0.0f, 1.0f}; // the way it shines (unit)
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    glm::vec3 colour{1.0f};            // as its sigcfg gives it (display, 0..1)
    float area = 1.0f;                 // of a whole lens's
    float hood_radius = 0.0f;          // its hood's (lens_hood), m; 0: none
};

// The hood over a lens, looked for in its signal's triangles (three points
// each): `lens` in front of its glass, facing -z as every lens of a signal's
// shape does, y up. From points along the axis, 4 cm apart, the nearest
// surface above; a hood holds without a gap from the glass on. None (0, 0):
// nothing within 35 cm over the lens, or less than 6 cm long.
struct LensHood {
    float radius = 0.0f;
    float length = 0.0f;
};
[[nodiscard]] inline LensHood lens_hood(const std::span<const glm::vec3> triangles, const glm::vec3& lens) {
    constexpr float step = 0.04f, reach = 0.35f, longest = 0.6f, nearest = 0.03f;
    constexpr std::size_t stations = static_cast<std::size_t>(longest / step);
    std::array<float, stations> above;
    above.fill(reach);
    for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
        // From the lens: x aside, y up, z ahead.
        const auto from = [&](const glm::vec3& p) { return glm::vec3{p.x - lens.x, p.y - lens.y, lens.z - p.z}; };
        const glm::vec3 a = from(triangles[t]), b = from(triangles[t + 1]), c = from(triangles[t + 2]);
        if ((std::min)({a.x, b.x, c.x}) > 0.0f || (std::max)({a.x, b.x, c.x}) < 0.0f) continue;
        if ((std::max)({a.y, b.y, c.y}) < nearest || (std::min)({a.y, b.y, c.y}) > reach) continue;
        const float least = (std::min)({a.z, b.z, c.z}), most = (std::max)({a.z, b.z, c.z});
        if (most < 0.0f || least > longest) continue;
        const float det = (b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z);
        if (std::abs(det) < 1e-9f) continue;
        for (std::size_t i = 0; i < stations; ++i) {
            const float z = step * (static_cast<float>(i) + 0.5f);
            if (z < least || z > most) continue;
            const float wb = (-a.x * (c.z - a.z) - (c.x - a.x) * (z - a.z)) / det;
            const float wc = ((b.x - a.x) * (z - a.z) + a.x * (b.z - a.z)) / det;
            if (wb < 0.0f || wc < 0.0f || wb + wc > 1.0f) continue;
            const float y = a.y + wb * (b.y - a.y) + wc * (c.y - a.y);
            if (y >= nearest) above[i] = (std::min)(above[i], y);
        }
    }
    LensHood hood;
    std::size_t covered = 0;
    while (covered < stations && above[covered] < reach) ++covered;
    if (covered < 2) return hood;
    hood.radius = above[covered / 3]; // near its root, past the lens's rim
    hood.length = step * static_cast<float>(covered);
    return hood;
}

// A light's share of a whole lens, by sigcfg's Radius (0.4 .. 0.7 a lens;
// a route indicator's dots 0.048).
[[nodiscard]] inline float signal_lens_area(const float radius) noexcept {
    const float r = (std::max)(radius, 0.0f) / 0.4f;
    return (std::min)(r * r, 1.0f);
}

// A lens whose lamp is warming up or cooling down (signal_filament.hpp):
// `light` over a burning one's, linear, by a screen's colours.
inline void dim_signal_lens(SignalLens& lens, const glm::vec3& light) {
    if (light == glm::vec3{1.0f}) return;
    const glm::vec3 whole = glm::pow(glm::max(lens.colour, glm::vec3{0.0f}), glm::vec3{2.2f});
    const glm::vec3 left = whole * light;
    const float before = (std::max)({whole.r, whole.g, whole.b}), after = (std::max)({left.r, left.g, left.b});
    if (before <= 0.0f || after <= 0.0f) {
        lens.area = 0.0f;
        return;
    }
    lens.colour = glm::pow(left * (before / after), glm::vec3{1.0f / 2.2f});
    lens.area *= after / before;
}

// Adds a lens to those of its head (from `first` on): one that shines the
// same colour within 0.6 m of another joins it, so a route indicator's
// dots are one light.
inline void add_signal_lens(std::vector<SignalLens>& lenses, const std::size_t first, const SignalLens& lens) {
    for (std::size_t i = first; i < lenses.size(); ++i) {
        auto& other = lenses[i];
        if (glm::distance(other.colour, lens.colour) > 0.02f || glm::distance(other.at, lens.at) > 0.6f) continue;
        const float sum = other.area + lens.area;
        if (sum > 0.0f) other.at += (lens.at - other.at) * (lens.area / sum);
        other.area = (std::min)(sum, 1.0f);
        return;
    }
    lenses.push_back(lens);
}

// The same for the lenses whose hoods they light (signal_hood): each by
// itself, two yellow ones of a head too. None without a hood, none for a
// dot; one that a draw state names twice is there once.
inline void add_signal_hood(std::vector<SignalLens>& hoods, const std::size_t first, const SignalLens& lens, const float radius) {
    if (lens.hood_radius <= 0.0f || signal_lens_area(radius) < 0.5f) return;
    for (std::size_t i = first; i < hoods.size(); ++i) {
        if (glm::distance(hoods[i].at, lens.at) < 0.03f && glm::distance(hoods[i].colour, lens.colour) < 0.02f) return;
    }
    hoods.push_back(lens);
}

// How much of its light is left to see on the ground under a sky that gives it
// `light` (SceneEffectStats::light, some 0.004 by night). The night's sky
// gives a thousandth of a lux and the dawn's hundreds, a lens a lux at three
// metres: it is gone long before the sun is up. (By the day's fullness
// alone a blue lens still tinted the ballast violet half an hour before.)
[[nodiscard]] inline float signal_lamps_at_dawn(const float light) noexcept {
    constexpr float night = 0.0045f, over = 0.12f;
    return light >= over ? 0.0f : night / (std::max)(light, night) * (1.0f - (std::max)(light - night, 0.0f) / (over - night));
}

// How much of a hood's light is seen under a sky that gives the ground
// `light`: the eye gets used to it, by its square root rather than all the
// way (the picture's dusk is not as bright as its noon either). A hood lies
// some centimetres from its lens and gets a thousand lux of it: at dusk it is
// seen still, in the sun hardly.
[[nodiscard]] inline float signal_hoods_by_day(const float light) noexcept {
    constexpr float night = 0.0045f;
    return std::sqrt(night / (std::max)(light, night));
}

// From the world into the space of a light that shines the way a lens does,
// `ahead` m before its glass.
[[nodiscard]] inline glm::mat4 signal_lens_space(const SignalLens& lens, const float ahead) {
    const glm::vec3 z = lens.facing;
    glm::vec3 x = glm::cross(lens.up, z);
    x = glm::length(x) > 1e-4f ? glm::normalize(x) : glm::vec3{1.0f, 0.0f, 0.0f};
    return glm::inverse(glm::mat4{glm::vec4{x, 0.0f}, glm::vec4{glm::cross(z, x), 0.0f}, glm::vec4{z, 0.0f}, glm::vec4{lens.at + z * ahead, 1.0f}});
}

// Its colour, linear, the greatest channel 1; black: none (0).
[[nodiscard]] inline glm::vec3 signal_lens_colour(const SignalLens& lens) {
    const glm::vec3 colour = glm::pow(glm::max(lens.colour, glm::vec3{0.0f}), glm::vec3{2.2f});
    const float top = (std::max)({colour.r, colour.g, colour.b});
    return top <= 1e-4f ? glm::vec3{0.0f} : colour / top;
}

// 1 up to `from` m, softly to 0 at `to`.
[[nodiscard]] inline float signal_fade(const float distance, const float from, const float to) noexcept {
    const float t = std::clamp((to - distance) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// The light sources of a lens seen from `eye`, the beam and the spill; one
// with no light (photometric.w 0) where it is too far or too weak to light
// anything. `strength`: a factor (the day's).
[[nodiscard]] inline std::array<ModelExtraLight, 2> signal_lamps(const SignalLens& lens, const glm::vec3& eye, const float strength = 1.0f) {
    std::array<ModelExtraLight, 2> lights;
    const float distance = glm::distance(lens.at, eye);
    glm::vec3 colour = signal_lens_colour(lens);
    if (colour == glm::vec3{0.0f}) return lights;
    colour = glm::mix(colour, glm::vec3{1.0f}, signal_lamp_white);
    const glm::mat4 to_light = signal_lens_space(lens, 0.0f);
    const auto make = [&](ModelExtraLight& light, const float candela, const float tangent, const float share, const float least) {
        const float units = candela * share / (std::max)(lux_per_unit(), 1e-3f); // at 1 m
        if (units < 0.01f) return;
        light.photometric = glm::vec4{colour * units, 1.0f};
        light.diffuse = glm::vec4{lens.colour, 1.0f};
        light.kind = 4.0f + 64.0f; // a cone; it takes no shadow map from the lamps
        light.shadow_priority = 0;
        light.signal = true;
        light.spot_exponent = 128.0f; // soft from its axis on
        light.size = glm::vec4{tangent, tangent, std::clamp(std::sqrt(units / least), 2.0f, signal_lamp_reach), 0.0f};
        light.to_light = to_light;
        light.direction = lens.facing;
    };
    const float share = lens.area * strength;
    make(lights[0], signal_beam_candela, signal_beam_tangent, share * signal_fade(distance, signal_lamp_fade_from, signal_lamp_far), signal_lamp_least);
    make(lights[1], signal_spill_candela, signal_spill_tangent, share * signal_fade(distance, 0.5f * signal_spill_far, signal_spill_far), signal_lamp_least);
    return lights;
}

// The light in a lens's hood seen from `eye`; none (photometric.w 0) without
// a hood, too far off or too weak. `strength`: a factor (signal_hoods_by_day).
[[nodiscard]] inline ModelExtraLight signal_hood(const SignalLens& lens, const glm::vec3& eye, const float strength = 1.0f) {
    ModelExtraLight light;
    const float glow = signal_hood_light * lens.area * strength * signal_fade(glm::distance(lens.at, eye), signal_hood_fade_from, signal_hood_far);
    const glm::vec3 colour = signal_lens_colour(lens);
    const float r = lens.hood_radius;
    if (r <= 0.0f || glow < 1e-3f || colour == glm::vec3{0.0f}) return light;
    light.photometric = glm::vec4{colour * (glow * r * r), 1.0f}; // `glow` a radius away
    light.diffuse = glm::vec4{lens.colour, 1.0f};
    light.kind = 2.0f + 64.0f + 128.0f; // a ball; no shadow map; the day is in its strength
    light.shadow_priority = 0;
    light.signal = true;
    light.in_air = false;
    light.spot_exponent = 24.0f; // softly out through the hood's wall
    light.size = glm::vec4{1.12f * r, 1.12f * r, 3.0f * r, 0.0f};
    light.to_light = signal_lens_space(lens, 0.5f * r);
    light.direction = lens.facing;
    return light;
}

} // namespace openrts::renderer
