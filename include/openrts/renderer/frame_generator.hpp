#pragma once

// FSR 3's frame generation job, as openRTS does it: a frame between two
// rendered ones, each pixel carried half way along its motion vector, the
// past clamped to the present's colours so a disocclusion does not smear.
// The window presents the generated frame and then the rendered one, so a
// pair of presents runs forward in time. WGSL, so Vulkan and Direct3D 12
// have it (the shader is renderer/shaders/post/frame_generation.wgsl).

#include <cstdint>
#include <memory>

#include <webgpu/webgpu.h>

namespace openrts::renderer {

class FrameGenerator {
public:
    FrameGenerator(WGPUDevice device, WGPUTextureFormat format);
    ~FrameGenerator();
    FrameGenerator(const FrameGenerator&) = delete;
    FrameGenerator& operator=(const FrameGenerator&) = delete;

    [[nodiscard]] bool ready() const noexcept;
    // Makes the two display textures the frame is composed into and read
    // from; true once they are at `width` x `height`.
    bool ensure(std::uint32_t width, std::uint32_t height);

    // Where the frame is composed this time (the window's size, sampled).
    [[nodiscard]] WGPUTextureView display_view() const noexcept;
    [[nodiscard]] WGPUTexture display_texture() const noexcept;
    // The frame before this one has a rendered frame to make a pair with.
    [[nodiscard]] bool has_previous() const noexcept;

    // The frame half way between the previous one and the display's, drawn
    // into `target` (the window's size) from `motion` (MotionVectors, the
    // scene's size).
    void generate(WGPUCommandEncoder encoder, WGPUTextureView motion, WGPUTextureView target);
    // The display's frame itself, drawn into `target` (no warp).
    void copy(WGPUCommandEncoder encoder, WGPUTextureView target);

    // The display's frame becomes the previous one; the next frame is
    // composed into the older texture.
    void finish_frame();
    // No previous frame (a cut, a load, a size change).
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
