#pragma once

// glTF 2.0 (.gltf with its .bin and images, or .glb) as openRTS's own model
// (docs/editor.md 3.1; cgltf reads it). What it takes:
//  - the nodes' hierarchy with their names (WHEELS1, PANTOGRAPH ... as MSTS
//    names them: a car in glTF works with the same logic) and matrices;
//  - the meshes' triangles: positions, normals, uv0, COLOR_0 (uv1, skins and
//    morph targets are left out, with a warning);
//  - distance levels by the nodes' names: whatever hangs under a node named
//    `<name>_LOD<n>` is level n (the import settings' distances, else 100 m
//    times 4 to the n, the last level never cut off);
//  - the materials: metallic-roughness as the model's own PBR layer
//    (Model::material_patches: base colour, ORM, normal, emission, alpha
//    mode and cut-off), the base colour texture as the drawn one; a
//    double-sided material's triangles drawn from behind too;
//  - the animations' translation and rotation channels (scale is left out)
//    as node animations at 30 frames a second.
// glTF's axes are right-handed (+Y up, +Z to the viewer); MSTS's are
// left-handed: Z is mirrored and the triangles' winding reversed.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/model.hpp>

namespace openrts::assets {

inline constexpr std::uint32_t gltf_importer_version = 3; // 3: TEXCOORD_1, maps' uv sets

struct GltfImportOptions {
    float scale = 1.0f;
    bool mirror_z = true;              // glTF's right-handed axes to MSTS's
    std::vector<float> lod_distances;  // the levels' distances, m (nearest first)
};

// An image the file carries itself (a .glb's, a data URI's): the build
// writes it beside the model as `name` (Model::images names it so).
struct GltfImage {
    std::string name;
    std::string bytes;
    std::string extension; // ".png", ".jpg"
};

struct GltfImport {
    Model model;
    std::vector<GltfImage> embedded;
    std::vector<std::string> warnings;
};

// Reads a file the glTF names (a .bin, an image) by its URI, relative to
// the model's folder; nullopt when it is not there.
using GltfFileReader = std::function<std::optional<std::string>(std::string_view uri)>;

// `name`: the model's file name (its embedded images are named after it).
[[nodiscard]] GltfImport import_gltf(std::string_view bytes, std::string_view name, const GltfFileReader& read,
                                     const GltfImportOptions& options = {});

} // namespace openrts::assets
