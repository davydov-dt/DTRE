// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// glTF 2.0 (.gltf with its .bin and images, or .glb) as openRTS's own model
// (docs/editor.md 3.1; cgltf reads it). What it takes:
//  - the nodes' hierarchy with their names (WHEELS1, PANTOGRAPH ... as MSTS
//    names them: a car in glTF works with the same logic) and matrices; a
//    stretch or a mirroring goes from a matrix into the vertices, and a
//    WHEELS* node stands along the model's axes, so it turns about its axle;
//  - the meshes' triangles (lists, strips, fans): positions, normals, two
//    uv sets, COLOR_0; a skinned mesh as it stands in its bones; morph
//    targets are left out, with a warning;
//  - distance levels by the nodes' names: whatever hangs under a node named
//    `<name>_LOD<n>` is level n (the import settings' distances, else 100 m
//    times 4 to the n, the last level never cut off);
//  - the materials: metallic-roughness as the model's own PBR layer
//    (Model::material_patches: base colour, ORM, normal, emission, alpha
//    mode and cut-off), the base colour texture as the drawn one; a
//    double-sided material's triangles drawn from behind too; two ways of
//    laying the textures at most (a uv set with its KHR_texture_transform);
//    glass seen through by its transmission is blended;
//  - the animations' translation and rotation channels, every kind of keys
//    (a scale that changes is left out) as node animations at 30 frames a
//    second.
// glTF's axes are right-handed (+Y up, +Z to the viewer); MSTS's are
// left-handed: Z is mirrored and the triangles' winding reversed.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/model_import.hpp>

namespace openrts::assets {

// 3: TEXCOORD_1, maps' uv sets. 4: scaled and mirrored nodes, textures
// shifted and turned, names in other letters, every node's animation in one.
inline constexpr std::uint32_t gltf_importer_version = 5;

using GltfImportOptions = ModelImportOptions;
using GltfImage = ImportedImage;
using GltfImport = ModelImport;
using GltfFileReader = ModelFileReader;

[[nodiscard]] GltfImport import_gltf(std::string_view bytes, std::string_view name, const GltfFileReader& read,
                                     const GltfImportOptions& options = {});

// The files a .gltf names, its buffers' and images' (not those it carries),
// from its folder (model_file_name); `refused`: what names no file from
// there, a disk's path or another machine's, as it is written. None of a
// file that is no glTF.
struct GltfFiles {
    std::vector<std::string> files, refused;
};
[[nodiscard]] GltfFiles gltf_files(std::string_view bytes);

} // namespace openrts::assets
