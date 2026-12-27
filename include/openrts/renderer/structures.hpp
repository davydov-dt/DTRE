#pragma once

// openRTS's own roads, platforms and fences (formats::StructureShape) as the
// models the streamer names "<world file>.<UiD>.structure".

#include <memory>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>

namespace openrts::renderer {

// The mesh such a path names (null: another's path, or it is gone).
[[nodiscard]] std::shared_ptr<const formats::StructureShape> structure_of(const core::Vfs& vfs, const core::VirtualPath& path);

} // namespace openrts::renderer
