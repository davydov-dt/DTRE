// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Wet surfaces (openRTS's own, the new renderer; docs/experimental-effects.md,
// "Wet surfaces"): the rain wets what lies open to the sky within minutes, it
// dries for hours; the dew and the mist leave a little. One wetness for the
// whole scene, by the weather, the hour and the season alone, so every player
// of a network game has the same.
//
// How wet each pixel's place is comes from a pass before the scene's
// (effects/wet_mask.wgsl): dry under roofs and bridges and in tunnels (the
// still world seen from above, as the snow's shelters, snow_wind.hpp) and in
// the cab, drying in patches, with puddles where the ground's own picture has
// them: on what is built and in the hollows most, on a track's bed few
// (GroundMistMap); the drops' rings on them while it rains. The scene's shaders take the
// surface as wet as that (common/wet.wgsl).

#include <cstdint>
#include <vector>

#include <glm/common.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <openrts/renderer/mist.hpp>
#include <openrts/renderer/rain_left.hpp>

namespace openrts::renderer {

// The scene's wetness this frame.
struct SceneWet {
    float wet = 0.0f;
    float puddles = 0.0f;
    float falling = 0.0f; // the rain that falls now, 0..1: the drops' rings
    float time = 0.0f;    // s, the rings' clock (the game's)
    [[nodiscard]] bool any() const noexcept { return wet > 0.002f; }
    // How much the lamps' light is held back: a lamp in smooth water is far
    // brighter than the picture holds, its streak burnt white and glowing over
    // all round it. What a white wall sends back in a lamp's light comes out
    // at 0.8 of itself, ten times that at 1.35, a hundred times at 2.1. By how
    // wet it is: no jump as a rain begins.
    [[nodiscard]] float held() const noexcept { return 0.25f * wet; }
};
// By the weather and what its rain has left. None in winter or while it
// snows: the ground lies under snow. The night's damp and the dew give up to
// `dew_wet`, no puddles.
inline constexpr float dew_wet = 0.3f;
[[nodiscard]] SceneWet scene_wet(const AirWeather& weather, const RainLeft& left) noexcept;

// The shelters' map: texels a side, half its side (m), the least width of
// what it keeps (m: wires, masts, lamps and rails are no shelter).
inline constexpr std::uint32_t wet_cover_size = 1024;
inline constexpr float wet_cover_half = 128.0f;
inline constexpr float wet_cover_thin = 0.7f;
// How far round the eye its casters reach.
inline constexpr float wet_cover_range = wet_cover_half * 1.42f;

// The picture of where the puddles stand and what dries first: `size` x
// `size`, 0..255, wrapping on all sides, `wet_picture_side` metres of the
// route's ground.
inline constexpr double wet_picture_side = 24.0;
[[nodiscard]] std::vector<std::uint8_t> wet_picture(int size);
// Where the picture stands at the origin of a space at a point of the route
// (m), in turns of it: xy it at its own size, zw stretched `wet_picture_wide`
// times, so that it does not come back every 24 m.
inline constexpr double wet_picture_wide = 5.3;
[[nodiscard]] glm::vec4 wet_picture_place(double x, double z) noexcept;

} // namespace openrts::renderer
