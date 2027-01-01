// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/block_model.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>

#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/core/hash.hpp>

namespace openrts::assets {

namespace {

[[nodiscard]] BlockPart& part_of(std::vector<BlockPart>& parts, const std::string& material) {
    for (auto& part : parts)
        if (part.material == material) return part;
    parts.push_back({.material = material, .vertices = {}, .indices = {}});
    return parts.back();
}

// A block's content as one number: what its triangles are made of.
[[nodiscard]] core::Hash128 key_of(const scene::BlockShape& block) {
    std::string bytes;
    bytes.reserve((block.faces.size() + block.rounds.size()) * 160 + 24);
    const auto put = [&](const auto value) {
        char raw[sizeof value];
        std::memcpy(raw, &value, sizeof value);
        bytes.append(raw, sizeof value);
    };
    const auto put_look = [&](const scene::BlockLook& look) {
        put(static_cast<std::uint32_t>(look.material.path.size()));
        bytes += look.material.path;
        for (const double v : {look.step.x, look.step.y, look.shift.x, look.shift.y, look.turn}) put(v);
    };
    put(block_model_version);
    put(static_cast<std::uint32_t>(block.faces.size()));
    for (const auto& f : block.faces) {
        for (const double v : {f.normal.x, f.normal.y, f.normal.z, f.distance}) put(v);
        put_look(f);
    }
    for (const auto& r : block.rounds) {
        for (int k = 0; k < 3; ++k) put(r.centre[k]);
        for (int k = 0; k < 3; ++k) put(r.radius[k]);
        put(r.sides);
        put(r.smooth);
        put_look(r);
    }
    for (int k = 0; k < 3; ++k) put(block.anchor[k]);
    return core::hash128(bytes);
}

// The blocks' shapes while something draws them.
struct Kept {
    std::mutex mutex;
    std::map<core::Hash128, std::weak_ptr<const formats::StructureShape>> shapes;
    std::size_t sweep_at = 256;
};
Kept& kept() {
    static Kept k;
    return k;
}

} // namespace

void add_block(std::vector<BlockPart>& parts, const scene::BlockShape& block, const scene::BlockGeometry& geometry, const glm::dmat4& at,
               const std::span<const char> hidden) {
    const glm::dmat3 turn(at);
    const double sign = glm::determinant(turn);
    if (!(std::abs(sign) > 1e-18)) return;
    const auto normals = glm::transpose(glm::inverse(turn));
    for (std::size_t i = 0; i < geometry.faces.size(); ++i) {
        if (i < hidden.size() && hidden[i]) continue;
        const auto& face = geometry.faces[i];
        auto& part = part_of(parts, scene::face_look(block, face.face)->material.path);
        const auto first = static_cast<std::uint32_t>(part.vertices.size());
        for (const auto corner : face.corners) {
            const auto& p = geometry.points[corner];
            const auto place = glm::dvec3(at * glm::dvec4(p, 1.0));
            const auto normal = glm::normalize(normals * scene::block_normal(block, face, p));
            const auto uv = scene::block_uv(block, face, p);
            Vertex v{};
            for (int k = 0; k < 3; ++k) {
                v.position[k] = static_cast<float>(place[k]);
                v.normal[k] = static_cast<float>(normal[k]);
            }
            v.uv[0] = static_cast<float>(uv.x);
            v.uv[1] = static_cast<float>(uv.y);
            v.colour1 = 0xFFFFFFFFu;
            v.colour2 = 0xFF000000u;
            part.vertices.push_back(v);
        }
        for (std::uint32_t k = 1; k + 1 < face.corners.size(); ++k) {
            part.indices.push_back(first);
            part.indices.push_back(first + (sign > 0.0 ? k : k + 1));
            part.indices.push_back(first + (sign > 0.0 ? k + 1 : k));
        }
    }
}

std::shared_ptr<const formats::StructureShape> block_shape(const scene::BlockShape& block) {
    const auto key = key_of(block);
    auto& k = kept();
    {
        const std::lock_guard lock(k.mutex);
        if (const auto it = k.shapes.find(key); it != k.shapes.end())
            if (auto shape = it->second.lock()) return shape;
    }
    const auto geometry = scene::block_geometry(block);
    if (!geometry.ok()) return nullptr;
    std::vector<BlockPart> parts;
    add_block(parts, block, geometry, glm::dmat4(1.0));
    auto shape = std::make_shared<formats::StructureShape>();
    shape->block = true;
    shape->hash = key[0] ? key[0] : 1;
    for (const auto& part : parts) {
        const auto base = static_cast<std::uint32_t>(shape->vertices.size());
        const auto first = static_cast<std::uint32_t>(shape->indices.size());
        for (const auto& v : part.vertices)
            shape->vertices.push_back({.position = {v.position[0], v.position[1], v.position[2]},
                                       .normal = {v.normal[0], v.normal[1], v.normal[2]},
                                       .uv = {v.uv[0], v.uv[1]},
                                       .across = {}});
        for (const auto i : part.indices) shape->indices.push_back(base + i);
        shape->materials.push_back({.file = part.material, .metres = 1.0f});
        shape->parts.push_back({.stuff = {},
                                .level = 0,
                                .material = static_cast<std::uint8_t>(shape->materials.size()),
                                .first = first,
                                .count = static_cast<std::uint32_t>(part.indices.size())});
    }
    const std::lock_guard lock(k.mutex);
    if (k.shapes.size() >= k.sweep_at) {
        std::erase_if(k.shapes, [](const auto& entry) { return entry.second.expired(); });
        k.sweep_at = (std::max)(std::size_t{256}, k.shapes.size() * 2);
    }
    auto& there = k.shapes[key];
    if (auto shared = there.lock()) return shared; // another thread's
    there = shape;
    return shape;
}

Model block_model(std::vector<BlockPart> parts, const std::string& plain_image,
                  const std::function<std::optional<formats::MaterialPatch>(const std::string& material)>& look) {
    // A shape of one node, a primitive state a material, as the editor's
    // (renderer/structure_shape.cpp).
    formats::ShapeModel shape;
    formats::ShapeMatrix identity;
    identity.values[0] = identity.values[4] = identity.values[8] = 1.0f;
    identity.name = "BLOCKS";
    shape.matrices.push_back(identity);
    shape.hierarchy.push_back(-1);
    shape.filter_names.emplace_back("MipLinear");
    shape.shader_names.emplace_back("TexDiff");
    shape.vertex_states.push_back({.flags = 0, .matrix_index = 0, .light_material_index = -5});
    shape.images.emplace_back(plain_image);
    shape.textures.push_back({.image_index = 0, .filter_mode_index = 0, .mipmap_lod_bias = 0.0f});
    std::vector<formats::MaterialPatch> patches;
    for (auto& part : parts) {
        if (part.indices.empty()) continue;
        const auto base = static_cast<std::uint32_t>(shape.vertices.size());
        const auto first = static_cast<std::uint32_t>(shape.indices.size());
        shape.vertices.insert(shape.vertices.end(), part.vertices.begin(), part.vertices.end());
        for (const auto i : part.indices) shape.indices.push_back(base + i);
        const auto state = static_cast<std::uint32_t>(shape.primitive_states.size());
        shape.primitive_states.push_back({.flags = 0, .texture_index = 0, .texture_count = 1, .shader_index = 0, .vertex_state_index = 0, .alpha_test_mode = 0, .z_buffer_mode = 1});
        auto own = !part.material.empty() && look ? look(part.material) : std::nullopt;
        patches.push_back(own ? std::move(*own) : plain_block_material());
        shape.draws.push_back({.first_index = first, .index_count = static_cast<std::uint32_t>(part.indices.size()), .primitive_state_index = state, .matrix_index = 0, .level = 0});
    }
    auto model = import_msts_shape(shape);
    for (std::size_t i = 0; i < model.materials.size() && i < patches.size(); ++i) draw_by_alpha(model.materials[i], patches[i]);
    model.material_patches = std::move(patches);
    model.origin.importer = "blocks";
    model.origin.importer_version = block_model_version;
    return model;
}

void draw_by_alpha(Material& material, const formats::MaterialPatch& patch) {
    if (patch.alpha_mode == formats::AlphaMode::blend) material.shader = "BlendATexDiff";
    if (patch.alpha_mode == formats::AlphaMode::mask) material.alpha_test = 1;
}

const std::shared_ptr<const formats::AceRgbaImage>& plain_block_picture() {
    static const auto picture = [] {
        constexpr std::uint32_t side = 256;
        auto image = std::make_shared<formats::AceRgbaImage>();
        image->width = image->height = side;
        image->pixels.reserve(std::size_t{side} * side * 4);
        const auto line = [](const std::uint32_t at, const std::uint32_t every, const std::uint32_t wide) { return at % every < wide || at % every >= every - wide; };
        for (std::uint32_t y = 0; y < side; ++y)
            for (std::uint32_t x = 0; x < side; ++x) {
                int grey = (x / (side / 2) + y / (side / 2)) % 2 ? 176 : 184;
                if (line(x, side, 2) || line(y, side, 2)) grey = 128;
                else if (line(x, side / 2, 1) || line(y, side / 2, 1)) grey = 162;
                image->pixels.push_back(static_cast<std::uint8_t>(grey));
                image->pixels.push_back(static_cast<std::uint8_t>(grey));
                image->pixels.push_back(static_cast<std::uint8_t>(grey + 2));
                image->pixels.push_back(255);
            }
        return std::shared_ptr<const formats::AceRgbaImage>(std::move(image));
    }();
    return picture;
}

formats::MaterialPatch plain_block_material() {
    formats::MaterialPatch patch;
    patch.roughness = 0.9f;
    return patch;
}

} // namespace openrts::assets
