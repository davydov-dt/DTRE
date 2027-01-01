// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A stand-in for a car whose files this computer does not have (a network
// game's train with stock missing here, testers 2026-12-05: the ДСП saw no
// train at all): a dark see-through box of the car's size, built in code
// like a cargo pile and loaded through load_model_asset by its extension.
//
// - `TRAINS/TRAINSET/openrts-car-box@<width>x<height>x<length>.carbox`: a box
//   width across (x), from 0.35 m above the rail to height (y), length less
//   the gap between cars along (z), black, dimming what is behind it by
//   about two thirds.

#include <string>

namespace openrts::renderer {

// The stand-in's path in the game's files (no file is there).
[[nodiscard]] std::string car_box_path(float width, float height, float length);

} // namespace openrts::renderer
