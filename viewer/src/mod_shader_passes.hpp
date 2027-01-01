// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The mods' shader passes over the picture (docs/mods-api.md §1.17): after
// the tone curve, before the panels. A mod's body of mod_shade (checked as
// text by mods::check_shader) is put in the game's own WGSL, made into a
// pipeline off the frame thread (the GPU's own check, naga, says what it
// refuses), and drawn in the mods' order: the tone curve into this
// picture, then each pass into the next, the last into the frame. Each pass
// is timed on the GPU; mods::ShaderGuard switches a slow one off and marks
// a new one while it proves itself.

#include <array>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <openrts/mods/objects.hpp>
#include <openrts/mods/shaders.hpp>
#include <webgpu/webgpu.h>

namespace openrts::viewer {

class ModShaderPasses {
public:
    // `queue`: a reference of its own (wgpuDeviceGetQueue), released with it.
    ModShaderPasses(WGPUDevice device, WGPUQueue queue, WGPUTextureFormat format, mods::ShaderGuard& guard);
    ~ModShaderPasses();
    ModShaderPasses(const ModShaderPasses&) = delete;
    ModShaderPasses& operator=(const ModShaderPasses&) = delete;

    struct Pass {
        mods::DrawnPostShader shader;
        bool servers = false; // a server's mod's
    };
    // Why a pass is not drawn (the GPU refused it, too slow): to its mod.
    using Failed = std::function<void(const Pass& pass, const std::string& why)>;

    // This frame's passes in order. One not made yet is made off the frame
    // thread and drawn once it is ready.
    void set(std::vector<Pass> passes, const Failed& failed);
    // Any to draw this frame: then the tone curve draws into input().
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] WGPUTextureView input(std::uint32_t width, std::uint32_t height);
    // The passes: input() → ... → `output` (the frame), `seconds` their time.
    void apply(WGPUCommandEncoder encoder, WGPUTextureView output, std::uint32_t width, std::uint32_t height, double seconds);

    // A pass over this many ms of the GPU 30 frames in a row is switched off
    // (OPENRTS_MOD_SHADER_MS sets another, for checks).
    double limit_ms = 2.0;

    // The WGSL the game makes round a mod's body (for the tests and the docs).
    [[nodiscard]] static std::string source(const std::string& body);

private:
    struct Built {
        WGPURenderPipeline pipeline = nullptr;
        std::string error;
    };
    struct Program {
        std::future<Built> making;
        WGPURenderPipeline pipeline = nullptr;
        bool failed = false;
        std::string error; // why not drawn (the GPU's check, too slow)
    };
    struct Slot { // a frame's timestamps read back
        WGPUBuffer buffer = nullptr;
        enum class State : std::uint8_t { free, encoded, mapping } state = State::free;
        std::vector<std::uint64_t> hashes; // each pair's pass
        ModShaderPasses* owner = nullptr;
    };
    static void on_mapped(WGPUMapAsyncStatus status, WGPUStringView, void* slot, void*);
    void ensure_targets(std::uint32_t width, std::uint32_t height);
    WGPUBindGroup bind_group(std::size_t index, WGPUTextureView source);

    WGPUDevice device_;
    WGPUQueue queue_;
    WGPUTextureFormat format_;
    mods::ShaderGuard& guard_;
    WGPUBindGroupLayout layout_ = nullptr;
    WGPUPipelineLayout pipeline_layout_ = nullptr;
    WGPUSampler sampler_ = nullptr;
    WGPUBuffer uniforms_ = nullptr; // a 256-byte block a pass
    std::array<WGPUTexture, 2> textures_{};
    std::array<WGPUTextureView, 2> views_{};
    std::uint32_t width_ = 0, height_ = 0;
    std::map<std::uint64_t, Program> programs_; // by the body's hash
    std::vector<Pass> passes_;                  // this frame's, made
    std::vector<WGPUBindGroup> groups_;         // by pass, for views_[0] and [1]
    std::vector<WGPUTextureView> group_sources_;
    // GPU timing.
    WGPUQuerySet queries_ = nullptr;
    WGPUBuffer resolve_ = nullptr;
    std::array<Slot, 3> slots_{};
    double period_ns_ = 0.0;
    std::vector<std::pair<std::uint64_t, double>> timed_; // read back: hash, ms
    std::set<std::uint64_t> told_;                        // passes told why they are not drawn
    std::map<std::uint64_t, std::pair<double, int>> sums_; // by hash: ms and frames since the last report
    int frames_ = 0;
};

} // namespace openrts::viewer
