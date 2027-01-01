// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "car_box_shape.hpp"

#include <openrts/renderer/car_box_shape.hpp>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>

namespace openrts::renderer {

namespace {

constexpr float rail_gap = 0.35f;  // its floor above the rail head, m
constexpr float car_gap = 0.6f;    // between two cars' boxes, m
// Its cover. A blended primitive's alpha is also its coverage (RTS's
// alpha to coverage): the scene behind is dimmed by about alpha squared,
// some 68 % (150 had left it a pale 35 %, dotted).
constexpr std::uint8_t alpha = 210;

} // namespace

std::string car_box_path(const float width, const float height, const float length) {
    char name[128];
    std::snprintf(name, sizeof(name), "TRAINS/TRAINSET/openrts-car-box@%.2fx%.2fx%.2f.carbox", width, height, length);
    return name;
}

CarBoxShape build_car_box_shape(const core::VirtualPath& path) {
    CarBoxShape result;
    const std::string name(path.with_extension("").filename());
    const auto at = name.rfind('@');
    float width = 0.0f, height = 0.0f, length = 0.0f;
    bool read = at != std::string::npos;
    if (read) {
        // <width>x<height>x<length>
        char* end = nullptr;
        width = std::strtof(name.c_str() + at + 1, &end);
        read = end && *end == 'x';
        if (read) height = std::strtof(end + 1, &end), read = end && *end == 'x';
        if (read) length = std::strtof(end + 1, &end);
    }
    if (!read || width <= 0.0f || height <= 0.0f || length <= 0.0f) {
        result.error = "not a car box path";
        return result;
    }
    const float x = width * 0.5f;
    const float y0 = (std::min)(rail_gap, height * 0.5f);
    const float y1 = height;
    const float z = (std::max)(length - car_gap, length * 0.5f) * 0.5f;
    auto& model = result.model;
    // Each side's four corners, its outward normal; the two triangles
    // clockwise seen from outside, as MSTS stores them.
    const auto side = [&](std::array<glm::vec3, 4> corners, const glm::vec3 normal) {
        if (glm::dot(glm::cross(corners[1] - corners[0], corners[2] - corners[0]), normal) < 0.0f) std::swap(corners[1], corners[3]);
        const auto first = static_cast<std::uint32_t>(model.vertices.size());
        for (const auto& corner : corners) {
            formats::ShapeMeshVertex vertex;
            vertex.position[0] = corner.x;
            vertex.position[1] = corner.y;
            vertex.position[2] = corner.z;
            vertex.normal[0] = normal.x;
            vertex.normal[1] = normal.y;
            vertex.normal[2] = normal.z;
            vertex.colour1 = 0xFFFFFFFFu;
            vertex.colour2 = 0xFF000000u;
            model.vertices.push_back(vertex);
        }
        model.indices.insert(model.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    };
    side({glm::vec3{-x, y1, -z}, {-x, y1, z}, {x, y1, z}, {x, y1, -z}}, {0, 1, 0});     // roof
    side({glm::vec3{-x, y0, -z}, {x, y0, -z}, {x, y0, z}, {-x, y0, z}}, {0, -1, 0});    // floor
    side({glm::vec3{x, y0, -z}, {x, y1, -z}, {x, y1, z}, {x, y0, z}}, {1, 0, 0});       // right
    side({glm::vec3{-x, y0, -z}, {-x, y0, z}, {-x, y1, z}, {-x, y1, -z}}, {-1, 0, 0});  // left
    side({glm::vec3{-x, y0, z}, {x, y0, z}, {x, y1, z}, {-x, y1, z}}, {0, 0, 1});       // front
    side({glm::vec3{-x, y0, -z}, {-x, y1, -z}, {x, y1, -z}, {x, y0, -z}}, {0, 0, -1});  // back

    formats::ShapeMatrix identity;
    identity.values[0] = identity.values[4] = identity.values[8] = 1.0f;
    identity.name = "CARBOX";
    model.matrices.push_back(identity);
    model.hierarchy.push_back(-1);
    model.images.emplace_back("openrts-car-box");
    model.filter_names.emplace_back("MipLinear");
    model.textures.push_back({.image_index = 0, .filter_mode_index = 0, .mipmap_lod_bias = 0.0f});
    // Blended, no depth written: what is behind it stays seen through it.
    model.shader_names.emplace_back("BlendATexDiff");
    model.vertex_states.push_back({.flags = 0, .matrix_index = 0, .light_material_index = -5});
    model.primitive_states.push_back({.flags = 0,
                                      .texture_index = 0,
                                      .texture_count = 1,
                                      .shader_index = 0,
                                      .vertex_state_index = 0,
                                      .alpha_test_mode = 0,
                                      .z_buffer_mode = 3});
    model.draws.push_back({.first_index = 0,
                           .index_count = static_cast<std::uint32_t>(model.indices.size()),
                           .primitive_state_index = 0,
                           .matrix_index = 0,
                           .level = 0});
    model.level_distances = {3000.0f};
    // Black, `alpha` its cover.
    result.image.width = result.image.height = 4;
    result.image.pixels.assign(4 * 4 * 4, 0);
    for (std::size_t p = 3; p < result.image.pixels.size(); p += 4) result.image.pixels[p] = alpha;
    return result;
}

} // namespace openrts::renderer
