// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The sky's air (renderer::Atmosphere, atmosphere.hpp) in the game's panel
// (Graphics, under openRTS's sky) and the start menu's Graphics page: a
// preset (as on the Earth, haze, smoke, after a volcano, mountain air, a
// raspberry sunset), the sliders under it (a preset fills them; moved, the
// preset shows "custom"), the visibility they give, and a word on what
// colours a sunset. Each label on a line of its own, wrapped.

#include <openrts/renderer/atmosphere.hpp>

namespace openrts::viewer {

// Draws the block (ImGui). True when `air` changed.
bool draw_atmosphere_settings(renderer::Atmosphere& air);

// Visibility near the ground (km): where the air leaves 2 % of a dark
// object's contrast (3.912 / its extinction at 550 nm).
[[nodiscard]] float atmosphere_visibility_km(const renderer::Atmosphere& air);

} // namespace openrts::viewer
