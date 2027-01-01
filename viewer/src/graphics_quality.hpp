// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The graphics as short rows of a few levels each (the game's Esc menu): a
// row's level read from the settings, and a level written back. A level is a
// preset's values (graphics_settings.cpp, apply_graphics_preset), so a preset
// chosen shows its levels and a level chosen gives the same settings as the
// preset that has it; what a row does not show stays as it is.

#include "graphics_settings.hpp"

namespace openrts::viewer {

enum class QualityRow { renderer, textures, shadows, shaders, occlusion, lamps, effects, draw_distance, grass, people, mirrors, rays };
inline constexpr int quality_row_count = 12;

// English keys for tr(): the row's name, a level's name and a sentence on
// what the level does.
[[nodiscard]] const char* quality_row_label(QualityRow row) noexcept;
[[nodiscard]] int quality_level_count(QualityRow row) noexcept;
[[nodiscard]] const char* quality_level_name(QualityRow row, int level) noexcept;
[[nodiscard]] const char* quality_level_about(QualityRow row, int level) noexcept;
// The row works with openRTS's renderer only (RTS's draws none of it).
[[nodiscard]] bool quality_row_new_renderer(QualityRow row) noexcept;

// The level the settings are at (the nearest one when changed by hand).
[[nodiscard]] int quality_level(const GraphicsSettings& settings, QualityRow row) noexcept;
// The level's values written into the settings (`level` clamped).
void set_quality_level(GraphicsSettings& settings, QualityRow row, int level);

} // namespace openrts::viewer
