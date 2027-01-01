// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/msts_shape_import.hpp>

#include <algorithm>

namespace openrts::assets {

namespace {

// MSTS's affine matrix: three rows, then the translation, a point a row
// vector (p' = p A + t), composed child then parent.
struct NodeAffine {
    float a[9]{1, 0, 0, 0, 1, 0, 0, 0, 1};
    float t[3]{};
};

NodeAffine compose_child_parent(const NodeAffine& child, const NodeAffine& parent) {
    NodeAffine out;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k) sum += child.a[r * 3 + k] * parent.a[k * 3 + c];
            out.a[r * 3 + c] = sum;
        }
    for (int c = 0; c < 3; ++c)
        out.t[c] = child.t[0] * parent.a[c] + child.t[1] * parent.a[3 + c] + child.t[2] * parent.a[6 + c] + parent.t[c];
    return out;
}

} // namespace

Model import_msts_shape(const formats::ShapeModel& shape) {
    Model model;
    model.error = shape.error;
    model.vertices = shape.vertices;
    model.second_uv = shape.second_uv;
    model.indices = shape.indices;
    model.nodes = shape.matrices;
    model.parents = shape.hierarchy;
    model.parents.resize(model.nodes.size(), -1);
    model.images.reserve(shape.images.size());
    for (const auto& image : shape.images) {
        auto name = image.string();
        std::replace(name.begin(), name.end(), '\\', '/');
        model.images.push_back(std::move(name));
    }
    model.materials.reserve(shape.primitive_states.size());
    for (const auto& state : shape.primitive_states) {
        Material m;
        m.name = state.name;
        if (state.shader_index < shape.shader_names.size()) m.shader = shape.shader_names[state.shader_index];
        m.flags = state.flags;
        m.z_bias = state.z_bias;
        m.alpha_test = state.alpha_test_mode;
        m.z_buffer = state.z_buffer_mode;
        m.texture_count = state.texture_count;
        for (std::uint32_t k = 0; k < (std::max)(state.texture_count, 1u); ++k) {
            const auto at = static_cast<std::size_t>(state.texture_index) + k;
            if (at >= shape.textures.size()) break;
            const auto& t = shape.textures[at];
            TextureSlot slot{.image = t.image_index, .mip_bias = t.mipmap_lod_bias};
            if (t.filter_mode_index < shape.filter_names.size()) slot.filter = shape.filter_names[t.filter_mode_index];
            m.textures.push_back(std::move(slot));
        }
        if (state.vertex_state_index >= 0 && static_cast<std::size_t>(state.vertex_state_index) < shape.vertex_states.size()) {
            const auto& v = shape.vertex_states[static_cast<std::size_t>(state.vertex_state_index)];
            m.vertex_state = true;
            m.node = v.matrix_index;
            m.light_material = v.light_material_index;
            m.light_config = v.light_config_index;
            m.vertex_flags = v.flags;
        }
        model.materials.push_back(std::move(m));
    }
    model.draws.reserve(shape.draws.size());
    for (const auto& d : shape.draws)
        model.draws.push_back({.first_index = d.first_index, .index_count = d.index_count, .material = d.primitive_state_index,
                               .node = d.matrix_index, .level = d.level});
    model.level_distances = shape.level_distances;
    model.animations = shape.animations;
    model.wheels = formats::shape_wheels(shape);
    if (!model.vertices.empty()) {
        model.bounds_low = {1e30f, 1e30f, 1e30f};
        model.bounds_high = {-1e30f, -1e30f, -1e30f};
        // The vertices in the model's space: through their draw's node and
        // its parents, as the glTF importer bounds them (and the renderer
        // places them).
        std::vector<NodeAffine> world(model.nodes.size());
        std::vector<char> done(model.nodes.size(), 0);
        const auto resolve = [&](const auto& self, const std::size_t i, const int depth) -> const NodeAffine& {
            if (done[i] || depth > 256) return world[i];
            NodeAffine local;
            std::copy(std::begin(model.nodes[i].values), std::begin(model.nodes[i].values) + 9, local.a);
            local.t[0] = model.nodes[i].values[9];
            local.t[1] = model.nodes[i].values[10];
            local.t[2] = model.nodes[i].values[11];
            const auto parent = i < model.parents.size() ? model.parents[i] : -1;
            if (parent >= 0 && static_cast<std::size_t>(parent) < model.nodes.size() && static_cast<std::size_t>(parent) != i)
                world[i] = compose_child_parent(local, self(self, static_cast<std::size_t>(parent), depth + 1));
            else
                world[i] = compose_child_parent(local, NodeAffine{});
            done[i] = 1;
            return world[i];
        };
        for (std::size_t i = 0; i < model.nodes.size(); ++i) resolve(resolve, i, 0);
        bool placed = false;
        const auto include = [&](const float (&p)[3], const NodeAffine& w) {
            placed = true;
            const float at[3]{p[0] * w.a[0] + p[1] * w.a[3] + p[2] * w.a[6] + w.t[0],
                              p[0] * w.a[1] + p[1] * w.a[4] + p[2] * w.a[7] + w.t[1],
                              p[0] * w.a[2] + p[1] * w.a[5] + p[2] * w.a[8] + w.t[2]};
            for (int k = 0; k < 3; ++k) {
                model.bounds_low[k] = (std::min)(model.bounds_low[k], at[k]);
                model.bounds_high[k] = (std::max)(model.bounds_high[k], at[k]);
            }
        };
        for (const auto& draw : model.draws) {
            if (draw.node < 0 || static_cast<std::size_t>(draw.node) >= model.nodes.size()) continue;
            const auto end = (std::min)(static_cast<std::size_t>(draw.first_index) + draw.index_count, model.indices.size());
            for (std::size_t i = draw.first_index; i < end && i < model.indices.size(); ++i) {
                const auto vertex = model.indices[i];
                if (vertex < model.vertices.size()) include(model.vertices[vertex].position, world[static_cast<std::size_t>(draw.node)]);
            }
        }
        if (!placed) {
            for (const auto& v : model.vertices)
                for (int k = 0; k < 3; ++k) {
                    model.bounds_low[k] = (std::min)(model.bounds_low[k], v.position[k]);
                    model.bounds_high[k] = (std::max)(model.bounds_high[k], v.position[k]);
                }
        }
    }
    model.origin.importer = "msts_shape";
    model.origin.importer_version = msts_shape_importer_version;
    return model;
}

} // namespace openrts::assets
