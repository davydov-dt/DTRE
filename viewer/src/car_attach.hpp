// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The models standing on a car's points (formats::CarAttach) as the game
// and the Studio draw them: where a point of a node of the car's model is
// while the node moves.

#include <cstdint>
#include <span>
#include <string_view>

#include <glm/glm.hpp>

#include <openrts/assets/model.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/editor/car_eye.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/renderer/model_renderer.hpp>

namespace openrts::viewer {

// -1: the point is the car's, or the model has no such node (then too).
[[nodiscard]] inline std::int32_t attach_node(const assets::Model& rig, const std::string_view name) {
    if (name.empty()) return -1;
    const auto wanted = core::fold_case(name);
    for (std::size_t i = 0; i < rig.nodes.size(); ++i)
        if (core::fold_case(rig.nodes[i].name) == wanted) return static_cast<std::int32_t>(i);
    return -1;
}

// A node's place in the car, its model posed by `adjustments` as the model
// renderer poses it (ModelRenderer::submit).
[[nodiscard]] inline glm::mat4 node_pose(const assets::Model& model, const std::int32_t node,
                                         const std::span<const renderer::NodeAdjustment> adjustments) {
    const auto* rig = &model;
    const auto matrix = [](const assets::NodeMatrix& m) {
        const auto* v = m.values;
        return glm::mat4{{v[0], v[1], v[2], 0.0f}, {v[3], v[4], v[5], 0.0f}, {v[6], v[7], v[8], 0.0f}, {v[9], v[10], v[11], 1.0f}};
    };
    glm::mat4 pose{1.0f};
    std::size_t guard = 0;
    for (auto at = node; at >= 0 && static_cast<std::size_t>(at) < rig->nodes.size() && guard++ <= rig->nodes.size();) {
        const auto m = static_cast<std::size_t>(at);
        auto local = matrix(rig->nodes[m]);
        for (const auto& adjustment : adjustments) {
            if (adjustment.matrix != at) continue;
            if (adjustment.frame >= 0.0f && !rig->animations.empty()) local = matrix(assets::animate_node(*rig, 0, m, adjustment.frame));
            local *= adjustment.local;
        }
        pose = local * pose;
        at = m < rig->parents.size() ? rig->parents[m] : -1;
    }
    return pose;
}

// Where the point stands in the car, its model posed so.
[[nodiscard]] inline glm::mat4 attach_place(const formats::CarPlace& place, const assets::Model* rig, const std::int32_t node,
                                            const std::span<const renderer::NodeAdjustment> adjustments) {
    const auto own = editor::car_place_matrix(place);
    if (!rig || node < 0 || static_cast<std::size_t>(node) >= rig->nodes.size()) return own;
    return editor::attach_frame(node_pose(*rig, node, adjustments)) * own;
}

} // namespace openrts::viewer
