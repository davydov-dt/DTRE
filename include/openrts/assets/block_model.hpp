// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Blocks (scene/block.hpp) as something drawn (docs/editor.md, "Figures"):
// one block as the editor shows it (a StructureShape on its placement, made
// again as the block changes), and the blocks that stand near one another as
// one model of the built map (project/block_models.hpp). Both are made of
// the same triangles, so the built map looks as the editor did.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/mat4x4.hpp>

#include <openrts/assets/model.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/scene/block.hpp>

namespace openrts::assets {

// Of what the triangles and the plain picture are: part of the built
// models' keys.
inline constexpr std::uint32_t block_model_version = 1;

// The triangles of one material ("": none, the plain picture).
struct BlockPart {
    std::string material; // its file in Content
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};
// A block's triangles put with the ones there, `at` its place among them;
// `hidden`: by block_geometry's faces, those not drawn (empty: all are).
void add_block(std::vector<BlockPart>& parts, const scene::BlockShape& block, const scene::BlockGeometry& geometry, const glm::dmat4& at,
               std::span<const char> hidden = {});

// The block as the editor draws it: the same one for the same block, kept
// while anything holds it. Null: nothing of it to draw.
[[nodiscard]] std::shared_ptr<const formats::StructureShape> block_shape(const scene::BlockShape& block);

// A model of the parts. `look`: a material's own patch, its maps named from
// the model's folder; none: the plain look.
[[nodiscard]] Model block_model(std::vector<BlockPart> parts, const std::string& plain_image,
                                const std::function<std::optional<formats::MaterialPatch>(const std::string& material)>& look);

// The parts as a glTF file (.glb) for the project's import: a face with no
// material has the plain picture in it; the others' materials are named by
// their files (block_material_name) for a <model>.glb.material.json5 to give
// them. `look`: a material's own patch: its colour, for other programs. "":
// nothing to draw.
[[nodiscard]] std::string block_model_glb(std::span<const BlockPart> parts, const std::string& name,
                                          const std::function<std::optional<formats::MaterialPatch>(const std::string& material)>& look);
[[nodiscard]] std::string block_material_name(std::string_view material);

// A material one sees through, or that is cut out by its picture, drawn so
// without the experimental path too (as an imported model's: model_builder.cpp).
void draw_by_alpha(Material& material, const formats::MaterialPatch& patch);

// A face with no material: light, with a line every metre and a fainter one
// every half, so its size is seen. One picture covers a metre.
[[nodiscard]] const std::shared_ptr<const formats::AceRgbaImage>& plain_block_picture();
[[nodiscard]] formats::MaterialPatch plain_block_material();

} // namespace openrts::assets
