// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The lamps of a ZDS model, for its shape's ESD_LightSources. ZDS lights
// nothing at night but the train's lights: its lamps only glow by their
// night images (<name>_night beside the day one). openRTS lights the scene
// with a shape's lamps; a lamp goes where the night image glows on the
// model: its faces whose texels there are bright, gathered into lamps a few
// metres across (Kyiv-Poltava's Fonar_1B: one at 7.6 m on its arm;
// Foonar_4L: a row of four 25 m apart; ST_Light_tower: three floodlights
// at 25 m).

#include <string_view>
#include <vector>

#include <openrts/formats/png_file.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/zds_scenery.hpp>

namespace openrts::zds {

// A lamp's name or model by its name: fonar / Foonar (фонарь), light,
// lamp, prozhektor, svetilnik, machta (a floodlight mast). Only these get
// lamps: a building's lit windows glow too.
[[nodiscard]] bool lamp_like(std::string_view name);

// The lamps of `model` lit by `night` (RGBA, rows from the top; `v_from_bottom`
// as the day image's, zds_v_from_bottom), in the shape's (MSTS) axes; none
// when it glows in more than `most` places or over wider ones (not a lamp).
[[nodiscard]] std::vector<formats::ShapeLight> find_lamps(const formats::ZdsModel& model, const formats::PngImage& night, bool v_from_bottom,
                                                          std::size_t most = 16);

} // namespace openrts::zds
