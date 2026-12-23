#pragma once

// Trainz Indexed Mesh models as one glTF 2.0 document: each part is one
// .im and a LOD level (the level is in the node name, `<name>_LOD<n>`, as
// openRTS's glTF importer reads it). Axes: Trainz model (x south, y east,
// z up) written as glTF (y, z, x); openRTS imports with mirror_z, giving
// (east, up, north) = (y, z, -x).

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/trainz/im.hpp>

namespace openrts::trainz {

struct GltfImPart {
    const ImModel* model = nullptr;
    int lod = 0;
    std::string name; // optional node base name
    // Trainz model axes row-major 3x4: [r0 r1 r2 tx, r3 r4 r5 ty, r6 r7 r8 tz].
    std::array<float, 12> transform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
};

// `source` is the material texture slot's source string; returns the image
// URI relative to the glTF file, or empty when there is no texture.
using GltfTextureResolver = std::function<std::string(std::string_view source, std::uint32_t slot_type)>;

struct GltfWriteResult {
    std::string json;
    std::vector<std::string> used_textures; // URIs the resolver returned, in order
    std::string error;
};

[[nodiscard]] GltfWriteResult write_im_gltf(const std::vector<GltfImPart>& parts, const GltfTextureResolver& resolver);

} // namespace openrts::trainz
