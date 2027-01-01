// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "openrts/renderer/renderer_capabilities.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

#include <iostream>
#include <mutex>

namespace openrts::renderer {
namespace {

std::mutex capabilities_mutex;
RendererCapabilities& stored() {
    static RendererCapabilities capabilities;
    return capabilities;
}

} // namespace

std::uint64_t RendererCapabilities::device_limit(const std::string_view name) const noexcept {
    for (const auto& limit : limits) {
        if (limit.name == name) return limit.device;
    }
    return 0;
}

std::string_view capability_name(const Capability c) noexcept {
    switch (c) {
    case Capability::timestamp_query: return "timestamp_query";
    case Capability::bc_textures: return "bc_textures";
    case Capability::ray_query: return "ray_query";
    case Capability::opacity_micromaps: return "opacity_micromaps";
    case Capability::texture_binding_array: return "texture_binding_array";
    case Capability::buffer_binding_array: return "buffer_binding_array";
    case Capability::storage_binding_array: return "storage_binding_array";
    case Capability::non_uniform_indexing: return "non_uniform_indexing";
    case Capability::partially_bound: return "partially_bound";
    case Capability::subgroups: return "subgroups";
    case Capability::shader_f16: return "shader_f16";
    case Capability::shader_int64: return "shader_int64";
    case Capability::float32_atomics: return "float32_atomics";
    case Capability::ray_hit_vertex_return: return "ray_hit_vertex_return";
    case Capability::count: break;
    }
    return "?";
}

RendererCapabilities renderer_capabilities() {
    const std::lock_guard lock(capabilities_mutex);
    return stored();
}

void set_renderer_capabilities(RendererCapabilities capabilities) {
    capabilities.known = true;
    const std::lock_guard lock(capabilities_mutex);
    stored() = std::move(capabilities);
}

void mark_capability_verified(const Capability c, const std::string_view how) {
    {
        const std::lock_guard lock(capabilities_mutex);
        auto& state = stored().states[static_cast<std::size_t>(c)];
        if (state.verified) return;
        state.verified = true;
        state.note = std::string(how);
    }
    std::cout << ui::trf("graphics: %s works (%s)", std::string(capability_name(c)).c_str(), std::string(how).c_str()) << std::endl;
}

std::vector<std::string> describe_capabilities(const RendererCapabilities& capabilities) {
    std::vector<std::string> lines;
    lines.push_back(ui::trf("graphics: adapter %s, %s, driver %s", capabilities.adapter.c_str(), capabilities.backend.c_str(),
                            capabilities.driver.empty() ? "?" : capabilities.driver.c_str()));
    std::string enabled, offered, absent;
    for (std::size_t i = 0; i < capability_count; ++i) {
        const auto& state = capabilities.states[i];
        const std::string name(capability_name(static_cast<Capability>(i)));
        auto& list = state.enabled ? enabled : state.offered ? offered : absent;
        list += (list.empty() ? "" : ", ") + name + (state.in_api ? "" : "*");
    }
    lines.push_back(ui::trf("graphics: on the device: %s", enabled.empty() ? "-" : enabled.c_str()));
    lines.push_back(ui::trf("graphics: offered, not taken: %s", offered.empty() ? "-" : offered.c_str()));
    lines.push_back(ui::trf("graphics: not there (* none in the C API): %s", absent.empty() ? "-" : absent.c_str()));
    std::string limits;
    for (const auto& limit : capabilities.limits) {
        limits += (limits.empty() ? "" : ", ") + limit.name + " " + std::to_string(limit.adapter) + "/" + std::to_string(limit.device);
    }
    lines.push_back(ui::trf("graphics: limits, the adapter's/the device's: %s", limits.c_str()));
    return lines;
}

std::string capabilities_json(const RendererCapabilities& capabilities) {
    namespace json5 = core::json5;
    const auto flag = [](const bool on) { return on ? "true" : "false"; };
    std::string text = "{\"known\":";
    text += flag(capabilities.known);
    text += ",\"adapter\":" + json5::quote(capabilities.adapter);
    text += ",\"backend\":" + json5::quote(capabilities.backend);
    text += ",\"driver\":" + json5::quote(capabilities.driver);
    text += ",\"vendor_id\":" + std::to_string(capabilities.vendor_id);
    text += ",\"device_id\":" + std::to_string(capabilities.device_id);
    text += ",\"capabilities\":{";
    for (std::size_t i = 0; i < capability_count; ++i) {
        const auto& state = capabilities.states[i];
        if (i > 0) text += ",";
        text += json5::quote(capability_name(static_cast<Capability>(i)));
        text += std::string(":{\"in_api\":") + flag(state.in_api) + ",\"offered\":" + flag(state.offered) + ",\"enabled\":" +
                flag(state.enabled) + ",\"verified\":" + flag(state.verified) + ",\"note\":" + json5::quote(state.note) + "}";
    }
    text += "},\"limits\":{";
    for (std::size_t i = 0; i < capabilities.limits.size(); ++i) {
        const auto& limit = capabilities.limits[i];
        if (i > 0) text += ",";
        text += json5::quote(limit.name) + ":{\"adapter\":" + std::to_string(limit.adapter) + ",\"device\":" + std::to_string(limit.device) + "}";
    }
    text += "}}";
    return text;
}

} // namespace openrts::renderer
