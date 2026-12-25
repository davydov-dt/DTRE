#include <openrts/assets/msts_shape_import.hpp>

#include <algorithm>

namespace openrts::assets {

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
        for (const auto& v : model.vertices)
            for (int k = 0; k < 3; ++k) {
                model.bounds_low[k] = (std::min)(model.bounds_low[k], v.position[k]);
                model.bounds_high[k] = (std::max)(model.bounds_high[k], v.position[k]);
            }
    }
    model.origin.importer = "msts_shape";
    model.origin.importer_version = msts_shape_importer_version;
    return model;
}

} // namespace openrts::assets
