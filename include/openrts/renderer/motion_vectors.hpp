// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_WGPU
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

#include <openrts/renderer/moving_cars.hpp>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <webgpu/webgpu.h>

namespace openrts::renderer {

// The frame as the motion vectors take it.
struct MotionFrame {
    glm::mat4 view_projection{1.0f};        // this frame's, with its jitter (what the scene was drawn with)
    glm::mat4 steady_view_projection{1.0f}; // the same without the jitter
    glm::vec3 eye{0.0f};                     // the camera's place (route space)
    // The player's train's place (route space; none: no train): the trains'
    // pixels move by its move.
    std::optional<glm::vec3> train;
    // The car the camera rides in (its body's place and turn, route space;
    // none: not riding): the trains' pixels move as it moves, sway and
    // turn included (2026-11-28: by the train's shift alone, the cab,
    // swaying with the camera, smeared under the TAA and DLSS).
    std::optional<glm::mat4> riding;
    // The trains' cars near the eye (MovingCars): a train's point in a car's
    // box moves as that car did; one in none as above.
    std::span<const MovingBox> cars;
    // What moves of itself (a figure's arms: ModelRenderer::render_motion),
    // drawn over the motion worked out of the depth, in a pass with the
    // camera's depth to test against: given this frame's view-projection
    // (its jitter, and without it) and the last frame's. None: no such pass.
    std::function<void(WGPURenderPassEncoder pass, const glm::mat4& view_projection, const glm::mat4& steady, const glm::mat4& last)> over;
    std::uint32_t width = 0, height = 0;
};

// The screen's motion of every pixel since the last frame (openRTS; for the
// temporal AA and the upscalers): from the camera's depth pre-pass through
// the last frame's view without the jitter, the trains' pixels
// (SceneEffects::moving_depth) moved by their car's move (MotionFrame::cars),
// else by the player's train's. One
// rgba16f texel a pixel: xy the motion to where it was, in texture
// coordinates (0..1 across); z 1 a train's; w 1 where there is a last frame
// (0 after a cut or a jump of the camera).
//
// It also keeps the frame's jitter: Halton 2 / 3 over 8 frames, in pixels.
class MotionVectors {
public:
    explicit MotionVectors(WGPUDevice device);
    ~MotionVectors();
    MotionVectors(const MotionVectors&) = delete;
    MotionVectors& operator=(const MotionVectors&) = delete;

    [[nodiscard]] bool ready() const noexcept;
    // The next frame has no last frame (a cut).
    void reset() noexcept;
    // This frame's jitter in pixels (-0.5..0.5).
    [[nodiscard]] glm::vec2 jitter() const noexcept;
    // The jitter's phases before it repeats (8; an upscaler wants 8 times its
    // ratio squared).
    void set_jitter_phases(std::uint32_t phases) noexcept;
    // Adds the jitter to a projection for a frame `width` x `height`.
    [[nodiscard]] glm::mat4 jittered(const glm::mat4& projection, std::uint32_t width, std::uint32_t height) const noexcept;
    // Draws this frame's motion and moves to the next jitter; null without
    // the depth. `target`: an rgba16f texture of the frame's size to draw
    // into instead of its own (an upscaler's shared one).
    [[nodiscard]] WGPUTextureView compute(WGPUCommandEncoder encoder, WGPUTextureView depth, WGPUTextureView moving_depth,
                                          const MotionFrame& frame, WGPUTextureView target = nullptr);
    // Before compute(): the last frame's view-projection without the jitter,
    // and whether there is a last frame (none after reset() or a jump).
    [[nodiscard]] glm::mat4 last_view_projection() const noexcept;
    [[nodiscard]] bool has_last() const noexcept;
    // The last compute()'s texture (null before one).
    [[nodiscard]] WGPUTextureView view() const noexcept;
    [[nodiscard]] WGPUTexture texture() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
#endif
