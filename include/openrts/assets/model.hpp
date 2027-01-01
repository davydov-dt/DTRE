// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own model (docs/editor.md, stage 2.2): one form in memory for a
// model whatever it came from. The importers make it (an MSTS .s with its
// .sd: assets/msts_shape_import.hpp; the procedural track, transfer and
// forest models; glTF later), the renderer draws only it, and a built or
// cached one is kept in an .orc container (assets/container.hpp).
//
// It carries everything the renderer took from a .s, losing nothing: the
// importer's test (tests/asset_model_test.cpp) checks it field by field
// against the shape it came from.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/anim/clip.hpp>
#include <openrts/anim/skeleton.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/shape_override.hpp>

namespace openrts::assets {

// A vertex: position, uv0, normal, the diffuse and emissive colours
// (0xAARRGGBB), the second UV set (uv2; the first's where it has none).
using Vertex = formats::ShapeMeshVertex;
// A node's 3×4 matrix (three basis rows, then the translation; MSTS row
// vectors) and its name.
using NodeMatrix = formats::ShapeMatrix;
// Rigid node animation: keys of a node's rotation and translation by frame.
using Animation = formats::ShapeAnimation;
// A WHEELS* node's wheel (formats::shape_wheels).
using Wheel = formats::ShapeWheel;

struct TextureSlot {
    std::uint32_t image{};  // in Model::images
    std::string filter;     // the filter's name as written (e.g. "MipLinear")
    float mip_bias{};
};

// What a draw is drawn with: an MSTS primitive state with its vertex state
// and texture states folded in, one per primitive state of the shape (so
// their numbers stay the materials'; `.openrts` and the material files
// address them by it).
struct Material {
    std::string name;   // the prim_state's label
    std::string shader; // its shader's name as written (TexDiff, BlendATexDiff ...)
    std::uint32_t flags{};
    float z_bias{};
    std::uint32_t alpha_test{};
    std::uint32_t z_buffer = 1;
    // Its texture states from the first: `texture_count` of them as the shape
    // declares, but at least the first when there is one (RTS takes the
    // filter and mip bias from it even when it declares none). Drawn: the
    // first, when texture_count > 0.
    std::vector<TextureSlot> textures;
    std::uint32_t texture_count{};
    [[nodiscard]] const TextureSlot* drawn_texture() const noexcept {
        return texture_count > 0 && !textures.empty() ? &textures.front() : nullptr;
    }
    // Its vertex state; `vertex_state` false: the shape gave it none (or one
    // out of range), the rest are their defaults.
    bool vertex_state = false;
    std::int32_t node = -1; // the vertex state's matrix
    // MSTS light material: -5 normal, -6/-7 shiny, -8 full bright, -9
    // circumference, -11 half bright, -12 dark shade, -1 vertex colour.
    std::int32_t light_material = -5;
    std::uint32_t light_config{};
    std::uint32_t vertex_flags{};
};

// The bones a vertex is tied to and its share of each (255 is all of it;
// they make 255 together). All shares 0: it is tied to none.
struct Influence {
    std::array<std::uint8_t, 4> bones{}; // of the rig's
    std::array<std::uint8_t, 4> shares{};
    [[nodiscard]] bool tied() const noexcept { return shares[0] != 0; } // the greatest first
};

struct Draw {
    std::uint32_t first_index{};
    std::uint32_t index_count{};
    std::uint32_t material{}; // in Model::materials
    std::int32_t node = -1;   // the node whose matrix places it
    std::uint8_t level{};     // distance level (Model::level_distances)
};

// The .sd's data (ESD_*), and the .openrts override's over it.
struct ModelDescription {
    std::uint32_t alternative_texture{}; // ESD_Alternative_Texture bits
    std::vector<formats::ShapeLight> lights;
    std::optional<formats::PickupDescription> pickup;
    // ESD_Dyntrack: a dynamic track template's piece length and the step it
    // is cut at to bend, m (0: not given).
    float dyntrack_length{};
    float dyntrack_subdivision{};
};

// Where the model came from, for the cache and the hot reload.
struct ModelOrigin {
    std::string importer;            // "msts_shape", "dyntrack" ...
    std::uint32_t importer_version{};
    std::string source;              // the source's path (VFS key)
    std::array<std::uint64_t, 2> key{}; // xxh3-128 of the source and what it depends on
    std::vector<std::string> dependencies;
};

struct Model {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<NodeMatrix> nodes;     // every node's local matrix and name
    std::vector<std::int32_t> parents; // each node's parent, -1 a root
    std::vector<Material> materials;
    std::vector<std::string> images;   // the image names as the file writes them ('/' for '\')
    std::vector<Draw> draws;           // every distance level's
    // Each distance level's selection distance (m), nearest first; empty for
    // a model with one level. `parents` are the first level's.
    std::vector<float> level_distances;
    std::vector<Animation> animations;
    std::vector<Wheel> wheels;         // by node (formats::shape_wheels); empty without WHEELS*
    std::array<float, 3> bounds_low{}, bounds_high{}; // of the vertices (model space)
    // MikkTSpace tangents (xyz, the bitangent's sign) by vertex, for the
    // materials with a normal map; empty without one.
    std::vector<std::array<float, 4>> tangents;
    // Some vertex has a second UV set of its own (Vertex::uv2: a shape's
    // `vertex_uvs ( 2 ... )`, a glTF's TEXCOORD_1), for material maps with
    // `uv: 1`.
    bool second_uv = false;
    ModelDescription description;
    // The model's own PBR materials by material (a glTF's metallic-roughness;
    // empty for an MSTS shape): the lowest layer over RTS's, under the
    // texture's and the shape's material files. A map's `from` empty: the
    // model's own file names it (its folder resolves the path).
    std::vector<formats::MaterialPatch> material_patches;
    // A model with bones (docs/animation.md): its skeleton, bones and clips,
    // and each vertex's bones (as `vertices`). The tied vertices are where
    // the bones took hold of them: a rig's bones, posed, place them in the
    // model's space; the draws of them have no node. Null, empty: it has none.
    std::shared_ptr<const anim::Rig> rig;
    std::vector<Influence> influences;
    ModelOrigin origin;
    std::string error;

    // Read well (it may still have nothing to draw, as a shape may).
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// The image file name material `index` draws (lower case, no folder), empty
// without one (formats::primitive_image).
[[nodiscard]] std::string material_image(const Model& model, std::uint32_t index);

// Whether a draw's vertices are held by bones.
[[nodiscard]] bool held_by_bones(const Model& model, const Draw& draw) noexcept;
// The model as it stands at rest, its bones and clips gone: for a picture
// of it, or whoever knows no bones. One without bones comes back as it is.
[[nodiscard]] Model without_bones(Model model);
// Where it may reach: its bounds, widened by its clips' poses.
struct Reach {
    std::array<float, 3> low{}, high{};
};
[[nodiscard]] Reach reach_of(const Model& model);

// Applies an `.openrts` override's light materials (formats::ShapeOverride):
// a material whose image still matches takes the new light material.
// Returns each material's light material before (-5 without a vertex state).
std::vector<std::int32_t> apply_override(Model& model, const formats::ShapeOverride& data);

// The materials' signatures, for the material files' selectors (formats::primitive_signatures).
[[nodiscard]] std::vector<formats::PrimitiveSignature> material_signatures(const Model& model);

// Node animation (formats/shape_animation.hpp, the same rules).
[[nodiscard]] std::vector<NodeMatrix> animate_nodes(const Model& model, std::size_t animation, float frame);
[[nodiscard]] NodeMatrix animate_node(const Model& model, std::size_t animation, std::size_t node, float frame);
[[nodiscard]] float first_key_frame(const Model& model, std::size_t animation, std::size_t node);
[[nodiscard]] float last_key_frame(const Model& model, std::size_t animation, std::size_t node);

} // namespace openrts::assets
