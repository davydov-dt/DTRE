// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the graphics device can do (2026-12-08; docs/renderer-capabilities.md):
// each capability as the wgpu-native C API names it, as the adapter offers
// it, as the device was made with it, and as openRTS has seen it work (a
// pipeline or a probe using it made without an error). The device's limits
// as the adapter has them and as the device was made with them. Set once as
// the device is made (create_wgpu_device), read anywhere (a copy).

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::renderer {

enum class Capability : std::uint8_t {
    timestamp_query,
    bc_textures,
    ray_query,
    opacity_micromaps,
    texture_binding_array,
    buffer_binding_array,
    storage_binding_array,
    non_uniform_indexing, // sampled textures and storage buffers
    partially_bound,
    subgroups,
    shader_f16,
    shader_int64,
    float32_atomics,
    ray_hit_vertex_return,
    count
};
inline constexpr std::size_t capability_count = static_cast<std::size_t>(Capability::count);

struct CapabilityState {
    bool in_api = false;   // the C API has a feature for it
    bool offered = false;  // the adapter offers it
    bool enabled = false;  // the device was made with it
    bool verified = false; // something using it was made without an error
    std::string note;      // how it was verified, or why it is not there
};

struct DeviceLimit {
    std::string name;
    std::uint64_t adapter = 0;
    std::uint64_t device = 0;
};

struct RendererCapabilities {
    bool known = false; // a device was made
    std::string adapter;
    std::string backend;
    std::string driver;
    std::uint32_t vendor_id = 0;
    std::uint32_t device_id = 0;
    std::array<CapabilityState, capability_count> states{};
    std::vector<DeviceLimit> limits;

    [[nodiscard]] const CapabilityState& operator[](Capability c) const noexcept { return states[static_cast<std::size_t>(c)]; }
    // Enabled on the device (what code may rely on).
    [[nodiscard]] bool enabled(Capability c) const noexcept { return (*this)[c].enabled; }
    [[nodiscard]] std::uint64_t device_limit(std::string_view name) const noexcept;
};

// The name in the log and MCP ("ray_query", ...).
[[nodiscard]] std::string_view capability_name(Capability c) noexcept;

// A copy of the device's capabilities (known false before one is made).
[[nodiscard]] RendererCapabilities renderer_capabilities();
void set_renderer_capabilities(RendererCapabilities capabilities);
// `c` seen to work (the first time: a line in the log).
void mark_capability_verified(Capability c, std::string_view how);

// The log's lines (Russian first, ui::trf).
[[nodiscard]] std::vector<std::string> describe_capabilities(const RendererCapabilities& capabilities);
// A JSON object for MCP (renderer_capabilities).
[[nodiscard]] std::string capabilities_json(const RendererCapabilities& capabilities);

} // namespace openrts::renderer
