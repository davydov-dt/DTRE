// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Which loops of a WGSL text surely end, and shader modules without wgpu's own
// count on every loop where they all do. docs/shaders.md.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <webgpu/webgpu.h>

namespace openrts::renderer::detail {

struct ShaderLoop {
    std::size_t line = 0;               // from 1
    std::string head;                   // as written: "for (var i = 0u; i < count; i = i + 1u)"
    std::optional<std::uint64_t> limit; // what its counter stays under by the text alone; none: not proven to end
};

// Every loop of `code`. Proven is a `for` that counts its own variable up by a
// constant to a limit with a constant over it: a number, a `const`, a `let`
// made of them, min(…, 8u), clamp(…, 24.0), a function that returns no other;
// and its body leaves the variable alone. Whatever is read from a buffer, an
// `override`, `while` and `loop` are not. Names are looked up in `code`, then
// in `more` (the pieces it is built with).
[[nodiscard]] std::vector<ShaderLoop> shader_loops(std::string_view code, std::string_view more = {});

// Every loop proven.
[[nodiscard]] bool shader_loops_end(std::string_view code);

// A module of the program's own WGSL. Without wgpu's count on every loop where
// shader_loops_end and the wgpu-native in use can leave it out; with it for a
// text read from a shader folder (set_shader_directory), and with
// OPENRTS_LOOP_GUARD set (to compare). Never for a text from a mod.
[[nodiscard]] WGPUShaderModule create_own_shader_module(WGPUDevice device, const WGPUShaderModuleDescriptor* descriptor);

} // namespace openrts::renderer::detail
