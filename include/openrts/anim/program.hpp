// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// An animation graph made ready to run: a document (graph/document.hpp)
// checked by the schema and bound to a rig, its names turned into numbers.
// Shared by everybody who plays it; what each of them is at is an
// Animator's.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/anim/clip.hpp>
#include <openrts/anim/pose.hpp>
#include <openrts/anim/skeleton.hpp>
#include <openrts/graph/condition.hpp>
#include <openrts/graph/document.hpp>

namespace openrts::anim {

struct Program {
    static constexpr std::uint32_t none = 0xFFFFFFFFu;
    static constexpr std::size_t most_blended = 64; // nodes of one blend

    // A number of the graph, or a parameter's value.
    struct Number {
        float value = 0.0f;
        std::uint32_t parameter = none;
    };

    struct Child {
        std::uint32_t node = none;
        glm::vec2 at{0.0f};     // a blend's
        float chance = 1.0f;    // a random one's
        float turns = 1.0f;
        std::string enter, exit; // a state's events
        bool in_step = false;   // a blend's: goes by its common phase
    };

    struct Condition {
        std::uint32_t parameter = 0;
        graph::Comparison is = graph::Comparison::is_set;
        double value = 0.0;
    };

    struct Transition {
        std::uint32_t from = none; // a child; none: from any
        std::uint32_t to = 0;
        std::vector<Condition> when;
        float after = -1.0f; // turns of the state played; below 0: at any time
        float time = 0.2f;   // s
        bool smooth = true;
        bool sync = false;
        enum class Interrupt : std::uint8_t { any, forced, never } interrupt = Interrupt::any;
        std::uint32_t link = none; // its place among the document's links there
    };

    struct Node {
        enum class Kind : std::uint8_t { clip, blend1d, blend2d, machine, random } kind = Kind::clip;
        std::string path; // "body/walk"
        // A clip's.
        std::shared_ptr<const Clip> clip;
        std::vector<std::uint32_t> curves; // of the clip's curves: which of the program's
        bool loop = true;
        bool scatter = false;
        float start = 0.0f;
        float spread = 0.0f;
        Number speed{1.0f, none};
        // A clip's and a blend's: the parameter with the speed over the ground.
        std::uint32_t ground_speed = none;
        // A blend's.
        std::uint32_t x = none, y = none;
        float smooth = 0.0f;
        bool in_step = false;
        // A machine's.
        std::uint32_t begin = 0; // a child
        std::vector<Transition> transitions;
        // A random one's crossfade, s.
        float fade = 0.4f;
        std::vector<Child> children;
    };

    struct Layer {
        std::uint32_t node = 0;
        bool additive = false;
        Number weight{1.0f, none};
        float fade = 0.0f;
        std::vector<float> mask; // as the joints; empty: all of them
    };

    struct Parameter {
        std::string name;
        graph::ParameterType type = graph::ParameterType::real;
        float otherwise = 0.0f;
        std::optional<float> min, max;
    };

    std::shared_ptr<const Rig> rig;
    Pose rest;
    std::vector<Parameter> parameters;
    std::vector<std::string> curves; // the names of the clips' curves
    std::vector<Node> nodes;
    std::vector<Layer> layers;
    std::size_t poses = 0; // how many a pose of it needs at once

    [[nodiscard]] std::uint32_t parameter(std::string_view name) const noexcept;
    [[nodiscard]] std::uint32_t node(std::string_view path) const noexcept;
};

// Null with errors among the messages. A clip the rig does not have is an
// error naming those it has.
[[nodiscard]] std::shared_ptr<const Program> make_program(const graph::Document& document, std::shared_ptr<const Rig> rig, std::vector<graph::Message>& messages);

// A graph of one clip, for a model with clips and no graph of its own.
[[nodiscard]] std::shared_ptr<const Program> play_one(std::shared_ptr<const Rig> rig, std::shared_ptr<const Clip> clip);

} // namespace openrts::anim
