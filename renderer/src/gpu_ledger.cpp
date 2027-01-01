// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/gpu_ledger.hpp>

// gpu_ledger_hooks.hpp, included before this file too, turned the wgpu-native
// functions it counts into its wrappers: here they are the real ones again.
#undef wgpuDeviceCreateBuffer
#undef wgpuDeviceCreateTexture
#undef wgpuBufferAddRef
#undef wgpuBufferRelease
#undef wgpuBufferDestroy
#undef wgpuTextureAddRef
#undef wgpuTextureRelease
#undef wgpuTextureDestroy

#include <openrts/renderer/gpu_ledger_hooks.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openrts::renderer::ledger {
namespace {

struct Entry {
    std::uint64_t bytes = 0;
    std::uint32_t refs = 1;
    bool texture = false;
    const char* file = nullptr;
    int line = 0;
    std::string label;
};

struct State {
    std::mutex mutex;
    std::unordered_map<const void*, Entry> live;
};

// Never destroyed: releases at exit may come after static destructors.
State& state() {
    static auto* const s = new State;
    return *s;
}

std::string label_text(const WGPUStringView label) {
    if (label.data == nullptr) return {};
    if (label.length == WGPU_STRLEN) return label.data;
    return {label.data, label.length};
}

// The place's last three parts (renderer/src/x.cpp).
std::string place_text(const char* file, const int line) {
    std::string path = file != nullptr ? file : "?";
    std::replace(path.begin(), path.end(), '\\', '/');
    std::size_t cut = path.size();
    for (int parts = 0; parts < 3 && cut != std::string::npos && cut > 0; ++parts) cut = path.rfind('/', cut - 1);
    if (cut != std::string::npos && cut < path.size()) path.erase(0, cut + 1);
    return path + ':' + std::to_string(line);
}

void note(const void* handle, Entry entry) {
    if (handle == nullptr) return;
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    s.live[handle] = std::move(entry);
}

void add_ref(const void* handle) {
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    if (const auto it = s.live.find(handle); it != s.live.end()) ++it->second.refs;
}

// Before the real release, so a new object at the same address is not lost.
void drop_ref(const void* handle) {
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    if (const auto it = s.live.find(handle); it != s.live.end() && --it->second.refs == 0) s.live.erase(it);
}

void forget(const void* handle) {
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    s.live.erase(handle);
}

struct Block {
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    std::uint32_t bytes = 4;
};

Block block_of(const std::uint32_t format) {
    switch (format) {
    case WGPUTextureFormat_R8Unorm:
    case WGPUTextureFormat_R8Snorm:
    case WGPUTextureFormat_R8Uint:
    case WGPUTextureFormat_R8Sint:
    case WGPUTextureFormat_Stencil8: return {1, 1, 1};
    case WGPUTextureFormat_R16Uint:
    case WGPUTextureFormat_R16Sint:
    case WGPUTextureFormat_R16Float:
    case WGPUTextureFormat_RG8Unorm:
    case WGPUTextureFormat_RG8Snorm:
    case WGPUTextureFormat_RG8Uint:
    case WGPUTextureFormat_RG8Sint:
    case WGPUTextureFormat_Depth16Unorm:
    case WGPUNativeTextureFormat_R16Unorm:
    case WGPUNativeTextureFormat_R16Snorm: return {1, 1, 2};
    case WGPUTextureFormat_RG32Float:
    case WGPUTextureFormat_RG32Uint:
    case WGPUTextureFormat_RG32Sint:
    case WGPUTextureFormat_RGBA16Uint:
    case WGPUTextureFormat_RGBA16Sint:
    case WGPUTextureFormat_RGBA16Float:
    case WGPUTextureFormat_Depth32FloatStencil8:
    case WGPUNativeTextureFormat_Rgba16Unorm:
    case WGPUNativeTextureFormat_Rgba16Snorm: return {1, 1, 8};
    case WGPUTextureFormat_RGBA32Float:
    case WGPUTextureFormat_RGBA32Uint:
    case WGPUTextureFormat_RGBA32Sint: return {1, 1, 16};
    case WGPUTextureFormat_BC1RGBAUnorm:
    case WGPUTextureFormat_BC1RGBAUnormSrgb:
    case WGPUTextureFormat_BC4RUnorm:
    case WGPUTextureFormat_BC4RSnorm:
    case WGPUTextureFormat_ETC2RGB8Unorm:
    case WGPUTextureFormat_ETC2RGB8UnormSrgb:
    case WGPUTextureFormat_ETC2RGB8A1Unorm:
    case WGPUTextureFormat_ETC2RGB8A1UnormSrgb:
    case WGPUTextureFormat_EACR11Unorm:
    case WGPUTextureFormat_EACR11Snorm: return {4, 4, 8};
    case WGPUTextureFormat_BC2RGBAUnorm:
    case WGPUTextureFormat_BC2RGBAUnormSrgb:
    case WGPUTextureFormat_BC3RGBAUnorm:
    case WGPUTextureFormat_BC3RGBAUnormSrgb:
    case WGPUTextureFormat_BC5RGUnorm:
    case WGPUTextureFormat_BC5RGSnorm:
    case WGPUTextureFormat_BC6HRGBUfloat:
    case WGPUTextureFormat_BC6HRGBFloat:
    case WGPUTextureFormat_BC7RGBAUnorm:
    case WGPUTextureFormat_BC7RGBAUnormSrgb:
    case WGPUTextureFormat_ETC2RGBA8Unorm:
    case WGPUTextureFormat_ETC2RGBA8UnormSrgb:
    case WGPUTextureFormat_EACRG11Unorm:
    case WGPUTextureFormat_EACRG11Snorm:
    case WGPUTextureFormat_ASTC4x4Unorm:
    case WGPUTextureFormat_ASTC4x4UnormSrgb: return {4, 4, 16};
    default: return {1, 1, 4}; // RGBA8, BGRA8, R32, RG16, RGB10A2, depth 24/32
    }
}

} // namespace

std::uint64_t texture_bytes(const std::uint32_t format, const std::uint32_t width, const std::uint32_t height,
                            const std::uint32_t depth_or_layers, const bool three_d, const std::uint32_t levels,
                            const std::uint32_t samples) {
    const Block block = block_of(format);
    std::uint64_t total = 0;
    for (std::uint32_t level = 0; level < std::max(levels, 1u); ++level) {
        const std::uint64_t w = std::max(width >> level, 1u);
        const std::uint64_t h = std::max(height >> level, 1u);
        const std::uint64_t d = three_d ? std::max(depth_or_layers >> level, 1u) : std::max(depth_or_layers, 1u);
        total += ((w + block.width - 1) / block.width) * ((h + block.height - 1) / block.height) * d * block.bytes;
    }
    return total * std::max(samples, 1u);
}

WGPUBuffer create_buffer(WGPUDevice device, const WGPUBufferDescriptor* descriptor, const char* file, const int line) {
    WGPUBuffer buffer = wgpuDeviceCreateBuffer(device, descriptor);
    if (buffer != nullptr && descriptor != nullptr) {
        note(buffer, Entry{descriptor->size, 1, false, file, line, label_text(descriptor->label)});
    }
    return buffer;
}

WGPUTexture create_texture(WGPUDevice device, const WGPUTextureDescriptor* descriptor, const char* file, const int line) {
    WGPUTexture texture = wgpuDeviceCreateTexture(device, descriptor);
    if (texture != nullptr && descriptor != nullptr) {
        const auto& size = descriptor->size;
        note(texture, Entry{texture_bytes(static_cast<std::uint32_t>(descriptor->format), size.width, size.height,
                                          size.depthOrArrayLayers, descriptor->dimension == WGPUTextureDimension_3D,
                                          descriptor->mipLevelCount, descriptor->sampleCount),
                            1, true, file, line, label_text(descriptor->label)});
    }
    return texture;
}

void buffer_add_ref(WGPUBuffer buffer) {
    add_ref(buffer);
    wgpuBufferAddRef(buffer);
}

void buffer_release(WGPUBuffer buffer) {
    drop_ref(buffer);
    wgpuBufferRelease(buffer);
}

void buffer_destroy(WGPUBuffer buffer) {
    forget(buffer);
    wgpuBufferDestroy(buffer);
}

void texture_add_ref(WGPUTexture texture) {
    add_ref(texture);
    wgpuTextureAddRef(texture);
}

void texture_release(WGPUTexture texture) {
    drop_ref(texture);
    wgpuTextureRelease(texture);
}

void texture_destroy(WGPUTexture texture) {
    forget(texture);
    wgpuTextureDestroy(texture);
}

Totals totals() {
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    Totals t;
    for (const auto& [handle, entry] : s.live) {
        if (entry.texture) {
            t.texture_bytes += entry.bytes;
            ++t.textures;
        } else {
            t.buffer_bytes += entry.bytes;
            ++t.buffers;
        }
    }
    return t;
}

std::vector<Site> sites() {
    std::map<std::pair<const char*, int>, Site> by_place;
    {
        auto& s = state();
        const std::scoped_lock lock(s.mutex);
        for (const auto& [handle, entry] : s.live) {
            auto& site = by_place[{entry.file, entry.line}];
            if (site.count == 0) {
                site.place = place_text(entry.file, entry.line);
                site.texture = entry.texture;
            }
            if (!entry.label.empty()) site.label = entry.label;
            site.bytes += entry.bytes;
            ++site.count;
        }
    }
    std::vector<Site> out;
    out.reserve(by_place.size());
    for (auto& [key, site] : by_place) out.push_back(std::move(site));
    std::sort(out.begin(), out.end(), [](const Site& a, const Site& b) { return a.bytes > b.bytes; });
    return out;
}

std::vector<std::string> report(const std::size_t top) {
    const Totals t = totals();
    std::vector<std::string> lines;
    char text[512];
    std::snprintf(text, sizeof text, "gpu ledger: buffers %.1f MB in %zu, textures %.1f MB in %zu",
                  static_cast<double>(t.buffer_bytes) / 1048576.0, t.buffers, static_cast<double>(t.texture_bytes) / 1048576.0,
                  t.textures);
    lines.emplace_back(text);
    const auto all = sites();
    for (std::size_t i = 0; i < std::min(top, all.size()); ++i) {
        const auto& site = all[i];
        std::snprintf(text, sizeof text, "  %8.1f MB %6zu %s %s \"%s\"", static_cast<double>(site.bytes) / 1048576.0, site.count,
                      site.texture ? "texture" : "buffer ", site.place.c_str(), site.label.c_str());
        lines.emplace_back(text);
    }
    return lines;
}

AllocatorReport allocator_report(WGPUDevice device) {
    AllocatorReport out;
#ifdef _WIN32
    struct Raw {
        std::uint64_t reserved_bytes, allocated_bytes, blocks, largest_block, allocations, buffers, textures,
            acceleration_structures, micromaps, local_blocks, host_blocks;
    };
    using Fn = std::uint32_t (*)(WGPUDevice, Raw*);
    static const Fn fn = [] {
        const HMODULE module = GetModuleHandleW(L"wgpu_native.dll");
        return module != nullptr ? reinterpret_cast<Fn>(GetProcAddress(module, "wgpuOpenrtsDeviceMemoryReport")) : nullptr;
    }();
    Raw raw{};
    if (fn == nullptr || device == nullptr || fn(device, &raw) == 0) return out;
    out.known = true;
    out.reserved_bytes = raw.reserved_bytes;
    out.allocated_bytes = raw.allocated_bytes;
    out.blocks = raw.blocks;
    out.largest_block = raw.largest_block;
    out.allocations = raw.allocations;
    out.buffers = raw.buffers;
    out.textures = raw.textures;
    out.acceleration_structures = raw.acceleration_structures;
    out.micromaps = raw.micromaps;
    out.local_blocks = raw.local_blocks;
    out.host_blocks = raw.host_blocks;
#else
    (void)device;
#endif
    return out;
}

} // namespace openrts::renderer::ledger
