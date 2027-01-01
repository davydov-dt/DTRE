// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <openrts/formats/ace_file.hpp>

#include <glm/vec3.hpp>

namespace openrts::renderer {

// The night's pictures laid over the day's (TextureVariant::night_over_day).
// MSTS makes a NIGHT picture from the day's: darkened, with the lit windows
// and lamps painted in, and RTS draws all of it unlit, the walls too. Here
// the surface keeps the day's picture, lit as the rest, and gives of the
// night's only what is brighter than the darkened day would be.
//
// A texel shines by the share (N - D * level * margin - floor) / N of its
// night colour: N and D the night's and the day's luminance in linear light,
// `level` how dark the night's picture has the walls. The shader has the
// same (model/experimental.wgsl, night_glow).
inline constexpr float night_glow_margin = 1.35f;
inline constexpr float night_glow_floor = 0.004f;
// Less than this nowhere: nothing shines (a floor's or a road's grain).
inline constexpr float night_glow_seen = 0.02f;

struct NightGlow {
    bool shines = false;   // some of it does, enough to be seen
    float level = 0.0f;    // the night's walls to the day's, linear (0..1)
    glm::vec3 mean{0.0f};  // what it gives on average, linear (the rays' light)
};

[[nodiscard]] NightGlow night_glow(const formats::AceRgbaImage& day, const formats::AceRgbaImage& night);

} // namespace openrts::renderer
