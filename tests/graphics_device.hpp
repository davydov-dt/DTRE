#pragma once

// A test's graphics device: the automatic choice, or the API its first
// argument names (vulkan, dx12, opengl). With OPENRTS_GPU="basic render" and
// dx12 a computer with a video card draws with Windows' software adapter, as
// one without a card does.

#include <openrts/renderer/webgpu_context.hpp>

#include <string>

namespace openrts::tests {

[[nodiscard]] inline renderer::WgpuDeviceContextResult graphics_device(const int argc, char** argv) {
    if (argc < 2) return renderer::create_headless_wgpu_device();
    const auto backend = renderer::parse_graphics_backend(argv[1]);
    if (!backend) return {.error = "no such graphics API: " + std::string(argv[1])};
    return renderer::create_wgpu_device(*backend);
}

} // namespace openrts::tests
