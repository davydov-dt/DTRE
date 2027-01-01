// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::formats {

struct ShapeImageTable {
    std::vector<std::filesystem::path> filenames;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// CPU representation used by the first shape-viewer milestone.
struct ShapeMeshVertex {
    float position[3]{};
    float uv[2]{};
    float normal[3]{};
    // Raw 0xAARRGGBB values from the vertex record: colour1 is the diffuse
    // (ambient) colour, colour2 the emissive colour used by vertex-colour lighting.
    std::uint32_t colour1{};
    std::uint32_t colour2{};
    // The second UV set (`vertex_uvs ( 2 <first> <second> )`; glTF's
    // TEXCOORD_1), read by material maps with `uv: 1` (pbr-materials.md);
    // the first set's again where the vertex has none.
    float uv2[2]{};
};

struct ShapeMesh {
    std::vector<ShapeMeshVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return error.empty() && !vertices.empty() && !indices.empty(); }
};

// Renderable contents of the nearest LOD.  The parser deliberately retains
// the source state indices: a viewer can apply the original transform and
// texture selection to every primitive list without guessing a material.
struct ShapeMatrix {
    // MSTS affine matrix storage: three basis rows followed by translation.
    float values[12]{};
    std::string name; // node name, e.g. POINT_LEFT, WHEELS1
};

// Rigid node animation (not skinning): keys replace the rotation and/or the
// translation of one matrix. See docs/reverse/shape-animation.md.
struct ShapePositionKey {
    std::uint32_t frame{};
    float value[3]{};
};

struct ShapeRotationKey {
    std::uint32_t frame{};
    float value[4]{}; // quaternion x y z w as stored
};

struct ShapeAnimationNode {
    std::string name;
    std::int32_t matrix_index{-1}; // matrix with the same name (case-insensitive); -1 if none
    std::vector<ShapePositionKey> positions;
    std::vector<ShapeRotationKey> rotations;
};

struct ShapeAnimation {
    std::uint32_t frame_count{};
    std::uint32_t frame_rate{};
    std::vector<ShapeAnimationNode> nodes; // only nodes with keys
};

struct ShapeTextureState {
    std::uint32_t image_index{};
    // Index into ShapeModel::filter_names.
    std::uint32_t filter_mode_index{};
    float mipmap_lod_bias{};
};

struct ShapeVertexState {
    std::uint32_t flags{};
    std::int32_t matrix_index{};
    // MSTS light material: -5 normal, -6/-7 shiny, -8 full bright, -9 circumference,
    // -11 half bright, -12 dark shade, -1 vertex colour (emissive).
    std::int32_t light_material_index{-5};
    std::uint32_t light_config_index{};
};

struct ShapePrimitiveState {
    std::uint32_t flags{};
    std::uint32_t texture_index{};
    std::uint32_t texture_count{};
    std::uint32_t shader_index{};
    std::int32_t vertex_state_index{-1};
    float z_bias{};
    std::uint32_t alpha_test_mode{};
    std::uint32_t z_buffer_mode{1};
    std::string name; // the prim_state block's label (materials select by it)
};

struct ShapeDrawRange {
    std::uint32_t first_index{};
    std::uint32_t index_count{};
    std::uint32_t primitive_state_index{};
    std::int32_t matrix_index{-1};
    std::uint8_t level{}; // distance level (index into ShapeModel::level_distances)
};

struct ShapeModel {
    std::vector<ShapeMeshVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<ShapeMatrix> matrices;
    // Parent matrix for each local matrix in the selected distance level;
    // -1 denotes a root transform.
    std::vector<std::int32_t> hierarchy;
    std::vector<ShapeTextureState> textures;
    std::vector<std::string> shader_names;
    std::vector<std::string> filter_names;
    std::vector<ShapeVertexState> vertex_states;
    std::vector<ShapePrimitiveState> primitive_states;
    std::vector<std::filesystem::path> images;
    std::vector<ShapeDrawRange> draws; // every distance level's primitives
    // dlevel_selection of each distance level (m), nearest first; empty for
    // a single-level shape. The hierarchy is the first level's.
    std::vector<float> level_distances;
    std::vector<ShapeAnimation> animations;
    // Some vertex has a second UV set (ShapeMeshVertex::uv2).
    bool second_uv = false;
    std::string error;

    [[nodiscard]] bool ok() const noexcept {
        return error.empty() && !vertices.empty() && !indices.empty() && !draws.empty();
    }
};

// Reads only the canonical binary shape root's images table. `body` begins
// with JINX0s1b________ (the output of narrow shape inflation). Unknown root
// siblings are skipped using their validated bounded block lengths.
[[nodiscard]] ShapeImageTable extract_image_filenames_from_binary_shape(std::string_view body);

// Extracts the first directly renderable indexed triangle list when the shape
// uses the canonical MSTS binary layout.
[[nodiscard]] ShapeMesh extract_first_mesh_from_binary_shape(std::string_view body);

// Parses every subobject from the first distance level, retaining shape
// matrices and primitive state texture/vertex-state relationships.
[[nodiscard]] ShapeModel parse_binary_shape_model(std::string_view body);

// A WHEELS* node's wheel as drawn (the nearest level's geometry of that
// node). `axle` is the node's origin, `low` and `high` its geometry's lowest
// and highest point, all heights in the shape's space (through the node
// chain, MSTS row vectors). `tread` is the drawn wheel's radius where it
// meets the rail: in the node's own space, of the points near the vertical
// through the axle and near the horizontal (within 0.4 of their distance
// from the axle either side, so the corners of square planes with a
// wheel's picture do not count), by the distance from the car's centre
// line (1 cm bands, with points below the axle), the outermost band whose
// four sides' farthest points are on average 0.8 of the largest such mean
// or more: that mean (a circle drawn off the axle rolls about it). Not the
// largest: that is the flange, on the inside (the ВЛ10К's 0.708 m against
// its 0.657 m tread, the ЧМЭ3's 0.556 against 0.527); the ЭР9М's motor
// car's tread is 0.487 m (planes 0.523 m high). 0: none (planes only).
struct ShapeWheel {
    float axle{};
    float low = 1e9f, high = -1e9f;
    float tread{};
    [[nodiscard]] bool drawn() const noexcept { return low <= high; }
};

// Every node's (by matrix index; `axle` for every WHEELS* node, not drawn
// for other nodes or one with no geometry at the nearest level); empty when
// the shape has no WHEELS* node.
[[nodiscard]] std::vector<ShapeWheel> shape_wheels(const ShapeModel& model);

// Whether a WHEELS* node may stand on the rails: a wheel of a railway's size
// is drawn there (a tread of over 15 cm, or planes over 30 cm high), or
// nothing is (then it is taken for one). A passenger car's generator drive
// is a WHEELS* node too, a pulley of 10 cm hanging under the axles: the
// axles of `tsrPass_Pavlovsk-kupe1` stood 10 cm over the rails by it
// (testers 2026-12-27).
[[nodiscard]] bool rail_wheel(const ShapeWheel& wheel) noexcept;

// The radius a car is put on the rails with (its tread on the rail head):
// the file's WheelRadius (`given`) unless the drawn wheel's tread is off it
// by over `margin` either way, or WheelRadius is none: then the tread. A
// wheel drawn with planes only (no tread): half its height when WheelRadius
// is larger by over 5 cm (the rule before the tread). `drawn`: the drawn
// wheel's taken. The margin, 1.5 cm, is what the measure may be off by (a
// tread's cone: its outer edge against where it meets the rail); 4 cm on
// 2026-12-03 left the ЭР9М's trailers 3.4 cm in the rails under motor
// cars put on theirs, and 2.5 cm of air under the most common gondolas.
struct RailRadius {
    float radius{};
    bool drawn = false;
};
inline constexpr float rail_radius_margin = 0.015f;
[[nodiscard]] RailRadius rail_radius(const ShapeWheel& wheel, float given, float margin = rail_radius_margin) noexcept;

} // namespace openrts::formats
