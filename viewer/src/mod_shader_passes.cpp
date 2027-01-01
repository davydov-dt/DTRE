// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "mod_shader_passes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>

#include <openrts/renderer/webgpu_context.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::viewer {

namespace {

using ui::tr;
using ui::trf;

constexpr std::size_t most_passes = 16;  // a frame, all mods together
constexpr std::uint64_t block = 256;     // a pass's uniforms (the offset alignment)

struct FrameBlock {
    float size[2];
    float time;
    float pad;
    float params[4][4];
};
static_assert(sizeof(FrameBlock) == 80);

// What the game writes before a mod's body: its inputs, the picture before
// the pass (picture(uv)), its bindings.
constexpr const char* head = R"(struct ModInput {
    uv: vec2<f32>,      // 0..1 of the picture, (0, 0) its top left
    pixel: vec2<f32>,   // the pixel's centre, in pixels
    size: vec2<f32>,    // the picture's size, in pixels
    time: f32,          // seconds of real time (back to 0 each hour)
    params: array<vec4<f32>, 4>, // the mod's Params
}
struct ModFrame {
    size: vec2<f32>,
    time: f32,
    pad: f32,
    params: array<vec4<f32>, 4>,
}
@group(0) @binding(0) var mod_source: texture_2d<f32>;
@group(0) @binding(1) var mod_sampler: sampler;
@group(0) @binding(2) var<uniform> mod_frame: ModFrame;

// The picture before this pass at uv, its colour 0..1.
fn picture(uv: vec2<f32>) -> vec4<f32> {
    return textureSampleLevel(mod_source, mod_sampler, uv, 0.0);
}

fn mod_shade(in: ModInput) -> vec4<f32> {
)";

constexpr const char* tail = R"(
}

struct ModVertex {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn mod_vs(@builtin(vertex_index) index: u32) -> ModVertex {
    let x = f32((index << 1u) & 2u);
    let y = f32(index & 2u);
    var out: ModVertex;
    out.position = vec4<f32>(x * 2.0 - 1.0, 1.0 - y * 2.0, 0.0, 1.0);
    out.uv = vec2<f32>(x, y);
    return out;
}

@fragment
fn mod_fs(v: ModVertex) -> @location(0) vec4<f32> {
    var input: ModInput;
    input.uv = v.uv;
    input.pixel = v.position.xy;
    input.size = mod_frame.size;
    input.time = mod_frame.time;
    input.params = mod_frame.params;
    let c = mod_shade(input);
    return vec4<f32>(clamp(c.rgb, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}
)";

[[nodiscard]] int head_lines() {
    return static_cast<int>(std::count(head, head + std::strlen(head), '\n'));
}

struct Built {
    WGPURenderPipeline pipeline = nullptr;
    std::string error;
};

// Off the frame thread: the module and its pipeline, the GPU's check (naga)
// caught on this thread (renderer::GpuErrorCheck).
Built build(const WGPUDevice device, const WGPUPipelineLayout layout, const WGPUTextureFormat format, const std::string code) {
    Built out;
    const renderer::GpuErrorCheck check;
    const WGPUShaderSourceWGSL wgsl{
        .chain = {.sType = WGPUSType_ShaderSourceWGSL},
        .code = {.data = code.data(), .length = code.size()},
    };
    const WGPUShaderModuleDescriptor module_descriptor{.nextInChain = &wgsl.chain};
    const auto module = wgpuDeviceCreateShaderModule(device, &module_descriptor);
    const auto refused = [&] {
        auto text = check.message();
        if (text.size() > 600) text = text.substr(0, 600) + "…";
        return trf("the GPU's check refused it (its body is from line %d of the game's WGSL): %s", head_lines() + 1,
                   text.empty() ? tr("no reason given") : text.c_str());
    };
    if (!module || check.failed()) {
        if (module) wgpuShaderModuleRelease(module);
        out.error = refused();
        return out;
    }
    const WGPUColorTargetState target{.format = format, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState fragment{
        .module = module,
        .entryPoint = {.data = "mod_fs", .length = WGPU_STRLEN},
        .targetCount = 1,
        .targets = &target,
    };
    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {.module = module, .entryPoint = {.data = "mod_vs", .length = WGPU_STRLEN}},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .multisample = {.count = 1, .mask = 0xFFFFFFFFu},
        .fragment = &fragment,
    };
    auto pipeline = wgpuDeviceCreateRenderPipeline(device, &descriptor);
    wgpuShaderModuleRelease(module);
    if (!pipeline || check.failed()) {
        if (pipeline) wgpuRenderPipelineRelease(pipeline);
        out.error = refused();
        return out;
    }
    out.pipeline = pipeline;
    return out;
}

} // namespace

std::string ModShaderPasses::source(const std::string& body) {
    return std::string(head) + body + tail;
}

ModShaderPasses::ModShaderPasses(const WGPUDevice device, const WGPUQueue queue, const WGPUTextureFormat format, mods::ShaderGuard& guard)
    : device_(device), queue_(queue), format_(format), guard_(guard) {
    if (const char* ms = std::getenv("OPENRTS_MOD_SHADER_MS")) {
        const double v = std::atof(ms);
        if (v > 0.0) limit_ms = v;
    }
    const std::array<WGPUBindGroupLayoutEntry, 3> entries{{
        {.binding = 0,
         .visibility = WGPUShaderStage_Fragment,
         .texture = {.sampleType = WGPUTextureSampleType_Float, .viewDimension = WGPUTextureViewDimension_2D}},
        {.binding = 1, .visibility = WGPUShaderStage_Fragment, .sampler = {.type = WGPUSamplerBindingType_Filtering}},
        {.binding = 2,
         .visibility = WGPUShaderStage_Fragment,
         .buffer = {.type = WGPUBufferBindingType_Uniform, .minBindingSize = sizeof(FrameBlock)}},
    }};
    const WGPUBindGroupLayoutDescriptor layout{.entryCount = entries.size(), .entries = entries.data()};
    layout_ = wgpuDeviceCreateBindGroupLayout(device_, &layout);
    const WGPUPipelineLayoutDescriptor pipeline_layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &layout_};
    pipeline_layout_ = wgpuDeviceCreatePipelineLayout(device_, &pipeline_layout);
    const WGPUSamplerDescriptor sampler{
        .addressModeU = WGPUAddressMode_ClampToEdge,
        .addressModeV = WGPUAddressMode_ClampToEdge,
        .addressModeW = WGPUAddressMode_ClampToEdge,
        .magFilter = WGPUFilterMode_Linear,
        .minFilter = WGPUFilterMode_Linear,
        .mipmapFilter = WGPUMipmapFilterMode_Nearest,
        .lodMinClamp = 0.0f,
        .lodMaxClamp = 1.0f,
        .maxAnisotropy = 1,
    };
    sampler_ = wgpuDeviceCreateSampler(device_, &sampler);
    const WGPUBufferDescriptor uniforms{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = block * most_passes};
    uniforms_ = wgpuDeviceCreateBuffer(device_, &uniforms);
    if (wgpuDeviceHasFeature(device_, WGPUFeatureName_TimestampQuery)) {
        const WGPUQuerySetDescriptor queries{.type = WGPUQueryType_Timestamp, .count = static_cast<std::uint32_t>(most_passes * 2)};
        queries_ = wgpuDeviceCreateQuerySet(device_, &queries);
        constexpr std::uint64_t bytes = most_passes * 2 * sizeof(std::uint64_t);
        const WGPUBufferDescriptor resolve{.usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc, .size = bytes};
        resolve_ = wgpuDeviceCreateBuffer(device_, &resolve);
        for (auto& slot : slots_) {
            const WGPUBufferDescriptor readback{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = bytes};
            slot.buffer = wgpuDeviceCreateBuffer(device_, &readback);
            slot.owner = this;
        }
        period_ns_ = wgpuQueueGetTimestampPeriod(queue_);
    }
    if (!queries_)
        std::cout << tr("mods' shaders: the GPU's timers are off here, their passes are not timed (OPENRTS_GPU_TIMERS=on turns them on)")
                  << std::endl;
}

ModShaderPasses::~ModShaderPasses() {
    for (auto& [hash, program] : programs_) {
        if (program.making.valid()) {
            auto built = program.making.get();
            if (built.pipeline) wgpuRenderPipelineRelease(built.pipeline);
        }
        if (program.pipeline) wgpuRenderPipelineRelease(program.pipeline);
    }
    if (std::any_of(slots_.begin(), slots_.end(), [](const Slot& s) { return s.state == Slot::State::mapping; })) renderer::finish_reads(device_);
    for (auto& slot : slots_)
        if (slot.buffer) wgpuBufferRelease(slot.buffer);
    for (auto* group : groups_)
        if (group) wgpuBindGroupRelease(group);
    for (std::size_t i = 0; i < 2; ++i) {
        if (views_[i]) wgpuTextureViewRelease(views_[i]);
        if (textures_[i]) wgpuTextureRelease(textures_[i]);
    }
    if (resolve_) wgpuBufferRelease(resolve_);
    if (queries_) wgpuQuerySetRelease(queries_);
    if (uniforms_) wgpuBufferRelease(uniforms_);
    if (sampler_) wgpuSamplerRelease(sampler_);
    if (pipeline_layout_) wgpuPipelineLayoutRelease(pipeline_layout_);
    if (layout_) wgpuBindGroupLayoutRelease(layout_);
    if (queue_) wgpuQueueRelease(queue_);
}

void ModShaderPasses::set(std::vector<Pass> passes, const Failed& failed) {
    // The passes timed: one over its time 30 frames in a row goes off.
    for (const auto& [hash, ms] : std::exchange(timed_, {})) {
        auto& sum = sums_[hash];
        sum.first += ms;
        ++sum.second;
        if (!guard_.timed(hash, ms, limit_ms)) continue;
        auto& program = programs_[hash];
        program.failed = true;
        program.error = trf("over %.1f ms of the GPU %d frames in a row: switched off until the game starts again", limit_ms,
                            mods::ShaderGuard::slow_frames);
        std::cout << trf("mods' shaders: a pass over %.1f ms of the GPU %d frames in a row switched off", limit_ms, mods::ShaderGuard::slow_frames)
                  << std::endl;
    }
    // Each pass's GPU time on average, in the log every 600 frames.
    if (++frames_ >= 600) {
        frames_ = 0;
        for (const auto& [hash, sum] : sums_) {
            if (sum.second == 0) continue;
            for (const auto& pass : passes)
                if (pass.shader.hash == hash) {
                    std::cout << trf("mods' shaders: %s of %s takes %.3f ms of the GPU a frame", pass.shader.path.c_str(), pass.shader.mod.c_str(),
                                     sum.first / sum.second)
                              << std::endl;
                    break;
                }
        }
        sums_.clear();
    }
    passes_.clear();
    for (auto& pass : passes) {
        if (passes_.size() >= most_passes) break;
        auto& program = programs_[pass.shader.hash];
        if (program.failed) {
            if (told_.insert(pass.shader.id).second) failed(pass, program.error);
            continue;
        }
        if (!program.pipeline) {
            if (!program.making.valid()) {
                program.making = std::async(std::launch::async, [device = device_, layout = pipeline_layout_, format = format_,
                                                                 code = source(*pass.shader.body)] {
                    auto built = build(device, layout, format, code);
                    return ModShaderPasses::Built{built.pipeline, std::move(built.error)};
                });
                continue;
            }
            if (program.making.wait_for(std::chrono::seconds(0)) != std::future_status::ready) continue;
            auto built = program.making.get();
            if (!built.pipeline) {
                program.failed = true;
                program.error = std::move(built.error);
                std::cout << trf("mods' shaders: %s of %s: %s", pass.shader.path.c_str(), pass.shader.mod.c_str(), program.error.c_str())
                          << std::endl;
                if (told_.insert(pass.shader.id).second) failed(pass, program.error);
                continue;
            }
            program.pipeline = built.pipeline;
        }
        passes_.push_back(std::move(pass));
    }
}

bool ModShaderPasses::active() const noexcept {
    return !passes_.empty();
}

void ModShaderPasses::ensure_targets(const std::uint32_t width, const std::uint32_t height) {
    if (width == width_ && height == height_ && textures_[0]) return;
    for (auto*& group : groups_) {
        if (group) wgpuBindGroupRelease(group);
        group = nullptr;
    }
    for (std::size_t i = 0; i < 2; ++i) {
        if (views_[i]) wgpuTextureViewRelease(views_[i]);
        if (textures_[i]) wgpuTextureRelease(textures_[i]);
        const WGPUTextureDescriptor descriptor{
            .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = (std::max)(width, 1u), .height = (std::max)(height, 1u), .depthOrArrayLayers = 1},
            .format = format_,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        textures_[i] = wgpuDeviceCreateTexture(device_, &descriptor);
        views_[i] = textures_[i] ? wgpuTextureCreateView(textures_[i], nullptr) : nullptr;
    }
    width_ = width;
    height_ = height;
}

WGPUTextureView ModShaderPasses::input(const std::uint32_t width, const std::uint32_t height) {
    ensure_targets(width, height);
    return views_[0];
}

WGPUBindGroup ModShaderPasses::bind_group(const std::size_t index, const WGPUTextureView source) {
    if (groups_.size() <= index) {
        groups_.resize(index + 1, nullptr);
        group_sources_.resize(index + 1, nullptr);
    }
    if (groups_[index] && group_sources_[index] == source) return groups_[index];
    if (groups_[index]) wgpuBindGroupRelease(groups_[index]);
    const std::array<WGPUBindGroupEntry, 3> entries{{
        {.binding = 0, .textureView = source},
        {.binding = 1, .sampler = sampler_},
        {.binding = 2, .buffer = uniforms_, .offset = index * block, .size = sizeof(FrameBlock)},
    }};
    const WGPUBindGroupDescriptor descriptor{.layout = layout_, .entryCount = entries.size(), .entries = entries.data()};
    groups_[index] = wgpuDeviceCreateBindGroup(device_, &descriptor);
    group_sources_[index] = source;
    return groups_[index];
}

void ModShaderPasses::on_mapped(const WGPUMapAsyncStatus status, WGPUStringView, void* const slot_pointer, void*) {
    auto& slot = *static_cast<Slot*>(slot_pointer);
    slot.state = Slot::State::free;
    if (status != WGPUMapAsyncStatus_Success) return;
    const auto pairs = slot.hashes.size();
    std::vector<std::uint64_t> ticks(pairs * 2);
    const auto bytes = ticks.size() * sizeof(std::uint64_t);
    if (const auto* data = renderer::mapped_bytes(slot.buffer, 0, bytes)) std::memcpy(ticks.data(), data, bytes);
    wgpuBufferUnmap(slot.buffer);
    for (std::size_t i = 0; i < pairs; ++i) {
        const auto begin = ticks[i * 2], end = ticks[i * 2 + 1];
        if (begin == 0 || end <= begin) continue;
        slot.owner->timed_.emplace_back(slot.hashes[i], static_cast<double>(end - begin) * slot.owner->period_ns_ / 1.0e6);
    }
}

void ModShaderPasses::apply(const WGPUCommandEncoder encoder, const WGPUTextureView output, const std::uint32_t width,
                            const std::uint32_t height, const double seconds) {
    // Last frame's timestamps: its commands are on the GPU now.
    for (auto& slot : slots_) {
        if (slot.state != Slot::State::encoded) continue;
        slot.state = Slot::State::mapping;
        const WGPUBufferMapCallbackInfo callback{.mode = WGPUCallbackMode_AllowProcessEvents, .callback = on_mapped, .userdata1 = &slot};
        wgpuBufferMapAsync(slot.buffer, WGPUMapMode_Read, 0, slot.hashes.size() * 2 * sizeof(std::uint64_t), callback);
    }
    if (passes_.empty() || !output) return;
    ensure_targets(width, height);
    if (!views_[0] || !views_[1]) return;
    std::vector<std::uint8_t> data(passes_.size() * block, 0);
    for (std::size_t i = 0; i < passes_.size(); ++i) {
        FrameBlock b{};
        b.size[0] = static_cast<float>(width);
        b.size[1] = static_cast<float>(height);
        b.time = static_cast<float>(std::fmod(seconds, 3600.0));
        for (std::size_t k = 0; k < 4; ++k)
            for (std::size_t c = 0; c < 4; ++c) b.params[k][c] = passes_[i].shader.params[k][c];
        std::memcpy(data.data() + i * block, &b, sizeof b);
    }
    wgpuQueueWriteBuffer(queue_, uniforms_, 0, data.data(), data.size());
    Slot* slot = nullptr;
    if (queries_ && period_ns_ > 0.0)
        for (auto& s : slots_)
            if (!slot && s.state == Slot::State::free) slot = &s;
    if (slot) slot->hashes.clear();
    for (std::size_t i = 0; i < passes_.size(); ++i) {
        const auto& pass = passes_[i];
        // Marked on disk before its commands go to the GPU, while it is new.
        guard_.drawn(pass.shader.hash, pass.shader.mod);
        const auto source = views_[i % 2];
        const auto target = i + 1 == passes_.size() ? output : views_[(i + 1) % 2];
        const WGPURenderPassColorAttachment colour{
            .view = target,
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .loadOp = WGPULoadOp_Clear,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = {0.0, 0.0, 0.0, 1.0},
        };
        const auto pair = static_cast<std::uint32_t>(i);
        const WGPURenderPassTimestampWrites times{.querySet = queries_, .beginningOfPassWriteIndex = pair * 2, .endOfPassWriteIndex = pair * 2 + 1};
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour, .timestampWrites = slot ? &times : nullptr};
        const auto render = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(render, programs_[pass.shader.hash].pipeline);
        wgpuRenderPassEncoderSetBindGroup(render, 0, bind_group(i, source), 0, nullptr);
        wgpuRenderPassEncoderDraw(render, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(render);
        wgpuRenderPassEncoderRelease(render);
        if (slot) slot->hashes.push_back(pass.shader.hash);
    }
    if (slot && !slot->hashes.empty()) {
        const auto pairs = static_cast<std::uint32_t>(slot->hashes.size());
        wgpuCommandEncoderResolveQuerySet(encoder, queries_, 0, pairs * 2, resolve_, 0);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, resolve_, 0, slot->buffer, 0, pairs * 2 * sizeof(std::uint64_t));
        slot->state = Slot::State::encoded;
    }
}

} // namespace openrts::viewer
