// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Included before every source of openrts_renderer and the programs built on
// it (CMake: /FI, -include): the buffers and textures openRTS makes are
// counted by the place in the code that made them (gpu_ledger.hpp). The
// wgpu-native functions that make, keep and let go of them are this header's
// wrappers from here on; gpu_ledger.cpp alone calls the real ones.

#ifdef __cplusplus

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

namespace openrts::renderer::ledger {

WGPUBuffer create_buffer(WGPUDevice device, const WGPUBufferDescriptor* descriptor, const char* file, int line);
WGPUTexture create_texture(WGPUDevice device, const WGPUTextureDescriptor* descriptor, const char* file, int line);
void buffer_add_ref(WGPUBuffer buffer);
void buffer_release(WGPUBuffer buffer);
void buffer_destroy(WGPUBuffer buffer);
void texture_add_ref(WGPUTexture texture);
void texture_release(WGPUTexture texture);
void texture_destroy(WGPUTexture texture);

} // namespace openrts::renderer::ledger

#ifndef OPENRTS_GPU_LEDGER_SELF
#define wgpuDeviceCreateBuffer(device, descriptor) ::openrts::renderer::ledger::create_buffer((device), (descriptor), __FILE__, __LINE__)
#define wgpuDeviceCreateTexture(device, descriptor) ::openrts::renderer::ledger::create_texture((device), (descriptor), __FILE__, __LINE__)
#define wgpuBufferAddRef(buffer) ::openrts::renderer::ledger::buffer_add_ref(buffer)
#define wgpuBufferRelease(buffer) ::openrts::renderer::ledger::buffer_release(buffer)
#define wgpuBufferDestroy(buffer) ::openrts::renderer::ledger::buffer_destroy(buffer)
#define wgpuTextureAddRef(texture) ::openrts::renderer::ledger::texture_add_ref(texture)
#define wgpuTextureRelease(texture) ::openrts::renderer::ledger::texture_release(texture)
#define wgpuTextureDestroy(texture) ::openrts::renderer::ledger::texture_destroy(texture)
#endif

// The frame's draws, dispatches and pipelines counted too (gpu_work.hpp).
#include <openrts/renderer/gpu_work_hooks.hpp>

#endif
