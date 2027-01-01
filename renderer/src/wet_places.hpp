// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The wet surfaces' passes (wet_places.hpp): SceneEffects'. The shelters' map
// from above when due, and how wet each pixel's place is from the camera's
// depth (effects/wet_mask.wgsl).

#ifdef OPENRTS_HAS_WGPU
#include <cstdint>
#include <functional>
#include <memory>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <webgpu/webgpu.h>

#include <openrts/renderer/ground_mist.hpp>
#include <openrts/renderer/wet_places.hpp>

namespace openrts::renderer::detail {

class WetPlaces {
public:
    using CoverDraw = std::function<void(WGPURenderPassEncoder, const glm::mat4& view_projection)>;

    struct Frame {
        SceneWet wet;
        glm::mat4 view_projection{1.0f};
        glm::vec3 eye{};
        float night = 0.0f; // 0 by day .. 1: the lamps in the puddles are streaks
        glm::dvec3 origin{0.0}; // the space's origin in the route (m)
        std::shared_ptr<const GroundMistMap> ground;
        // The room the eye is in: dry.
        bool in_room = false;
        glm::mat4 to_room{1.0f};
        glm::vec3 room_lower{}, room_upper{};
    };

    explicit WetPlaces(WGPUDevice device);
    ~WetPlaces();
    WetPlaces(const WetPlaces&) = delete;
    WetPlaces& operator=(const WetPlaces&) = delete;
    [[nodiscard]] bool ready() const noexcept;

    // The image at the frame's size; false: none (it could not be made).
    [[nodiscard]] bool resize(std::uint32_t width, std::uint32_t height);
    void release_image();
    [[nodiscard]] WGPUTextureView image() const noexcept;

    // Whether the shelters' map is to be drawn this frame (asked once a
    // frame, `now` s of any clock that runs on).
    [[nodiscard]] bool plan_cover(const glm::vec3& eye, const glm::dvec3& origin, double now);
    // This frame's numbers, on the frame's own thread; then record(), which
    // may be on another.
    void prepare(const Frame& frame);
    // The map when plan_cover() asked for it, then the image from `depth`.
    void record(WGPUCommandEncoder encoder, WGPUTextureView depth, const CoverDraw& draw);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer::detail
#endif
