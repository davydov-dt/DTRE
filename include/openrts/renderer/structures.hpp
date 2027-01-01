// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own roads, platforms and fences (formats::StructureShape) as the
// models the streamer names "<world file>.<UiD>.structure".

#include <cstdint>
#include <memory>
#include <optional>

#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/route_world.hpp>

namespace openrts::renderer {

// The mesh such a path names (null: another's path, or it is gone).
[[nodiscard]] std::shared_ptr<const formats::StructureShape> structure_of(const core::Vfs& vfs, const core::VirtualPath& path);
// The path of the one the world file's object `uid` is.
[[nodiscard]] std::optional<core::VirtualPath> structure_path(const core::VirtualPath& world_file, std::uint32_t uid);

} // namespace openrts::renderer
