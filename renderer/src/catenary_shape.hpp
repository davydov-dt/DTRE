// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The contact line of openRTS's own (track/catenary.hpp) as a model: the
// bars of a formats::CatenaryShape (wires, droppers, brackets, masts) drawn
// out as tubes, with its distance levels: near, everything; farther, no
// droppers, fewer sides; far, the masts alone. Its textures are made here,
// no file is read. The wires, thinner than a pixel a few tens of metres
// off, are the "thin wires" of both shading paths (renderer/thin_wires.hpp;
// ModelRenderer draws this model's so in the RTS path too). Internal to
// openrts_renderer.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/shape_binary.hpp>

namespace openrts::renderer {

// ModelOrigin::importer of such a model.
inline constexpr const char* catenary_importer = "catenary";

// The path it is loaded by, as if it were a shape:
// `<world file stem>.<UiD>.catenary` next to the world file.
[[nodiscard]] std::optional<core::VirtualPath> catenary_shape_path(const core::VirtualPath& world_file, std::uint32_t uid);

// The contact line `path` names (from its world file).
struct CatenaryObject {
    std::shared_ptr<const formats::CatenaryShape> shape;
    core::VirtualPath world_file;
    std::string error;
};
[[nodiscard]] CatenaryObject find_catenary(const core::Vfs& vfs, const core::VirtualPath& path);

// Its materials, in the model's order: the metal ones (wires and tubes, one
// texture of a strip each), the insulators, the concrete.
enum class CatenaryMaterial : std::uint8_t { metal, insulator, concrete };
struct CatenaryModel {
    formats::ShapeModel model;
    std::array<formats::AceRgbaImage, 2> images; // the strips; the concrete
    std::string error;
};
[[nodiscard]] CatenaryModel build_catenary_model(const formats::CatenaryShape& shape);

} // namespace openrts::renderer
