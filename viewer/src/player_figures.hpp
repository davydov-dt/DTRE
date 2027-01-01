// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The network's other players drawn as people (docs/net.md, player_body): on
// the ground, walking, in a cab, on a car's steps. The figure is openRTS's
// own (packs/people): a driver, in winter in a coat; at the desk the coat is
// off. It stands, breathes, sets off and stops, steps as fast as it goes; the
// head goes first to where the player looks (docs/animation.md). Who has no
// figure (the free camera, an older openRTS) has a name alone.

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/net/player_figures.hpp>
#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/task_pool.hpp>

#include "animated_figures.hpp"
#include "person_models.hpp"

namespace openrts::viewer {

class NetSession;
class TrainView;

class PlayerFigures {
public:
    PlayerFigures(PersonModels& models, AnimatedFigures& figures) : models_(models), figures_(figures) {}

    // `eye`: ours; a figure whose head is there would shut the view: not drawn.
    void submit(const NetSession& net, const TrainView* trains, const formats::RoutePosition& origin, bool winter, renderer::ModelRenderer& renderer,
                renderer::ModelLibrary& library, const renderer::Frustum* frustum, const glm::vec3& eye, renderer::TaskPool* pool);
    [[nodiscard]] std::size_t drawn() const noexcept { return drawn_; }

private:
    struct Player {
        net::v2::PlayerBody last;
        const PersonModels::Person* who = nullptr;
        std::shared_ptr<AnimatedFigure> figure;
        std::uint64_t frame = 0; // AnimatedFigures::frame() it was seen in
        float turned = 0.0f;     // where the body faces: the head goes there first
        bool turning = false;    // on the spot, stepping
    };
    // This frame's.
    struct Drawn {
        renderer::RenderModel* model = nullptr;
        AnimatedFigure* figure = nullptr;
        glm::mat4 place{1.0f};
        bool shadow_only = false;
    };

    PersonModels& models_;
    AnimatedFigures& figures_;
    std::unordered_map<std::uint32_t, Player> players_;
    std::vector<Drawn> drawing_;
    std::vector<AnimatedFigure*> due_;
    std::size_t drawn_ = 0;
};

} // namespace openrts::viewer
