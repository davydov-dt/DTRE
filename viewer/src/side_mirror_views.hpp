// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The trains' side mirrors in the frame (docs/experimental-effects.md, "Side
// mirrors"): the scene seen in each drawn into its own image and submitted
// before anything of the frame is. So all the frame writes (the models'
// numbers, the ground's, the sky's) it writes after them, and what it keeps
// for the next one (the temporal AA, the motion, the exposure, the light in
// the air, the rays' cells, what stood in front) never sees them. Their
// shadows and their sky's light are the last frame's.

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <webgpu/webgpu.h>

#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/side_mirrors.hpp>

#include "viewer_scene.hpp"

namespace openrts::viewer {

class SideMirrorViews {
public:
    // The frame's view, as it is about to be drawn.
    struct Frame {
        ViewerScene& scene;
        renderer::ModelRenderer& renderer;
        renderer::SceneEffects& effects;
        const SceneEnvironment& environment;
        renderer::SideMirrorQuality quality = renderer::SideMirrorQuality::off;
        glm::mat4 view{1.0f}, projection{1.0f}; // without a jitter
        glm::vec3 eye{};
        float far_plane{};
        float height{}; // pixels
        bool cull_ranges = false;
        bool thin_wires = false;
        bool both_eyes = false; // VR: drawn for each of them, none waits its turn
        renderer::TaskPool* pool = nullptr;
    };

    SideMirrorViews(WGPUDevice device, WGPUTextureFormat format) : device_(device), format_(format) {}

    // The mirrors chosen drawn anew, two a frame at most, each submitted.
    void draw(const Frame& frame);
    // In the main pass, after what is solid.
    void lay_on(WGPURenderPassEncoder pass, const glm::mat4& view_projection, const glm::vec3& eye);
    // In the temporal AA's mask; false: none there.
    bool mask(WGPURenderPassEncoder pass);

private:
    [[nodiscard]] bool draw_one(const Frame& frame, const renderer::MirrorGlass& glass, const renderer::MirrorView& seen, std::size_t image, float pixels,
                                const renderer::SideMirrorLimits& limits);

    WGPUDevice device_;
    WGPUTextureFormat format_;
    std::unique_ptr<renderer::SideMirrors> mirrors_; // made when one is first seen
    renderer::MirrorTurns turns_;
    // The part of the plane in each image, as it was drawn; none: not drawn.
    std::array<std::optional<std::pair<glm::vec2, glm::vec2>>, renderer::side_mirror_images> windows_{};
    std::array<std::pair<std::uint32_t, std::uint32_t>, renderer::side_mirror_images> sizes_{}; // the images', pixels
    std::optional<formats::RoutePosition> origin_; // the space's, in the last frame
};

} // namespace openrts::viewer
