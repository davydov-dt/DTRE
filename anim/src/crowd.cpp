// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/anim/crowd.hpp>

#include <algorithm>
#include <atomic>
#include <utility>

namespace openrts::anim {

namespace {

[[nodiscard]] std::uint64_t next_stamp() noexcept {
    static std::atomic<std::uint64_t> last{1};
    return last.fetch_add(1, std::memory_order_relaxed) + 1;
}

} // namespace

Figure::Figure(std::shared_ptr<const Program> program, const std::uint32_t seed) : animator(std::move(program), seed) {
    const auto& rig = *animator.program().rig;
    joints_.resize(rig.joints.size());
    bones_.resize(rig.bones.size());
    place_joints(rig, animator.program().rest, joints_);
    skin_matrices(rig, joints_, bones_);
    stamp_ = next_stamp();
}

void Figure::change(std::shared_ptr<const Program> program) {
    if (!program) return;
    animator.change(std::move(program));
    const auto& rig = *animator.program().rig;
    if (joints_.size() != rig.joints.size() || bones_.size() != rig.bones.size()) {
        joints_.assign(rig.joints.size(), {});
        bones_.assign(rig.bones.size(), {});
        moved_ = false;
        turns.clear();
    }
    at_once();
}

Matrix34 Figure::joint(const std::string_view name) const noexcept {
    const auto index = animator.program().rig->joint(name);
    return index < 0 ? Matrix34{} : joints_[static_cast<std::size_t>(index)];
}

float rest_between_poses(const float distance) noexcept {
    if (distance < 20.0f) return 0.0f;
    if (distance < 50.0f) return 1.0f / 60.0f;
    if (distance < 100.0f) return 1.0f / 30.0f;
    return 1.0f / 15.0f;
}

void Figure::step(float seconds) {
    seconds += std::exchange(missed, 0.0f);
    moved_ = false;
    animator.update(seconds);
    waited_ += seconds;
    if (distance < 0.0f || waited_ < rest_between_poses(distance)) return;
    // One that was not drawn has no frame before this one.
    const bool drawn = waited_ < 0.5f;
    waited_ = 0.0f;
    before_ = bones_;
    place();
    moved_ = drawn;
}

void Figure::place() {
    const auto& program = animator.program();
    thread_local Pose pose;
    pose.resize(program.rest.size());
    animator.pose(pose);
    const auto& rig = *program.rig;
    place_joints(rig, pose, joints_);
    for (const auto& turn : turns) {
        if (turn.joint >= joints_.size()) continue;
        // About its own place, with all that hangs on it.
        const auto& at = joints_[turn.joint];
        const glm::vec3 centre(at.rows[0].w, at.rows[1].w, at.rows[2].w);
        const auto about = matrix34(Transform{.move = centre - turn.by * centre, .turn = turn.by});
        thread_local std::vector<bool> below;
        below.assign(joints_.size(), false);
        for (std::size_t i = turn.joint; i < joints_.size(); ++i) {
            const auto parent = rig.joints[i].parent;
            below[i] = i == turn.joint || (parent >= 0 && below[static_cast<std::size_t>(parent)]);
            if (below[i]) joints_[i] = about * joints_[i];
        }
    }
    skin_matrices(rig, joints_, bones_);
    stamp_ = next_stamp();
}

void update(const std::span<Figure* const> figures, const float seconds, const Spread& spread) {
    const std::function<void(std::size_t, std::size_t)> work = [&](const std::size_t from, const std::size_t to) {
        for (std::size_t i = from; i < to; ++i) figures[i]->step(seconds);
    };
    if (spread && figures.size() > 8) spread(figures.size(), work);
    else work(0, figures.size());
}

} // namespace openrts::anim
