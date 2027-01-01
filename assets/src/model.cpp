// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/model.hpp>

#include <cctype>

#include <openrts/formats/shape_animation.hpp>

namespace openrts::assets {

namespace {

// The file name of an image path, lower case (formats' shape_override.cpp).
std::string file_name_lower(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return name;
}

} // namespace

std::string material_image(const Model& model, const std::uint32_t index) {
    if (index >= model.materials.size()) return {};
    const auto& material = model.materials[index];
    const auto* texture = material.drawn_texture();
    if (!texture) return {};
    const auto image = texture->image;
    if (image >= model.images.size()) return {};
    return file_name_lower(model.images[image]);
}

std::vector<std::int32_t> apply_override(Model& model, const formats::ShapeOverride& data) {
    std::vector<std::int32_t> before(model.materials.size(), -5);
    for (std::size_t i = 0; i < model.materials.size(); ++i)
        if (model.materials[i].vertex_state) before[i] = model.materials[i].light_material;
    for (const auto& change : data.prim_states) {
        if (!change.light_material || change.index >= model.materials.size()) continue;
        if (!change.image.empty() && material_image(model, change.index) != change.image) continue;
        auto& material = model.materials[change.index];
        if (!material.vertex_state) continue;
        material.light_material = *change.light_material;
    }
    return before;
}

std::vector<formats::PrimitiveSignature> material_signatures(const Model& model) {
    std::vector<formats::PrimitiveSignature> result;
    result.reserve(model.materials.size());
    for (std::size_t i = 0; i < model.materials.size(); ++i) {
        const auto& material = model.materials[i];
        formats::PrimitiveSignature s{.index = static_cast<std::uint32_t>(i), .name = material.name,
                                      .image = material_image(model, static_cast<std::uint32_t>(i)), .shader = material.shader};
        if (material.vertex_state) {
            s.light_material = material.light_material;
            if (material.node >= 0 && static_cast<std::size_t>(material.node) < model.nodes.size())
                s.matrix = model.nodes[static_cast<std::size_t>(material.node)].name;
        }
        result.push_back(std::move(s));
    }
    return result;
}

std::vector<NodeMatrix> animate_nodes(const Model& model, const std::size_t animation, const float frame) {
    return formats::animate_matrices(model.nodes, model.animations, animation, frame);
}

NodeMatrix animate_node(const Model& model, const std::size_t animation, const std::size_t node, const float frame) {
    return formats::animate_matrix(model.nodes, model.animations, animation, node, frame);
}

float first_key_frame(const Model& model, const std::size_t animation, const std::size_t node) {
    return formats::first_key_frame(model.animations, animation, node);
}

float last_key_frame(const Model& model, const std::size_t animation, const std::size_t node) {
    return formats::last_key_frame(model.animations, animation, node);
}

} // namespace openrts::assets
