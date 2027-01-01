// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where the car editor's picture of its car is seen from
// (docs/car-editor.md; editor::CarViewAsk), one reckoning for the window
// that asks for the picture and points at it, and for the viewer that draws
// it. In the car's own space (x right, y up, z its front, metres); no ImGui
// and no graphics.

#include <array>
#include <cmath>
#include <optional>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <openrts/formats/car_place.hpp>

namespace openrts::editor {

inline constexpr float car_lens = 0.60f;        // the picture's height, radians
inline constexpr float car_inside_lens = 1.02f; // from within the cab

struct CarEye {
    glm::vec3 from{}, ahead{0.0f, 0.0f, 1.0f}, right{1.0f, 0.0f, 0.0f}, up{0.0f, 1.0f, 0.0f};
    float lens = car_lens;

    // The way through a pixel of a picture `width` x `height`, unit.
    [[nodiscard]] glm::vec3 ray(const float x, const float y, const float width, const float height) const {
        const float tall = std::tan(0.5f * lens);
        const float u = (2.0f * x / width - 1.0f) * tall * width / height, v = (1.0f - 2.0f * y / height) * tall;
        return glm::normalize(ahead + u * right + v * up);
    }
    // The pixel a point is seen at (none: behind the eye).
    [[nodiscard]] std::optional<glm::vec2> pixel(const glm::vec3& point, const float width, const float height) const {
        const auto way = point - from;
        const float deep = glm::dot(way, ahead);
        if (deep < 1e-3f) return std::nullopt;
        const float tall = std::tan(0.5f * lens) * deep;
        return glm::vec2{(glm::dot(way, right) / (tall * width / height) + 1.0f) * 0.5f * width, (1.0f - glm::dot(way, up) / tall) * 0.5f * height};
    }
    // The same as matrices, for a gizmo: the car's space to the eye's (x its
    // right, y up, z behind it), and the lens, OpenGL's depth.
    [[nodiscard]] glm::mat4 view() const {
        glm::mat4 out{1.0f};
        for (int k = 0; k < 3; ++k) out[k] = glm::vec4{right[k], up[k], -ahead[k], 0.0f};
        out[3] = glm::vec4{-glm::dot(right, from), -glm::dot(up, from), glm::dot(ahead, from), 1.0f};
        return out;
    }
    [[nodiscard]] glm::mat4 projection(const float width, const float height) const { return glm::perspectiveRH_NO(lens, width / height, 0.02f, 2000.0f); }
};

// The eye `distance` from `target` (0: at it, the cab's), round it by
// `yaw` (0: before the car's front, looking back along it) and `pitch`
// over it.
[[nodiscard]] inline CarEye car_eye(const glm::vec3& target, const float yaw, const float pitch, const float distance) {
    CarEye eye;
    const glm::vec3 back{std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw)};
    eye.from = target + distance * back;
    eye.ahead = -back;
    // The car's space is left-handed: the right hand of who looks along +z is +x.
    eye.right = glm::normalize(glm::vec3{-std::cos(yaw), 0.0f, std::sin(yaw)});
    eye.up = glm::cross(eye.ahead, eye.right);
    if (distance <= 0.0f) eye.lens = car_inside_lens;
    return eye;
}

// Where a thing stands in the car, as a matrix, and back.
[[nodiscard]] inline glm::mat4 car_place_matrix(const formats::CarPlace& place) {
    return glm::make_mat4(formats::place_matrix(place).data());
}
[[nodiscard]] inline formats::CarPlace car_place_of(const glm::mat4& matrix) {
    std::array<float, 16> values{};
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row) values[static_cast<std::size_t>(column * 4 + row)] = matrix[column][row];
    return formats::place_of(values);
}

// What a point of a node of the car's model stands by (formats::CarAttach):
// the node's place and turn, not its scale. `node`: its matrix in the car.
[[nodiscard]] inline glm::mat4 attach_frame(const glm::mat4& node) {
    glm::vec3 z{node[2]}, y{node[1]};
    const glm::vec3 x{node[0]};
    if (glm::length(z) < 1e-6f || glm::length(y) < 1e-6f || glm::length(glm::cross(y, z)) < 1e-6f * glm::length(y) * glm::length(z)) return glm::translate(glm::mat4{1.0f}, glm::vec3{node[3]});
    z = glm::normalize(z);
    y = glm::normalize(y - z * glm::dot(y, z));
    auto across = glm::cross(y, z);
    if (glm::dot(across, x) < 0.0f) y = -y, across = -across; // a mirrored node: no model is turned inside out by it
    return glm::mat4{glm::vec4{across, 0.0f}, glm::vec4{y, 0.0f}, glm::vec4{z, 0.0f}, glm::vec4{glm::vec3{node[3]}, 1.0f}};
}

} // namespace openrts::editor
