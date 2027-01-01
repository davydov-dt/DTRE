// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Many animated ones at once: their time, their poses and their bones'
// matrices, those further away less often, on as many threads as the caller
// gives.

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include <openrts/anim/animator.hpp>

namespace openrts::anim {

// One of them. Its owner sets the animator's parameters and where it is
// seen from; the crowd does the rest.
class Figure {
public:
    explicit Figure(std::shared_ptr<const Program> program, std::uint32_t seed = 0);

    Animator animator;
    // From the camera, m; below 0: nobody sees it now (its time goes, its
    // bones rest).
    float distance = 0.0f;
    // Time that went by while nobody updated it, s: the next update has it too.
    float missed = 0.0f;

    // Turns of joints beside the graph's (a head to where one looks), in the
    // model's space, laid on when the pose is done.
    struct Turn {
        std::uint16_t joint = 0;
        glm::quat by{1.0f, 0.0f, 0.0f, 0.0f};
    };
    std::vector<Turn> turns;

    // What the bones do to the vertices tied to them, now and as they were
    // drawn a frame ago (the motion of what moves); as the rig's bones.
    [[nodiscard]] std::span<const Matrix34> bones() const noexcept { return bones_; }
    [[nodiscard]] std::span<const Matrix34> bones_before() const noexcept { return moved_ ? std::span<const Matrix34>(before_) : std::span<const Matrix34>(bones_); }
    // Whether the last update moved them.
    [[nodiscard]] bool moved() const noexcept { return moved_; }
    // Another number for another pose, never 0 nor 1.
    [[nodiscard]] std::uint64_t stamp() const noexcept { return stamp_; }
    // A joint in the model's space as the last pose had it.
    [[nodiscard]] Matrix34 joint(std::string_view name) const noexcept;
    // The next update does its bones whatever its distance is.
    void at_once() noexcept { waited_ = 1e9f; }

    // Another graph (hot reload), or another rig with it.
    void change(std::shared_ptr<const Program> program);

private:
    friend void update(std::span<Figure* const>, float, const std::function<void(std::size_t, const std::function<void(std::size_t, std::size_t)>&)>&);
    void step(float seconds);
    void place();

    std::vector<Matrix34> joints_, bones_, before_;
    float waited_ = 1e9f; // s since its bones were done
    std::uint64_t stamp_ = 0;
    bool moved_ = false;
};

// How long the bones of one so far away may stay as they are, s.
[[nodiscard]] float rest_between_poses(float distance) noexcept;

// Runs `work(from, to)` over 0..count in pieces, on some threads or on one,
// and comes back when all are done.
using Spread = std::function<void(std::size_t count, const std::function<void(std::size_t from, std::size_t to)>& work)>;

void update(std::span<Figure* const> figures, float seconds, const Spread& spread = {});

} // namespace openrts::anim
