#pragma once

// AMD FidelityFX Super Resolution 1 (EASU + RCAS), in WGSL: a spatial
// upscaler that works on every backend wgpu offers (Vulkan, Direct3D 12,
// OpenGL), unlike DLSS. The game draws the scene at a part of the window's
// size and this pass makes the window's picture from it.
//
// The shader is renderer/shaders/post/fsr.wgsl; the settings' "AMD FSR 1"
// chooses its scale (quality .. ultra performance).

#include <cstdint>
#include <memory>

#include <webgpu/webgpu.h>

namespace openrts::renderer {

class FsrUpscaler {
public:
    FsrUpscaler(WGPUDevice device, WGPUTextureFormat output_format);
    ~FsrUpscaler();
    FsrUpscaler(const FsrUpscaler&) = delete;
    FsrUpscaler& operator=(const FsrUpscaler&) = delete;

    [[nodiscard]] bool ready() const noexcept;

    // `input` is at `input_width` x `input_height`, `output` at
    // `output_width` x `output_height`; both in the output format.
    void upscale(WGPUCommandEncoder encoder, WGPUTextureView input, std::uint32_t input_width,
                 std::uint32_t input_height, WGPUTextureView output, std::uint32_t output_width,
                 std::uint32_t output_height, float sharpness = 0.2f);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
