// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Somebody playing an animation graph: the parameters as they are set, the
// states as they are, the pose at this moment. One belongs to one thread at
// a time; different ones may run at once (crowd.hpp).

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/anim/pose.hpp>
#include <openrts/anim/program.hpp>

namespace openrts::anim {

class Animator {
public:
    // `seed`: what is by chance in the graph is this one's own.
    explicit Animator(std::shared_ptr<const Program> program, std::uint32_t seed = 0);

    [[nodiscard]] const Program& program() const noexcept { return *program_; }
    [[nodiscard]] const std::shared_ptr<const Program>& shared_program() const noexcept { return program_; }
    // Another graph in its place (the file was changed): the parameters by
    // name and the states by path stay as they are where it has them.
    void change(std::shared_ptr<const Program> program);

    // A bool is 0 or 1. False: the graph has no such parameter (or it is a
    // trigger).
    bool set(std::string_view parameter, float value) noexcept;
    void set(std::uint32_t parameter, float value) noexcept;
    [[nodiscard]] float value(std::string_view parameter) const noexcept;
    // A trigger pulled: it waits for the transition that takes it.
    bool fire(std::string_view trigger) noexcept;
    bool forget(std::string_view trigger) noexcept;

    // Time goes on, by at most 1 s at once.
    void update(float seconds);

    // What the clips' events and the states said since they were taken last.
    struct Fired {
        std::string name;
        std::uint32_t node = 0; // of the program, whose it is
    };
    [[nodiscard]] std::vector<Fired> take_events() noexcept { return std::exchange(events_, {}); }
    [[nodiscard]] bool has_events() const noexcept { return !events_.empty(); }

    // The state a machine is in ("walk"); "" when there is no such machine.
    // With no path the first machine of the graph.
    [[nodiscard]] std::string_view state(std::string_view machine = {}) const noexcept;
    // How far it is on the way to that state, 0..1 (1: it is there).
    [[nodiscard]] float share(std::string_view machine = {}) const noexcept;
    // How far a node is in its clip, 0..1.
    [[nodiscard]] float phase(std::string_view node) const noexcept;

    // What plays now, as the program's nodes: for who shows the graph.
    struct Playing {
        float weight = 0.0f;   // its share of its layer, times the layer's weight, 0..1
        float phase = -1.0f;   // how far it is in its clip or its common step; below 0: it has none
        bool current = false;  // the state its machine is in or goes to
        std::uint32_t link = none; // a machine's: the document's link it goes along; none: it is there, or went without one
        float share = 1.0f;    // and how far along it, 0..1
    };
    [[nodiscard]] std::vector<Playing> playing() const;
    // The state at a path made the current one, at once and whatever the
    // transitions say; each machine on the way to it too. False: no machine
    // has it.
    bool go(std::string_view path);

    // The pose now; `out` as the skeleton's joints.
    void pose(std::span<Transform> out);
    // A curve of the clips as the last pose() mixed it; 0: nobody plays one.
    [[nodiscard]] float curve(std::string_view name) const noexcept;

private:
    static constexpr std::uint32_t none = Program::none;
    static constexpr std::uint32_t held = Program::none - 1; // a pose kept as it was

    struct State {
        bool running = false;
        float phase = 0.0f;
        float turns = 0.0f; // played since it began
        float pace = 1.0f;  // a clip's own, by chance
        glm::vec2 at{0.0f}; // a blend's parameters as it follows them
        // A machine's: the child it is in or goes to, the one it leaves.
        std::uint32_t now = none, was = none;
        float time = 0.0f, length = 0.0f; // of the transition
        bool smooth = true, sync = false;
        Program::Transition::Interrupt interrupt = Program::Transition::Interrupt::any;
        std::uint32_t link = none; // Program::Transition::link of the last one
    };
    struct Pace {
        float period = 1.0f; // s a turn
        float stride = 0.0f; // m a turn
    };

    [[nodiscard]] float chance() noexcept; // 0..1
    void begin(std::uint32_t node);
    void enter(std::uint32_t machine, std::uint32_t child, float time, bool smooth, bool sync, Program::Transition::Interrupt interrupt, bool loud);
    void advance(std::uint32_t node, float seconds, bool loud);
    void turn(std::uint32_t node, float turns, bool loud); // its phase on by that much
    void set_phase(std::uint32_t node, float phase) noexcept;
    [[nodiscard]] bool has_phase(std::uint32_t node) const noexcept;
    [[nodiscard]] float turns_of(std::uint32_t node) const noexcept;
    [[nodiscard]] Pace pace(std::uint32_t node) const noexcept;
    [[nodiscard]] float number(const Program::Number& n) const noexcept;
    [[nodiscard]] float share_of(const State& state) const noexcept;
    std::size_t weights(std::uint32_t node, std::span<float> out) const noexcept; // the heaviest one
    void transitions(std::uint32_t machine, bool loud);
    void next_by_chance(std::uint32_t node, bool loud);
    void say(const std::string& event, std::uint32_t node, bool loud);
    void evaluate(std::uint32_t node, std::span<Transform> out, std::size_t depth, float weight);
    void played(std::uint32_t node, float weight, std::vector<Playing>& out) const;
    [[nodiscard]] std::uint32_t machine(std::string_view path) const noexcept;

    std::shared_ptr<const Program> program_;
    std::vector<float> values_;
    std::vector<State> states_;                                // as the program's nodes
    std::vector<float> layer_weights_;                         // as the layers; below 0: not begun
    std::vector<std::pair<std::uint32_t, Pose>> kept_;         // the poses broken off transitions go from, by machine
    std::vector<float> curves_;
    std::vector<Fired> events_;
    std::uint32_t random_ = 1;
};

} // namespace openrts::anim
