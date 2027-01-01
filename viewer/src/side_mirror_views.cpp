// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "side_mirror_views.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <vector>

#include <glm/common.hpp>
#include <glm/exponential.hpp>

#include <openrts/core/profile.hpp>
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include <openrts/renderer/thin_wires.hpp>
#include <openrts/renderer/webgpu_context.hpp>

namespace openrts::viewer {

namespace {

[[nodiscard]] bool same_place(const std::optional<formats::RoutePosition>& a, const std::optional<formats::RoutePosition>& b) {
    if (!a || !b) return a.has_value() == b.has_value();
    return a->tile_x == b->tile_x && a->tile_z == b->tile_z && a->x == b->x && a->y == b->y && a->z == b->z;
}

} // namespace

void SideMirrorViews::draw(const Frame& frame) {
    OPENRTS_ZONE("side mirrors");
    if (mirrors_) mirrors_->show({});
    const auto limits = renderer::side_mirror_limits(frame.quality);
    const bool on = limits.in_a_frame > 0;
    frame.scene.show_side_mirrors(on);
    // The space moved since the last frame: its shadow maps lie elsewhere.
    const auto origin = frame.scene.origin();
    const bool moved = !same_place(origin, std::exchange(origin_, origin));
    if (!on) return;
    const auto glasses = frame.scene.side_mirrors(frame.eye, limits.distance);
    if (glasses.empty()) return;
    const float pixels_at_metre = frame.height * 0.5f * std::fabs(frame.projection[1][1]);
    auto chosen = renderer::choose_mirrors(glasses, frame.eye, frame.projection * frame.view, pixels_at_metre, limits);
    if (frame.both_eyes && chosen.size() > limits.in_a_frame) chosen.resize(limits.in_a_frame);
    std::vector<std::optional<renderer::MirrorView>> seen;
    std::erase_if(chosen, [&](const renderer::MirrorChoice& one) {
        auto view = renderer::mirror_view(glasses[one.glass], frame.eye, frame.far_plane);
        if (!view) return true;
        seen.push_back(std::move(view));
        return false;
    });
    if (chosen.empty()) return;
    if (!mirrors_) mirrors_ = std::make_unique<renderer::SideMirrors>(device_, format_);
    if (!mirrors_->ready()) return;
    if (!moved) {
        for (const auto& turn : turns_.next(chosen, glasses, limits.in_a_frame)) {
            const auto& one = chosen[turn.choice];
            const auto& view = *seen[turn.choice];
            windows_[turn.image].reset();
            if (draw_one(frame, glasses[one.glass], view, turn.image, one.pixels, limits)) windows_[turn.image].emplace(view.window.low, view.window.high);
        }
    }
    std::vector<renderer::SideMirrors::Shown> shown;
    for (std::size_t k = 0; k < chosen.size(); ++k) {
        const auto& glass = glasses[chosen[k].glass];
        const auto image = turns_.image_of(glass.id);
        if (!image || !windows_[*image]) continue;
        // One waiting its turn: its image as drawn, where the mirror is now.
        auto window = seen[k]->window;
        std::tie(window.low, window.high) = *windows_[*image];
        shown.push_back({.points = glass.points, .normal = glass.normal, .window = window, .image = *image, .share = chosen[k].share});
    }
    mirrors_->show(std::move(shown));
}

bool SideMirrorViews::draw_one(const Frame& frame, const renderer::MirrorGlass& glass, const renderer::MirrorView& seen, const std::size_t image,
                               const float pixels, const renderer::SideMirrorLimits& limits) {
    auto& models = frame.renderer;
    const auto size = seen.window.high - seen.window.low;
    const auto side = renderer::mirror_image_side(pixels, limits);
    // The glass's shape, in the sixteenths of the side.
    const auto part = [&](const float length) {
        return (std::max)(side / 4u, static_cast<std::uint32_t>(std::ceil(length / (std::max)(size.x, size.y) * 16.0f)) * side / 16u);
    };
    // One a little larger than asked is kept: not made anew at every step.
    const auto kept = [](const std::uint32_t had, const std::uint32_t wanted) { return had >= wanted && had <= wanted + wanted / 2 ? had : wanted; };
    auto& [width, height] = sizes_[image];
    width = kept(width, part(size.x));
    height = kept(height, part(size.y));
    const FrameView view{
        .eye = seen.eye,
        .view = seen.view,
        .projection = seen.projection,
        .vertical_fov = 2.0f * std::atan(1.0f / seen.projection[1][1]),
        .aspect = seen.projection[1][1] / seen.projection[0][0],
        .viewport_height = static_cast<float>(height),
        .viewport_width = static_cast<float>(width),
        .effects = frame.effects.second_view(),
        .pool = frame.pool,
    };
    models.set_stochastic_alpha(false, 0, false);
    models.set_texture_lod_bias(0.0f);
    models.set_thin_wires(frame.thin_wires ? renderer::thin_wire_half_width(seen.projection[1][1], view.viewport_height) : 0.0f);
    models.set_effects(view.effects, frame.effects.ordinary());
    models.set_depth_passes(false);
    models.set_pick(false);
    models.begin_frame({
        .view_projection = view.projection * view.view,
        .camera_position = view.eye,
        .lighting = frame.environment.lighting,
        .cull_ranges = frame.cull_ranges,
        .second_view = true,
    });
    frame.scene.submit_mirror(models, view, glass.id, limits.draw_distance);
    models.set_room(std::nullopt);
    models.prepare();
    const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
    if (!encoder) return false;
    const auto& sky = frame.environment.clear_colour;
    const auto pass = mirrors_->begin(encoder, image, width, height,
                                      renderer::frame_linear() ? glm::vec4{glm::pow((glm::max)(glm::vec3{sky}, glm::vec3{0.0f}), glm::vec3{2.2f}), sky.a} : sky);
    if (!pass) {
        wgpuCommandEncoderRelease(encoder);
        return false;
    }
    frame.scene.draw_mirror(pass, models, view);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    const auto commands = renderer::finish_commands(encoder);
    wgpuCommandEncoderRelease(encoder);
    if (!commands) return false;
    const auto queue = wgpuDeviceGetQueue(device_);
    wgpuQueueSubmit(queue, 1, &commands);
    wgpuQueueRelease(queue);
    wgpuCommandBufferRelease(commands);
    return true;
}

void SideMirrorViews::lay_on(const WGPURenderPassEncoder pass, const glm::mat4& view_projection, const glm::vec3& eye) {
    if (mirrors_ && mirrors_->any()) mirrors_->render(pass, view_projection, eye);
}

bool SideMirrorViews::mask(const WGPURenderPassEncoder pass) {
    return mirrors_ && mirrors_->render_mask(pass);
}

} // namespace openrts::viewer
