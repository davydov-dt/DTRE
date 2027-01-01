// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/anim/pose.hpp>

#include <algorithm>
#include <cmath>

#include "four.hpp"

namespace openrts::anim {

using detail::all;
using detail::between;
using detail::dot;
using detail::Four;
using detail::load;
using detail::signed_by;
using detail::store;
using detail::turn_in;

namespace {

[[nodiscard]] glm::quat unit(const glm::quat& q) noexcept {
    const float d = glm::dot(q, q);
    if (!(d > 1e-12f)) return {1.0f, 0.0f, 0.0f, 0.0f};
    return q * (1.0f / std::sqrt(d));
}

} // namespace

void rest_pose(const Rig& rig, Pose& out) {
    out.resize(rig.joints.size());
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = rig.joints[i].rest;
}

void blend(const std::span<Transform> to, const std::span<const Transform> with, const float amount, const std::span<const float> mask) noexcept {
    if (!(amount > 0.0f)) return;
    for (std::size_t i = 0; i < to.size(); ++i) {
        const float a = mask.empty() ? amount : amount * mask[i];
        if (!(a > 0.0f)) continue;
        auto& t = to[i];
        const auto& w = with[i];
        if (a >= 1.0f) {
            t = w;
            continue;
        }
        const auto share = all(a), rest = all(1.0f - a);
        store(&t.move.x, load(&t.move.x) * rest + load(&w.move.x) * share);
        store(&t.scale.x, load(&t.scale.x) * rest + load(&w.scale.x) * share);
        store(turn_in(t), between(load(turn_in(t)), load(turn_in(w)), a));
    }
}

void PoseSum::begin(const std::span<Transform> out) noexcept {
    out_ = out;
    first_ = true;
}

void PoseSum::add(const std::span<const Transform> pose, const float weight) noexcept {
    const auto share = all(weight);
    if (first_) {
        for (std::size_t i = 0; i < out_.size(); ++i) {
            store(&out_[i].move.x, load(&pose[i].move.x) * share);
            store(turn_in(out_[i]), load(turn_in(pose[i])) * share);
            store(&out_[i].scale.x, load(&pose[i].scale.x) * share);
        }
        first_ = false;
        return;
    }
    for (std::size_t i = 0; i < out_.size(); ++i) {
        auto& t = out_[i];
        const auto& p = pose[i];
        store(&t.move.x, load(&t.move.x) + load(&p.move.x) * share);
        store(&t.scale.x, load(&t.scale.x) + load(&p.scale.x) * share);
        const auto had = load(turn_in(t)), more = load(turn_in(p));
        store(turn_in(t), had + signed_by(more, dot(had, more)) * share);
    }
}

void PoseSum::end() noexcept {
    for (auto& t : out_) store(turn_in(t), detail::unit(load(turn_in(t))));
}

void add(const std::span<Transform> to, const std::span<const Transform> pose, const std::span<const Transform> base, const float amount, const std::span<const float> mask) noexcept {
    if (!(amount > 0.0f)) return;
    for (std::size_t i = 0; i < to.size(); ++i) {
        const float a = mask.empty() ? amount : amount * mask[i];
        if (!(a > 0.0f)) continue;
        auto& t = to[i];
        const auto& p = pose[i];
        const auto& b = base[i];
        t.move += (p.move - b.move) * a;
        t.scale *= glm::vec3(1.0f) + (p.scale / glm::max(glm::abs(b.scale), glm::vec3(1e-6f)) * glm::sign(b.scale) - glm::vec3(1.0f)) * a;
        // The turn of the pose from the base's, in the parent's space.
        auto turn = p.turn * glm::conjugate(b.turn);
        if (turn.w < 0.0f) turn = -turn;
        if (a < 1.0f) turn = unit(glm::quat(1.0f - a, 0.0f, 0.0f, 0.0f) + turn * a);
        else if (a > 1.0f) turn = glm::angleAxis(glm::angle(turn) * a, glm::axis(turn));
        t.turn = unit(turn * t.turn);
    }
}

void place_joints(const Rig& rig, const std::span<const Transform> pose, const std::span<Matrix34> out) noexcept {
    const auto n = (std::min)({rig.joints.size(), pose.size(), out.size()});
    for (std::size_t i = 0; i < n; ++i) {
        const auto parent = rig.joints[i].parent;
        out[i] = parent < 0 ? matrix34(pose[i]) : out[static_cast<std::size_t>(parent)] * matrix34(pose[i]);
    }
}

void skin_matrices(const Rig& rig, const std::span<const Matrix34> joints, const std::span<Matrix34> out) noexcept {
    const auto n = (std::min)(rig.bones.size(), out.size());
    for (std::size_t i = 0; i < n; ++i) out[i] = joints[rig.bones[i].joint] * rig.bones[i].inverse_bind;
}

} // namespace openrts::anim
