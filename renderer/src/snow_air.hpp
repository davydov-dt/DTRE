// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The air round the eye and the snow's shelters on the GPU (snow_wind.hpp,
// renderer::snow_wind_volume): WeatherParticleRenderer's. The shelters' map:
// the still world drawn from above into a depth map (ModelRenderer::cover_slot,
// the caller's draw), opened into heights (snow_cover.wgsl). The air: a
// volume of cells round the eye that wraps as it moves, solved each frame
// (wind_volume.wgsl): the weather's wind pulled towards, still under the
// shelters, moved with the trains' cars and dragged along near them, carried
// by itself, its pressure taking out what gathers or thins.

#ifdef OPENRTS_HAS_WGPU
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <webgpu/webgpu.h>

#include <openrts/renderer/moving_cars.hpp>
#include <openrts/renderer/snow_wind.hpp>

namespace openrts::renderer::detail {

class SnowAir {
public:
    // Draws the still world's depth from above with this view-projection
    // into the pass (a shadow pass: the nearest kept, cleared to 1).
    using CoverDraw = std::function<void(WGPURenderPassEncoder, const glm::mat4& view_projection)>;

    // One frame's air. World here: the scene's place plus the origin's
    // shift (WeatherParticles::origin_shift): the same from frame to frame.
    struct Step {
        glm::dvec3 eye_world{0.0};
        glm::dvec3 origin_shift{0.0};
        glm::vec3 wind{0.0f}; // m/s at 10 m
        float dt = 0.0f;      // s since the last
        double time = 0.0;    // the weather's clock
        glm::vec4 large{0.0f}; // xyz where the large eddies are carried (m, within 64), w their speed
        glm::vec4 gusts{0.0f}; // xyz the gusts', w how strong
        std::span<const MovingCar> cars;
    };

    SnowAir(WGPUDevice device, WGPUTextureView noise, WGPUSampler sampler);
    ~SnowAir();
    SnowAir(const SnowAir&) = delete;
    SnowAir& operator=(const SnowAir&) = delete;

    [[nodiscard]] bool ready() const noexcept;

    // The shelters' map: whether to draw it again for the eye (world) now;
    // how far round the eye its casters reach (m).
    [[nodiscard]] bool cover_due(const glm::dvec3& eye_world, float reach, double now) const;
    [[nodiscard]] static float cover_range(float reach) noexcept;
    void draw_cover(WGPUCommandEncoder encoder, const glm::dvec3& eye_world, const glm::dvec3& origin_shift, float reach, double now,
                    const CoverDraw& draw);
    // The air this frame (after draw_cover, before the flakes' pass).
    void solve(WGPUCommandEncoder encoder, const Step& step);

    // For the flakes' pass: the air (rgba16float, xyz m/s, w 1 under a
    // shelter, 2 in a car), the shelters' heights (f32 a texel).
    [[nodiscard]] WGPUTextureView air() const noexcept;
    [[nodiscard]] WGPUBuffer cover_heights() const noexcept;
    [[nodiscard]] static std::uint64_t cover_bytes() noexcept;
    // Where they are for the scene now (none: w 0): the map's centre (x, z),
    // half its side, its texels; its heights to the scene's; the volume's
    // lowest corner and its cell; its lowest cell modulo the cells.
    [[nodiscard]] glm::vec4 cover_place(const glm::dvec3& origin_shift) const;
    [[nodiscard]] float cover_dy(const glm::dvec3& origin_shift) const;
    [[nodiscard]] glm::vec4 volume_low(const glm::dvec3& origin_shift) const;
    [[nodiscard]] glm::vec4 volume_lmod() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer::detail
#endif
