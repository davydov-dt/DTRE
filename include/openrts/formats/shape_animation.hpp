// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <vector>

#include <openrts/formats/shape_binary.hpp>

namespace openrts::formats {

// Local matrices of `model` at `frame` of animation `animation`. Animated
// nodes get the interpolated key rotation (slerp) and/or translation (linear);
// other matrices keep their stored value. Frames outside the keys clamp.
//
// Rotation keys are applied like world QDirection: in MSTS axes the rows of
// the stored matrix are the rows of the standard rotation matrix of the key
// quaternion. Checked on GLOBAL/SHAPES/A1tPnt3dBLft.s: at frame 1 the left
// blade tip moves 0.13 m towards the track centre (opening) instead of
// through its stock rail.
[[nodiscard]] std::vector<ShapeMatrix> animate_matrices(const std::vector<ShapeMatrix>& matrices, const std::vector<ShapeAnimation>& animations,
                                                        std::size_t animation, float frame);
[[nodiscard]] inline std::vector<ShapeMatrix> animate_matrices(const ShapeModel& model, std::size_t animation, float frame) {
    return animate_matrices(model.matrices, model.animations, animation, frame);
}

// One animation node's interpolated rotation key at `frame` (unit x y z w,
// with the keys' own sign after interpolation). False without rotation keys.
[[nodiscard]] bool animate_rotation(const ShapeAnimationNode& node, float frame, float (&out)[4]);

// One node's local matrix at `frame` (its stored value when the animation has
// no keys for it): what animate_matrices gives for that node, without the rest.
[[nodiscard]] ShapeMatrix animate_matrix(const std::vector<ShapeMatrix>& matrices, const std::vector<ShapeAnimation>& animations,
                                       std::size_t animation, std::size_t matrix, float frame);
[[nodiscard]] inline ShapeMatrix animate_matrix(const ShapeModel& model, std::size_t animation, std::size_t matrix, float frame) {
    return animate_matrix(model.matrices, model.animations, animation, matrix, frame);
}
// The last key frame the animation has for node `matrix` (0: no keys). Cab
// switches and gauges spread their states over the frames 0..last.
[[nodiscard]] float last_key_frame(const std::vector<ShapeAnimation>& animations, std::size_t animation, std::size_t matrix);
[[nodiscard]] inline float last_key_frame(const ShapeModel& model, std::size_t animation, std::size_t matrix) {
    return last_key_frame(model.animations, animation, matrix);
}
// Its first key frame (0 without keys). RTS draws a control's node over its
// keys' span, from the first to the last (0x4ACEEC): keys at 1..7 are not
// 0..6 (the 2ЭС4К's 395).
[[nodiscard]] float first_key_frame(const std::vector<ShapeAnimation>& animations, std::size_t animation, std::size_t matrix);
[[nodiscard]] inline float first_key_frame(const ShapeModel& model, std::size_t animation, std::size_t matrix) {
    return first_key_frame(model.animations, animation, matrix);
}

} // namespace openrts::formats
