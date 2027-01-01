// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Poses put together: crossfaded, laid over one another by a mask, added.

#include <span>
#include <vector>

#include <openrts/anim/skeleton.hpp>

namespace openrts::anim {

using Pose = std::vector<Transform>; // as the skeleton's joints

void rest_pose(const Rig& rig, Pose& out);

// `to` as `amount` (0..1) of `with` and the rest of itself; `mask` (as the
// joints, empty: all of them whole) makes the amount less.
void blend(std::span<Transform> to, std::span<const Transform> with, float amount, std::span<const float> mask = {}) noexcept;

// Several poses at once, by weights that make 1 together: the turns by
// their sum, the shorter way round to the first.
class PoseSum {
public:
    void begin(std::span<Transform> out) noexcept;
    void add(std::span<const Transform> pose, float weight) noexcept;
    void end() noexcept;

private:
    std::span<Transform> out_;
    bool first_ = true;
};

// What `pose` has beyond `base` added to `to`: the turn before the joint's
// own, the move beside it, the scale times it.
void add(std::span<Transform> to, std::span<const Transform> pose, std::span<const Transform> base, float amount, std::span<const float> mask = {}) noexcept;

// Where each joint is in the model's space.
void place_joints(const Rig& rig, std::span<const Transform> pose, std::span<Matrix34> out) noexcept;
// What each bone does to the vertices tied to it.
void skin_matrices(const Rig& rig, std::span<const Matrix34> joints, std::span<Matrix34> out) noexcept;

} // namespace openrts::anim
