// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "player_figures.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include "net_session.hpp"
#include "train_view.hpp"

namespace openrts::viewer {

namespace {

constexpr float pi = 3.14159265f;
constexpr float range = 300.0f;      // farther a person is a few pixels
constexpr float own_head = 0.45f;    // nearer our eye another's head is in our own
constexpr float goes_from = 0.25f;   // slower it stands, m/s
constexpr float fastest = 12.0f;     // its legs go no faster, m/s
constexpr float seat_eye = 0.81f;    // the eye over the seat (Engineer: engineer.Height1)
constexpr float head_only = 0.9f;    // so far the head turns alone, the body stays, rad
constexpr float turns_by = 3.2f;     // the body's turn, rad/s

[[nodiscard]] float angle_between(const float from, const float to) { return std::remainder(to - from, 2.0f * pi); }

// The head to where one looks, the neck and the chest with it.
void look(AnimatedFigure& figure, const float yaw) {
    auto& turns = figure.body.turns;
    turns.clear();
    if (std::abs(yaw) < 0.005f) return;
    const auto& rig = *figure.body.animator.program().rig;
    constexpr std::array<std::pair<std::string_view, float>, 3> share{{{"chest", 0.22f}, {"neck", 0.33f}, {"head", 0.45f}}};
    for (const auto& [name, part] : share)
        if (const auto joint = rig.joint(name); joint >= 0)
            turns.push_back({.joint = static_cast<std::uint16_t>(joint), .by = glm::angleAxis(yaw * part, glm::vec3{0.0f, 1.0f, 0.0f})});
}

} // namespace

void PlayerFigures::submit(const NetSession& net, const TrainView* trains, const formats::RoutePosition& origin, const bool winter,
                           renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const renderer::Frustum* frustum, const glm::vec3& eye,
                           renderer::TaskPool* pool) {
    drawn_ = 0;
    const auto figures = net.figures();
    if (figures.empty()) {
        players_.clear();
        return;
    }
    using Stance = net::v2::PlayerBody::Stance;
    drawing_.clear();
    due_.clear();
    const auto frame = figures_.frame();
    for (const auto& figure : figures) {
        const auto& body = figure.shown.body;
        const bool seated = body.stance == Stance::seated;
        // Where: the car as it is drawn, or the ground.
        glm::mat4 place{1.0f};
        if (figure.key != 0) {
            const auto car = trains ? trains->drawn_car(figure.key) : std::nullopt;
            if (!car) continue;
            place = glm::translate(*car, glm::vec3{body.x, body.y, body.z});
        } else {
            place = glm::translate(place, glm::vec3{static_cast<float>((body.tile_x - origin.tile_x) * 2048.0 + body.x - origin.x),
                                                    static_cast<float>(body.y - origin.y),
                                                    static_cast<float>((body.tile_z - origin.tile_z) * 2048.0 + body.z - origin.z)});
        }

        auto [it, fresh] = players_.try_emplace(figure.user);
        auto& player = it->second;
        const auto went = fresh ? std::nullopt : net::way_between(player.last, body);
        if (!went || *went > 3.0 || player.last.stance != body.stance) player.turned = body.heading;
        float speed = seated ? 0.0f : (std::min)(static_cast<float>(figure.shown.speed), fastest);
        if (player.frame != frame) {
            const float seconds = figures_.seconds();
            const bool goes = speed > goes_from;
            float towards = body.heading;
            if (goes && went && *went > 1e-4) {
                // The legs go the way it goes, backwards when it looks back
                // from there; the head looks where the player does.
                const double dx = (figure.key == 0 ? (body.tile_x - player.last.tile_x) * 2048.0 : 0.0) + body.x - player.last.x;
                const double dz = (figure.key == 0 ? (body.tile_z - player.last.tile_z) * 2048.0 : 0.0) + body.z - player.last.z;
                float way = static_cast<float>(std::atan2(dx, dz));
                if (std::abs(angle_between(body.heading, way)) > 0.6f * pi) {
                    way += pi;
                    speed = -speed;
                }
                towards = way;
            }
            const float off = angle_between(player.turned, towards);
            if (goes) player.turning = false;
            else if (std::abs(off) > head_only) player.turning = true;
            else if (std::abs(off) < 0.06f) player.turning = false;
            if (seated) player.turned = body.heading;
            else if (goes || player.turning) player.turned += std::clamp(off, -turns_by * seconds, turns_by * seconds);
            player.last = body;
            player.frame = frame;
            if (player.figure) {
                auto& animator = player.figure->body.animator;
                animator.set("goes", goes || player.turning ? 1.0f : 0.0f);
                if (goes) animator.set("speed", speed);
                else if (player.turning) animator.set("speed", 0.5f); // steps on the spot
                look(*player.figure, seated ? 0.0f : std::clamp(angle_between(player.turned, body.heading), -1.35f, 1.35f));
            }
        }
        place = glm::rotate(place, player.turned, glm::vec3{0.0f, 1.0f, 0.0f});

        const glm::vec3 at{place[3]};
        const float far = glm::distance(at, eye);
        if (far > range) continue;
        // At the desk the coat is off.
        const auto* who = &models_.ask(seated ? "driver_sit" : winter ? "driver_winter" : "driver");
        if (player.who != who) {
            player.who = who;
            player.figure.reset();
        }
        auto* model = PersonModels::model(library, *who);
        if (!model) continue;
        // Its eye where the player's is: over the seat.
        if (seated) place = glm::translate(place, glm::vec3{0.0f, seat_eye - who->eye.y, -who->eye.z});
        const bool in_view = !frustum || frustum->intersects_sphere(at + glm::vec3{0.0f, 0.9f, 0.0f}, 1.2f);
        if (!in_view && far >= 40.0f) continue;
        if (glm::distance(glm::vec3{place * glm::vec4{who->eye, 1.0f}}, eye) < own_head) continue;
        if (!player.figure && model->skeleton() && !who->graph.empty()) player.figure = figures_.make(who->graph, model->skeleton(), figure.user * 2654435761u);
        if (player.figure) {
            player.figure->body.distance = far;
            due_.push_back(player.figure.get());
        }
        drawing_.push_back({.model = model, .figure = player.figure.get(), .place = place, .shadow_only = !in_view});
    }
    std::erase_if(players_, [&](const auto& entry) { return entry.second.frame != frame; });
    figures_.work_out(due_, pool);
    for (const auto& one : drawing_) {
        if (one.figure) figures_.submit(renderer, *one.model, *one.figure, one.place, false, one.shadow_only);
        else if (one.shadow_only) renderer.submit_shadow_caster(*one.model, one.place);
        else renderer.submit(*one.model, one.place);
        if (!one.shadow_only) ++drawn_;
    }
}

} // namespace openrts::viewer
