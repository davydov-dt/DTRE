// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The surfaces of openRTS's own roads, platforms and fences
// (structure_shape.hpp): their pictures are worked out here, once a run,
// no file is read. Of each: the colour (both renderers'), and for the
// experimental one the relief as a normal map, the occlusion and roughness,
// the wear (a mask of the material's layers over the whole width and 64 m
// along: ruts, dust, patches, grass) and the snow. Repeated without seams.
// Internal to openrts_renderer.

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/model_assets.hpp>

namespace openrts::renderer {

// The metres one picture covers: along the vertices' uv.
[[nodiscard]] std::array<float, 2> surface_size(formats::StructureStuff stuff) noexcept;
// Its colour's picture, for the model's own texture; `snow`: as it lies
// under snow (the RTS path's winter). The name tells it in the caches.
struct SurfacePicture {
    std::string name;
    std::shared_ptr<const formats::AceRgbaImage> image;
};
[[nodiscard]] std::string surface_name(formats::StructureStuff stuff);
[[nodiscard]] SurfacePicture surface_colour(formats::StructureStuff stuff, bool snow);
// The material of a stuff: its numbers, its layers, its maps' names.
[[nodiscard]] formats::MaterialPatch surface_material(formats::StructureStuff stuff);

// A map such a material names (made here); null: a file's.
[[nodiscard]] bool made_map(const formats::MaterialMap& map) noexcept;
[[nodiscard]] std::shared_ptr<const formats::AceDecodeResult> make_surface_map(MaterialMapKind kind, const formats::Material& material);

} // namespace openrts::renderer
