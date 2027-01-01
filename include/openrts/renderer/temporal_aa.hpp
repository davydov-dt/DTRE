// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_WGPU
#include <cstdint>
#include <memory>

#include <glm/vec2.hpp>

#include <webgpu/webgpu.h>

namespace openrts::renderer {

// The frame as the temporal AA takes it.
struct TemporalAAFrame {
    std::uint32_t width = 0, height = 0; // the output's (the history's)
    // The scene's (its depth's and motion's), smaller when upscaling (TAAU;
    // 0: the output's), and this frame's jitter in its pixels.
    std::uint32_t input_width = 0, input_height = 0;
    glm::vec2 jitter{0.0f};
    // What to show (the panel's preview): 0 the result, 1 the motion (and
    // the trains), 2 the depth it reads, 3 the history alone, 4 how much of
    // the history the clip let go.
    int view = 0;
    // reactive_target() was drawn into this frame: where it is set the
    // pixel is taken from this frame over the history (the rain).
    bool reactive = false;
    // The tone curve's exposure (1: none, the frame shown as drawn) and the
    // auto exposure's state (AutoExposure::state; null: none): the history
    // blended in the light as shown.
    float exposure = 1.0f;
    WGPUBuffer exposure_state = nullptr;
};

// Temporal anti-aliasing over the resolved HDR frame (openRTS's own; over
// MSAA, which stays for alpha to coverage): each frame drawn a sub-pixel
// apart (MotionVectors::jitter), blended with the frames before it, found
// where they were by the motion vectors (MotionVectors), the history
// clipped to the pixel's neighbours' colours.
class TemporalAA {
public:
    explicit TemporalAA(WGPUDevice device);
    ~TemporalAA();
    TemporalAA(const TemporalAA&) = delete;
    TemporalAA& operator=(const TemporalAA&) = delete;

    [[nodiscard]] bool ready() const noexcept;
    // The next frame takes no history (a cut).
    void reset() noexcept;
    // Blends `scene` (the frame's HDR, resolved) with the history into a
    // texture of its own and returns its view (the frame to tone map);
    // `scene` itself when it cannot (no depth or motion).
    [[nodiscard]] WGPUTextureView resolve(WGPUCommandEncoder encoder, WGPUTextureView scene, WGPUTextureView depth,
                                          WGPUTextureView motion, const TemporalAAFrame& frame);
    // The mask (R8, one sample) at the scene's size `width` x `height` for
    // ViewerScene::draw_reactive_mask: how much of each pixel to take from
    // this frame over the history (TemporalAAFrame::reactive). null: none.
    [[nodiscard]] WGPUTextureView reactive_target(std::uint32_t width, std::uint32_t height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
#endif
