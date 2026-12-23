#pragma once

// Auran/Trainz Indexed Mesh (.im, JIRF/IDXM): geometry chunks with their
// materials, in the mesh's own axes (Trainz model axes: +X south, +Y east,
// +Z up). Only what an openRTS model needs is read: triangles, position,
// first UV set, normals, and the material's colours and texture slots.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::trainz {

struct ImTextureSlot {
    std::uint32_t slot_type = 0;
    std::string source;
    float amount = 0.0f;
};

struct ImMaterial {
    std::string name;
    std::int32_t version = 0;
    bool two_sided = false;
    bool alpha_mask = false;
    float opacity = 1.0f;
    float ambient[3]{1.0f, 1.0f, 1.0f};
    float diffuse[3]{1.0f, 1.0f, 1.0f};
    float specular[3]{0.0f, 0.0f, 0.0f};
    float emissive[3]{0.0f, 0.0f, 0.0f};
    float shininess = 0.0f;
    std::vector<ImTextureSlot> textures;
};

struct ImChunk {
    std::int32_t index = 0;
    std::int32_t version = 0;
    std::int32_t lod = 0;
    ImMaterial material;
    std::int32_t primitive_flags = 4;
    std::vector<float> positions; // 3 per vertex
    std::vector<float> uvs;       // 2 per vertex
    std::vector<float> normals;   // 3 per vertex
    std::vector<std::uint32_t> indices;

    [[nodiscard]] std::size_t vertex_count() const noexcept { return positions.size() / 3; }
    [[nodiscard]] bool triangles() const noexcept { return (primitive_flags & 4) != 0; }
};

struct ImAttachment {
    std::string name;
    float matrix[9]{}; // 3x3 rotation, row-major, Trainz model axes
    float position[3]{}; // Trainz model axes
};

struct ImModel {
    std::int32_t info_version = 0;
    std::vector<ImChunk> chunks;
    std::vector<ImAttachment> attachments;
    std::vector<std::string> warnings;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty() && !chunks.empty(); }
};

[[nodiscard]] ImModel parse_im(std::string_view bytes);

} // namespace openrts::trainz
