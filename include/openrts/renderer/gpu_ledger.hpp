// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What openRTS asks of the video card: every buffer and texture made through
// wgpu-native, by the place in the code that made it (gpu_ledger_hooks.hpp
// wraps the calls), with its size as asked (a buffer's size; a texture's
// texels of every level, layer and sample, compressed ones by their blocks).
// Not in it: what wgpu-native and the driver add (allocator blocks, the
// swap chain, descriptor heaps, pipelines) and what other libraries make by
// themselves (ImGui's font, DLSS); docs/profiling.md, "Who holds the video
// memory".

#include <webgpu/webgpu.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openrts::renderer::ledger {

struct Totals {
    std::uint64_t buffer_bytes = 0;
    std::uint64_t texture_bytes = 0;
    std::size_t buffers = 0;
    std::size_t textures = 0;
};

// The live buffers and textures (a destroyed one no longer counts).
[[nodiscard]] Totals totals();

struct Site {
    std::string place; // file:line of the call
    std::string label; // the last one made there (may be empty)
    bool texture = false;
    std::uint64_t bytes = 0;
    std::size_t count = 0;
};

// Every place holding live resources now, the largest first.
[[nodiscard]] std::vector<Site> sites();

// Lines for the log: the totals and the `top` largest places.
[[nodiscard]] std::vector<std::string> report(std::size_t top);

// What wgpu-native's allocator holds: the memory blocks it took from Vulkan or
// D3D12 and the bytes placed in them. Known with openRTS's wgpu-native only
// (its wgpuOpenrtsDeviceMemoryReport); by kind and heap on Vulkan only.
struct AllocatorReport {
    bool known = false;
    std::uint64_t reserved_bytes = 0;  // the blocks
    std::uint64_t allocated_bytes = 0; // placed in them
    std::uint64_t blocks = 0;
    std::uint64_t largest_block = 0;
    std::uint64_t allocations = 0; // D3D12
    std::uint64_t buffers = 0;     // Vulkan from here on
    std::uint64_t textures = 0;
    std::uint64_t acceleration_structures = 0;
    std::uint64_t micromaps = 0;
    std::uint64_t local_blocks = 0; // blocks in video memory
    std::uint64_t host_blocks = 0;  // blocks in the host's memory
};

[[nodiscard]] AllocatorReport allocator_report(WGPUDevice device);

// The bytes a texture takes as asked (all its levels, layers and samples).
[[nodiscard]] std::uint64_t texture_bytes(std::uint32_t format, std::uint32_t width, std::uint32_t height,
                                          std::uint32_t depth_or_layers, bool three_d, std::uint32_t levels,
                                          std::uint32_t samples);

} // namespace openrts::renderer::ledger
