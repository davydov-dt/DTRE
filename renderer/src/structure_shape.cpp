// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "structure_shape.hpp"

#include "structure_surfaces.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/renderer/structures.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>

namespace openrts::renderer {

std::optional<core::VirtualPath> structure_shape_path(const core::VirtualPath& world_file, const std::uint32_t uid) {
    const auto stem = world_file.with_extension("");
    return world_file.parent().resolve(std::string(stem.filename()) + "." + std::to_string(uid) + ".structure");
}

StructureObject find_structure(const core::Vfs& vfs, const core::VirtualPath& path) {
    StructureObject result;
    const auto name = std::string(path.with_extension("").filename());
    const auto dot = name.rfind('.');
    if (dot == std::string::npos) {
        result.error = "not a structure's path";
        return result;
    }
    const auto uid = static_cast<std::uint32_t>(std::strtoul(name.c_str() + dot + 1, nullptr, 10));
    const auto world_file = path.parent().resolve(name.substr(0, dot) + ".w");
    if (!world_file) {
        result.error = "bad world file";
        return result;
    }
    result.world_file = *world_file;
    const auto content = assets::RouteContent::for_world_file(vfs, *world_file);
    // One the editor is putting or changing now.
    if (result.shape = content->live_structure(*world_file, uid); result.shape) return result;
    const auto tile = content->world_tile(*world_file);
    if (!tile->ok()) {
        result.error = tile->error;
        return result;
    }
    for (const auto& object : tile->objects) {
        if (object.uid != uid || !object.structure) continue;
        result.shape = object.structure;
        return result;
    }
    result.error = "structure " + std::to_string(uid) + " not in " + world_file->str();
    return result;
}

std::optional<core::VirtualPath> structure_path(const core::VirtualPath& world_file, const std::uint32_t uid) {
    return structure_shape_path(world_file, uid);
}

std::shared_ptr<const formats::StructureShape> structure_of(const core::Vfs& vfs, const core::VirtualPath& path) {
    return path.extension() == ".structure" ? find_structure(vfs, path).shape : nullptr;
}

StructureModel build_structure_model(const formats::StructureShape& shape) {
    StructureModel result;
    auto& model = result.model;
    formats::ShapeMatrix identity;
    identity.values[0] = identity.values[4] = identity.values[8] = 1.0f;
    identity.name = "STRUCTURE";
    model.matrices.push_back(identity);
    model.hierarchy.push_back(-1);
    model.filter_names.emplace_back("MipLinear");
    model.shader_names.emplace_back("TexDiff");
    model.shader_names.emplace_back("BlendATexDiff"); // what one sees through
    model.vertex_states.push_back({.flags = 0, .matrix_index = 0, .light_material_index = -5});

    // A vertex is of one primitive, whose picture gives its scale.
    std::vector<int> primitive_of(shape.vertices.size(), -1);
    std::vector<std::uint32_t> made(shape.vertices.size(), 0);
    for (const auto& part : shape.parts) {
        if (part.count == 0 || part.first + part.count > shape.indices.size()) continue;
        const auto same = std::find_if(result.primitives.begin(), result.primitives.end(),
                                       [&](const auto& p) { return p.stuff == part.stuff && p.material == part.material; });
        const auto primitive = static_cast<int>(same - result.primitives.begin());
        if (same == result.primitives.end()) {
            result.primitives.push_back({part.stuff, part.material});
            model.images.push_back(surface_name(part.stuff) + (part.material ? "-" + std::to_string(part.material) : std::string()));
            model.textures.push_back({.image_index = static_cast<std::uint32_t>(primitive), .filter_mode_index = 0, .mipmap_lod_bias = 0.0f});
            model.primitive_states.push_back({.flags = 0,
                                              .texture_index = static_cast<std::uint32_t>(primitive),
                                              .texture_count = 1,
                                              .shader_index = part.stuff == formats::StructureStuff::fence_mesh && !part.material ? 1u : 0u,
                                              .vertex_state_index = 0,
                                              .alpha_test_mode = 0,
                                              .z_buffer_mode = 1});
        }
        auto size = surface_size(part.stuff);
        if (part.material && part.material <= shape.materials.size()) size.fill((std::max)(shape.materials[part.material - 1u].metres, 0.05f));
        const auto first = static_cast<std::uint32_t>(model.indices.size());
        for (std::uint32_t i = part.first; i < part.first + part.count; ++i) {
            const auto v = shape.indices[i];
            if (v >= shape.vertices.size()) {
                result.error = "a structure's index past its vertices";
                return result;
            }
            if (primitive_of[v] != primitive) {
                const auto& from = shape.vertices[v];
                formats::ShapeMeshVertex vertex;
                std::copy_n(from.position.begin(), 3, vertex.position);
                std::copy_n(from.normal.begin(), 3, vertex.normal);
                vertex.uv[0] = from.uv[0] / size[0];
                vertex.uv[1] = from.uv[1] / size[1];
                std::copy_n(from.across.begin(), 2, vertex.uv2);
                vertex.colour1 = 0xFFFFFFFFu;
                vertex.colour2 = 0xFF000000u;
                primitive_of[v] = primitive;
                made[v] = static_cast<std::uint32_t>(model.vertices.size());
                model.vertices.push_back(vertex);
            }
            model.indices.push_back(made[v]);
        }
        model.draws.push_back({.first_index = first,
                               .index_count = part.count,
                               .primitive_state_index = static_cast<std::uint32_t>(primitive),
                               .matrix_index = 0,
                               .level = part.level});
    }
    if (model.draws.empty()) {
        result.error = "a structure with nothing in it";
        return result;
    }
    model.level_distances = shape.level_distances;
    return result;
}

} // namespace openrts::renderer
