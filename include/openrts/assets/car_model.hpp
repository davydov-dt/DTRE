// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where a model a car's file names lies: one search for the game, the
// editor's pictures of a car and its tree of parts (docs/car-editor.md).

#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>

#include <string_view>

namespace openrts::assets {

// A FreightAnim's or a consist's object: beside the car (TRAINS/TRAINSET/
// <folder>), among TRAINS/OBJECTS, in GLOBAL/SHAPES. Empty: nowhere.
[[nodiscard]] core::VirtualPath freight_model_path(const core::Vfs& vfs, std::string_view folder, std::string_view name);
// The model of a car's point (formats::CarAttach): the same places, then as
// a route's objects name theirs (a shape of `route`'s SHAPES; a project's
// model by its path from the route's folder: "Models/aerial.glb"), then as
// a path in the game's files.
[[nodiscard]] core::VirtualPath car_model_path(const core::Vfs& vfs, std::string_view folder, std::string_view name, const core::VirtualPath& route);

} // namespace openrts::assets
