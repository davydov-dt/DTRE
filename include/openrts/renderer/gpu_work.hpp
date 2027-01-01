// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the frames ask of the video card, counted where the renderer encodes
// it (the benchmark's draws and loading, docs/benchmark.md): the draw calls
// and compute dispatches (gpu_work_hooks.hpp wraps the wgpu calls), the
// textures and models uploaded, the pipelines and shader modules made with
// the time they took. A draw adds one to its own thread's counter (no lock,
// no line of memory shared with another thread); the sums are taken once a
// frame. ImGui's own draws are not counted (its backend calls wgpu-native
// directly).

#include <cstdint>

namespace openrts::renderer {

struct GpuWork {
    std::uint64_t draws = 0;      // draw calls (a multi-draw counts once)
    std::uint64_t dispatches = 0; // compute dispatches
    std::uint64_t textures = 0;   // textures made with their levels (WgpuTexture)
    std::uint64_t texture_bytes = 0;
    std::uint64_t models = 0;     // models' vertex and index buffers made
    std::uint64_t model_bytes = 0;
    std::uint64_t pipelines = 0;  // render and compute pipelines made
    std::uint64_t shaders = 0;    // shader modules made (WGSL translated)
    double compile_ms = 0.0;      // the pipelines' and shader modules' time, summed
    double compile_longest_ms = 0.0;

    [[nodiscard]] bool loading() const noexcept { return textures > 0 || models > 0 || pipelines > 0 || shaders > 0; }
};

// Everything counted since the last call (the frame's when called once a
// frame, as the window does); the first call: since the start.
[[nodiscard]] GpuWork take_gpu_work() noexcept;

// The uploads, from the loaders' threads too.
void count_texture_upload(std::uint64_t bytes) noexcept;
void count_model_upload(std::uint64_t bytes) noexcept;

} // namespace openrts::renderer
