// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Builds the stand-in box of a car not here (openrts/renderer/car_box_shape.hpp).
// Internal to openrts_renderer.

#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/shape_binary.hpp>

#include <string>

namespace openrts::renderer {

struct CarBoxShape {
    formats::ShapeModel model;
    formats::AceRgbaImage image; // its texture, made here
    std::string error;
};

[[nodiscard]] CarBoxShape build_car_box_shape(const core::VirtualPath& path);

} // namespace openrts::renderer
