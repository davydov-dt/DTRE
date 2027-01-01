// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own roads, platforms and fences (track/road.hpp) as a model: the
// mesh of a formats::StructureShape, a primitive for each stuff it is made
// of, with the surfaces worked out in structure_surfaces.hpp; no file is
// read but a material of the project's own. Internal to openrts_renderer.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/shape_binary.hpp>

namespace openrts::renderer {

// ModelOrigin::importer of such a model.
inline constexpr const char* structure_importer = "structure";

// The path it is loaded by, as if it were a shape:
// `<world file stem>.<UiD>.structure` next to the world file.
[[nodiscard]] std::optional<core::VirtualPath> structure_shape_path(const core::VirtualPath& world_file, std::uint32_t uid);

// The structure `path` names (from its world file).
struct StructureObject {
    std::shared_ptr<const formats::StructureShape> shape;
    core::VirtualPath world_file;
    std::string error;
};
[[nodiscard]] StructureObject find_structure(const core::Vfs& vfs, const core::VirtualPath& path);

struct StructureModel {
    formats::ShapeModel model;
    // By primitive state: its stuff and its own material (0: the stuff's).
    struct Primitive {
        formats::StructureStuff stuff{};
        std::uint8_t material = 0;
    };
    std::vector<Primitive> primitives;
    std::string error;
};
[[nodiscard]] StructureModel build_structure_model(const formats::StructureShape& shape);

} // namespace openrts::renderer
