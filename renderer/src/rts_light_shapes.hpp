// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The additional light sources of the RTS shaders, shared by the model and
// terrain renderers: the std140 light record, its packing, and the WGSL light
// shapes (lights.glsl and the LightsInt loop of shape.frag).

#include <algorithm>
#include <cmath>
#include <cstring>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <openrts/renderer/model_renderer.hpp>

#include <openrts/renderer/depth.hpp>

namespace openrts::renderer::detail {

// std140 GLLightObj of the RTS shaders (192 bytes); WGSL lays it out identically.
struct GpuLight {
    float diffuse[4];
    float ambient[4];
    float position[3];
    float opening; // light_cone_test's x; WGSL's light_misses
    float direction[3];
    float ahead; // its y
    float size[4];
    float translation[16];
    float type[4]; // x: light type (Light[0]: number of further lights), y: array count, z: spot exponent,
                   // w: its owner's bits (0 none; lamp_skips_own_model: the rays let its own model by)
    float attenuation[4];
    float array_step[4];
};
static_assert(sizeof(GpuLight) == 192);

// What tells by a lamp's place and way alone that its cone misses a point
// (light_shapes.wgsl, light_misses): x (1 + the tangent of its half angle
// squared), a little over, y its reach along the axis. x below 0 where they
// do not tell: no cone, a row of lamps, one starting as a disc (Size.w), an
// edge past the cone (a negative SpotExponent), a scaled or skewed lamp, one
// whose Direction is not its axis, or one so far from the origin (the scene's
// moves with the eye, ViewerScene::rebase_near) that a float's step tells.
[[nodiscard]] inline glm::vec2 light_cone_test(const ModelExtraLight& light, const glm::mat4& to_world) {
    constexpr glm::vec2 none{-1.0f, 0.0f};
    const int kind = static_cast<int>(light.kind) & 31;
    if ((kind != 1 && kind != 4) || light.array_count >= 2 || light.size.w > 0.0f || light.spot_exponent < 0.0f) return none;
    const glm::vec3 x{to_world[0]}, y{to_world[1]}, z{to_world[2]};
    constexpr float close = 2e-4f;
    for (const auto& axis : {x, y, z})
        if (!(std::abs(glm::length(axis) - 1.0f) < close)) return none;
    if (!(std::abs(glm::dot(x, y)) < close && std::abs(glm::dot(y, z)) < close && std::abs(glm::dot(z, x)) < close)) return none;
    if (!(glm::distance(light.direction, z) < close)) return none;
    constexpr float far_off = 8192.0f;
    for (int i = 0; i < 3; ++i)
        if (!(std::abs(to_world[3][i]) < far_off)) return none;
    const float tangent = kind == 1 ? std::abs(light.size.y) : (std::max)(std::abs(light.size.x), std::abs(light.size.y));
    const float reach = light.size.z * (light.attenuation.y + light.attenuation.z);
    if (!(tangent < 10.0f && reach > 0.0f)) return none;
    return {(1.0f + tangent * tangent) * 1.004f + 0.001f, reach * 1.001f + 0.001f};
}

inline void pack_light(GpuLight& to, const ModelExtraLight& from) {
    std::memcpy(to.diffuse, &from.diffuse[0], sizeof(to.diffuse));
    // Extra lights have no ambient of their own: it carries a photometric lamp.
    std::memcpy(to.ambient, &from.photometric[0], sizeof(to.ambient));
    std::memcpy(to.translation, &from.to_light[0][0], sizeof(to.translation));
    // position: the lamp in the world (its first one in an array): the
    // shaders keep a lamp outside the room the eye is in out of it
    // (lamp_outside_room).
    const glm::mat4 to_world = glm::inverse(from.to_light);
    to.position[0] = to_world[3].x;
    to.position[1] = to_world[3].y;
    to.position[2] = to_world[3].z;
    to.direction[0] = from.direction.x;
    to.direction[1] = from.direction.y;
    to.direction[2] = from.direction.z;
    const auto cone = light_cone_test(from, to_world);
    to.opening = cone.x;
    to.ahead = cone.y;
    std::memcpy(to.size, &from.size[0], sizeof(to.size));
    to.type[0] = from.kind;
    to.type[1] = from.array_count >= 2 ? static_cast<float>(from.array_count) : 0.0f;
    std::memcpy(to.array_step, &from.array_step[0], sizeof(to.array_step));
    to.type[2] = from.spot_exponent;
    const std::uint32_t owner = lamp_skips_own_model() ? from.owner : 0u;
    std::memcpy(&to.type[3], &owner, sizeof(owner));
    std::memcpy(to.attenuation, &from.attenuation[0], sizeof(to.attenuation));
}

} // namespace openrts::renderer::detail
