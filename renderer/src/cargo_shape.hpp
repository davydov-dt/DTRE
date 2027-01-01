// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Builds the cargo pile and stream models (openrts/renderer/cargo_shape.hpp).
// Internal to openrts_renderer.

#include <optional>
#include <string>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/shape_binary.hpp>

namespace openrts::renderer {

struct CargoShape {
    formats::ShapeModel model;
    std::optional<core::VirtualPath> texture; // its texture file
    std::string error;
};

[[nodiscard]] CargoShape build_cargo_shape(const core::VirtualPath& path);
// An open store's heap (`.storeheap`), by its transfer and the terrain.
[[nodiscard]] CargoShape build_store_heap(const core::Vfs& vfs, const core::VirtualPath& path);

} // namespace openrts::renderer
