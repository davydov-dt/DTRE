// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A skeleton and what a skinned model has besides its triangles
// (docs/animation.md). Everything is in the model's own space (MSTS's axes:
// x to the right, y up, z forward; metres), column vectors.

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace openrts::anim {

// A joint beside its parent: stretched, turned, moved, in this order. The
// room after the vectors: four numbers at once are read and written.
struct Transform {
    glm::vec3 move{0.0f};
    float room_a = 0.0f;
    glm::quat turn{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
    float room_b = 0.0f;
};
static_assert(sizeof(Transform) == 48);

// A matrix whose last row is 0 0 0 1: three rows of four.
struct Matrix34 {
    glm::vec4 rows[3]{{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    [[nodiscard]] glm::mat4 matrix() const noexcept;
    [[nodiscard]] glm::vec3 point(const glm::vec3& p) const noexcept;
    [[nodiscard]] glm::vec3 direction(const glm::vec3& d) const noexcept;
    bool operator==(const Matrix34&) const = default;
};
[[nodiscard]] Matrix34 matrix34(const Transform& t) noexcept;
[[nodiscard]] Matrix34 matrix34(const glm::mat4& m) noexcept;
[[nodiscard]] Matrix34 operator*(const Matrix34& a, const Matrix34& b) noexcept;
[[nodiscard]] Matrix34 inverse(const Matrix34& m) noexcept;
// Taken apart; a slant is lost, a mirroring goes into the scale's x.
[[nodiscard]] Transform transform_of(const Matrix34& m) noexcept;

struct Joint {
    std::string name;
    std::int32_t parent = -1; // before it in the list; -1: the model itself
    Transform rest;           // as the model stands without an animation
};

// A bone the vertices are tied to: a joint, and where the bone is in the
// vertices' own space, inverted.
struct Bone {
    std::uint16_t joint = 0;
    Matrix34 inverse_bind;
};

struct Clip;

// The skeleton, the bones and the clips of one model; never changed once it
// is made, so everybody shares it.
struct Rig {
    std::vector<Joint> joints;
    std::vector<Bone> bones; // at most `most_bones`
    std::vector<std::shared_ptr<const Clip>> clips;

    [[nodiscard]] std::int32_t joint(std::string_view name) const noexcept; // -1: none; any case
    [[nodiscard]] std::shared_ptr<const Clip> clip(std::string_view name) const noexcept;
};

// A vertex names its bones in a byte each.
inline constexpr std::size_t most_bones = 256;
inline constexpr std::size_t most_joints = 1024;

} // namespace openrts::anim
