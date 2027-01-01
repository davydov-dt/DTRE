// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Included from gpu_ledger_hooks.hpp, so before every source of
// openrts_renderer and the programs built on it: the frame's work counted
// where it is encoded (gpu_work.hpp). The wgpu-native functions that draw,
// dispatch and make pipelines and shader modules are this header's wrappers
// from here on: a draw or a dispatch adds one to its thread's counter, a
// pipeline or a shader module made is timed. gpu_work.cpp alone calls the
// real ones for the pipelines and the shader modules.

#ifdef __cplusplus

#include <cstdint>

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

namespace openrts::renderer::work {

void add_draws(std::uint32_t count) noexcept;
void add_dispatches(std::uint32_t count) noexcept;
WGPURenderPipeline create_render_pipeline(WGPUDevice device, const WGPURenderPipelineDescriptor* descriptor);
WGPUComputePipeline create_compute_pipeline(WGPUDevice device, const WGPUComputePipelineDescriptor* descriptor);
WGPUShaderModule create_shader_module(WGPUDevice device, const WGPUShaderModuleDescriptor* descriptor);

// Before the macros below: these call the real functions.
inline void draw(const WGPURenderPassEncoder pass, const std::uint32_t vertices, const std::uint32_t instances, const std::uint32_t first_vertex,
                 const std::uint32_t first_instance) {
    add_draws(1);
    wgpuRenderPassEncoderDraw(pass, vertices, instances, first_vertex, first_instance);
}
inline void draw_indexed(const WGPURenderPassEncoder pass, const std::uint32_t indices, const std::uint32_t instances, const std::uint32_t first_index,
                         const std::int32_t base_vertex, const std::uint32_t first_instance) {
    add_draws(1);
    wgpuRenderPassEncoderDrawIndexed(pass, indices, instances, first_index, base_vertex, first_instance);
}
inline void draw_indirect(const WGPURenderPassEncoder pass, const WGPUBuffer buffer, const std::uint64_t offset) {
    add_draws(1);
    wgpuRenderPassEncoderDrawIndirect(pass, buffer, offset);
}
inline void draw_indexed_indirect(const WGPURenderPassEncoder pass, const WGPUBuffer buffer, const std::uint64_t offset) {
    add_draws(1);
    wgpuRenderPassEncoderDrawIndexedIndirect(pass, buffer, offset);
}
inline void multi_draw_indirect(const WGPURenderPassEncoder pass, const WGPUBuffer buffer, const std::uint64_t offset, const std::uint32_t count) {
    add_draws(1);
    wgpuRenderPassEncoderMultiDrawIndirect(pass, buffer, offset, count);
}
inline void multi_draw_indexed_indirect(const WGPURenderPassEncoder pass, const WGPUBuffer buffer, const std::uint64_t offset,
                                        const std::uint32_t count) {
    add_draws(1);
    wgpuRenderPassEncoderMultiDrawIndexedIndirect(pass, buffer, offset, count);
}
inline void dispatch(const WGPUComputePassEncoder pass, const std::uint32_t x, const std::uint32_t y, const std::uint32_t z) {
    add_dispatches(1);
    wgpuComputePassEncoderDispatchWorkgroups(pass, x, y, z);
}
inline void dispatch_indirect(const WGPUComputePassEncoder pass, const WGPUBuffer buffer, const std::uint64_t offset) {
    add_dispatches(1);
    wgpuComputePassEncoderDispatchWorkgroupsIndirect(pass, buffer, offset);
}

} // namespace openrts::renderer::work

#ifndef OPENRTS_GPU_WORK_SELF
#define wgpuRenderPassEncoderDraw(pass, a, b, c, d) ::openrts::renderer::work::draw((pass), (a), (b), (c), (d))
#define wgpuRenderPassEncoderDrawIndexed(pass, a, b, c, d, e) ::openrts::renderer::work::draw_indexed((pass), (a), (b), (c), (d), (e))
#define wgpuRenderPassEncoderDrawIndirect(pass, buffer, offset) ::openrts::renderer::work::draw_indirect((pass), (buffer), (offset))
#define wgpuRenderPassEncoderDrawIndexedIndirect(pass, buffer, offset) \
    ::openrts::renderer::work::draw_indexed_indirect((pass), (buffer), (offset))
#define wgpuRenderPassEncoderMultiDrawIndirect(pass, buffer, offset, count) \
    ::openrts::renderer::work::multi_draw_indirect((pass), (buffer), (offset), (count))
#define wgpuRenderPassEncoderMultiDrawIndexedIndirect(pass, buffer, offset, count) \
    ::openrts::renderer::work::multi_draw_indexed_indirect((pass), (buffer), (offset), (count))
#define wgpuComputePassEncoderDispatchWorkgroups(pass, x, y, z) ::openrts::renderer::work::dispatch((pass), (x), (y), (z))
#define wgpuComputePassEncoderDispatchWorkgroupsIndirect(pass, buffer, offset) \
    ::openrts::renderer::work::dispatch_indirect((pass), (buffer), (offset))
#define wgpuDeviceCreateRenderPipeline(device, descriptor) ::openrts::renderer::work::create_render_pipeline((device), (descriptor))
#define wgpuDeviceCreateComputePipeline(device, descriptor) ::openrts::renderer::work::create_compute_pipeline((device), (descriptor))
#define wgpuDeviceCreateShaderModule(device, descriptor) ::openrts::renderer::work::create_shader_module((device), (descriptor))
#endif

#endif
