// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/light_shafts.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <algorithm>
#include <array>
#include <string>
#include <utility>

#include <glm/geometric.hpp>

#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/lamp_air.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include "shader_code.hpp"
#include "shader_loops.hpp"

namespace openrts::renderer {
namespace {

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

struct ShaftUniform {
    glm::mat4 inv_view_projection{1.0f};
    glm::mat4 to_room{1.0f};
    glm::vec4 eye{};
    glm::vec4 room_lower{};
    glm::vec4 room_upper{};
    glm::vec4 sizes{};
    glm::vec4 march{};
    glm::vec4 beams[12]{}; // each: apex + reach, axis + tangent, colour
    glm::vec4 beam{};      // x: beams, y: the air's scattering (per metre), z: the air's for the lamps in it
    glm::vec4 history{};   // x: 1 with the last frame's shafts and the motion, y: the history's weight
};

constexpr WGPUTextureFormat shaft_format = WGPUTextureFormat_RGBA16Float;

struct Image {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
    std::uint32_t width = 0, height = 0;
    void release() {
        if (view) wgpuTextureViewRelease(view);
        if (texture) wgpuTextureRelease(texture);
        view = nullptr;
        texture = nullptr;
        width = height = 0;
    }
    void ensure(const WGPUDevice device, const std::uint32_t w, const std::uint32_t h, const char* label) {
        if (texture && width == w && height == h) return;
        release();
        const WGPUTextureDescriptor descriptor{
            .label = wgsl_name(label),
            .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = w, .height = h, .depthOrArrayLayers = 1},
            .format = shaft_format,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        texture = wgpuDeviceCreateTexture(device, &descriptor);
        if (texture) view = wgpuTextureCreateView(texture, nullptr);
        width = w;
        height = h;
    }
};

} // namespace

struct LightShaftRenderer::Impl {
    WGPUDevice device = nullptr;
    WGPUBindGroupLayout layout = nullptr;         // group 0 of every pass but the way up
    WGPUBindGroupLayout up_layout = nullptr;      // group 0 of the way up (the history, the motion)
    WGPUSampler sampler = nullptr;                // the history's
    WGPUBindGroupLayout effects_layout = nullptr; // group 1 of the march (the effects')
    WGPURenderPipeline march = nullptr;
    WGPURenderPipeline blur_x = nullptr;
    WGPURenderPipeline blur_y = nullptr;
    WGPURenderPipeline up = nullptr;
    // The lamps' light in the air (lamp_air.hpp), made when first asked for:
    // group 0 as the others' and the lamps, the copy they are added to, the
    // lamps' rectangles.
    WGPUBindGroupLayout lamp_layout = nullptr;
    WGPURenderPipeline copy = nullptr;
    WGPURenderPipeline lamp = nullptr;
    WGPUBuffer lamps = nullptr;
    WGPUBuffer rects = nullptr;
    bool lamps_tried = false;
    LampAirStats lamp_stats;
    WGPUBuffer uniform = nullptr;
    Image a, b;
    // The frame's shafts, this one's and the last one's in turn (`current`
    // the last written); `still` stands for the motion without one.
    std::array<Image, 2> full;
    std::size_t current = 0;
    Image still;
    bool had_last = false;
    glm::vec3 last_eye{};

    ~Impl() {
        a.release();
        b.release();
        for (auto& f : full) f.release();
        still.release();
        for (auto* p : {march, blur_x, blur_y, up, copy, lamp})
            if (p) wgpuRenderPipelineRelease(p);
        for (auto* buffer : {lamps, rects})
            if (buffer) wgpuBufferRelease(buffer);
        if (lamp_layout) wgpuBindGroupLayoutRelease(lamp_layout);
        if (uniform) wgpuBufferRelease(uniform);
        if (sampler) wgpuSamplerRelease(sampler);
        if (effects_layout) wgpuBindGroupLayoutRelease(effects_layout);
        if (up_layout) wgpuBindGroupLayoutRelease(up_layout);
        if (layout) wgpuBindGroupLayoutRelease(layout);
    }

    WGPURenderPipeline pipeline(const std::string& code, const char* entry, const bool with_effects, WGPUBindGroupLayout own = nullptr) {
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {.data = code.c_str(), .length = code.size()}};
        const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain, .label = wgsl_name("light shafts")};
        const auto shader = detail::create_own_shader_module(device, &shader_descriptor);
        if (!shader) return nullptr;
        const WGPUBindGroupLayout layouts[] = {own ? own : layout, effects_layout};
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = with_effects ? 2u : 1u, .bindGroupLayouts = layouts};
        const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        const WGPUColorTargetState target{.format = shaft_format, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name(entry), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .label = wgsl_name(entry),
            .layout = pipeline_layout,
            .vertex = {.module = shader, .entryPoint = wgsl_name("vs_main")},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .multisample = {.count = 1, .mask = ~0u},
            .fragment = &fragment,
        };
        const auto made = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        wgpuPipelineLayoutRelease(pipeline_layout);
        wgpuShaderModuleRelease(shader);
        return made;
    }

    // The lamps' pipelines, at the first lamp drawn; false when they cannot be made.
    [[nodiscard]] bool ensure_lamps() {
        if (lamps_tried) return copy && lamp && lamps && rects;
        lamps_tried = true;
        std::array<WGPUBindGroupLayoutEntry, 4> entries{};
        entries[0].binding = 0;
        entries[0].visibility = WGPUShaderStage_Fragment;
        entries[0].buffer.type = WGPUBufferBindingType_Uniform;
        entries[0].buffer.minBindingSize = sizeof(ShaftUniform);
        entries[1].binding = 1;
        entries[1].visibility = WGPUShaderStage_Fragment;
        entries[1].texture.sampleType = WGPUTextureSampleType_Depth;
        entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
        entries[2].binding = 2;
        entries[2].visibility = WGPUShaderStage_Fragment;
        entries[2].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        entries[2].texture.viewDimension = WGPUTextureViewDimension_2D;
        entries[3].binding = 3;
        entries[3].visibility = WGPUShaderStage_Fragment;
        entries[3].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        entries[3].buffer.minBindingSize = sizeof(LampInAir);
        const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
        lamp_layout = wgpuDeviceCreateBindGroupLayout(device, &layout_descriptor);
        const WGPUBufferDescriptor lamp_buffer{.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, .size = lamps_in_air_most * sizeof(LampInAir)};
        lamps = wgpuDeviceCreateBuffer(device, &lamp_buffer);
        const WGPUBufferDescriptor rect_buffer{.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst, .size = lamps_in_air_most * sizeof(glm::vec4)};
        rects = wgpuDeviceCreateBuffer(device, &rect_buffer);
        if (!lamp_layout || !lamps || !rects) return false;
        const std::string code = std::string(detail::shader_code("common/effects_struct")) + detail::shader_code("common/mist") + detail::shader_code("effects/light_shafts_common")
            + detail::shader_code("effects/light_shafts_lamps");
        copy = pipeline(code, "fs_copy", false, lamp_layout);
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {.data = code.c_str(), .length = code.size()}};
        const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain, .label = wgsl_name("lamps in the air")};
        const auto shader = detail::create_own_shader_module(device, &shader_descriptor);
        if (!shader) return false;
        const WGPUBindGroupLayout layouts[] = {lamp_layout, effects_layout};
        const WGPUPipelineLayoutDescriptor pipeline_descriptor{.bindGroupLayoutCount = 2, .bindGroupLayouts = layouts};
        const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_descriptor);
        // Added to what is there; the distances (alpha) kept.
        const WGPUBlendState added{
            .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_One},
            .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_Zero, .dstFactor = WGPUBlendFactor_One},
        };
        const WGPUColorTargetState target{.format = shaft_format,
                                          .blend = &added,
                                          .writeMask = WGPUColorWriteMask_Red | WGPUColorWriteMask_Green | WGPUColorWriteMask_Blue};
        const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name("fs_lamp"), .targetCount = 1, .targets = &target};
        const WGPUVertexAttribute rect{.format = WGPUVertexFormat_Float32x4, .offset = 0, .shaderLocation = 0};
        const WGPUVertexBufferLayout rect_layout{
            .stepMode = WGPUVertexStepMode_Instance, .arrayStride = sizeof(glm::vec4), .attributeCount = 1, .attributes = &rect};
        const WGPURenderPipelineDescriptor descriptor{
            .label = wgsl_name("lamps in the air"),
            .layout = pipeline_layout,
            .vertex = {.module = shader, .entryPoint = wgsl_name("vs_lamp"), .bufferCount = 1, .buffers = &rect_layout},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .multisample = {.count = 1, .mask = ~0u},
            .fragment = &fragment,
        };
        lamp = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        wgpuPipelineLayoutRelease(pipeline_layout);
        wgpuShaderModuleRelease(shader);
        return copy && lamp;
    }

    // The image marched (`from`) into `to` with the lamps' light added.
    void lamp_pass(const WGPUCommandEncoder encoder, const WGPUTextureView depth, const WGPUTextureView from, const WGPUTextureView to,
                   const WGPUBindGroup effects, const std::uint32_t count) const {
        std::array<WGPUBindGroupEntry, 4> entries{};
        entries[0].binding = 0;
        entries[0].buffer = uniform;
        entries[0].size = sizeof(ShaftUniform);
        entries[1].binding = 1;
        entries[1].textureView = depth;
        entries[2].binding = 2;
        entries[2].textureView = from;
        entries[3].binding = 3;
        entries[3].buffer = lamps;
        entries[3].size = lamps_in_air_most * sizeof(LampInAir);
        const WGPUBindGroupDescriptor group_descriptor{.layout = lamp_layout, .entryCount = entries.size(), .entries = entries.data()};
        const auto own = wgpuDeviceCreateBindGroup(device, &group_descriptor);
        const WGPURenderPassColorAttachment colour{
            .view = to,
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .loadOp = WGPULoadOp_Clear,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = {0.0, 0.0, 0.0, 0.0},
        };
        const auto timestamps = render_pass_timestamps(GpuPass::lamp_air);
        const WGPURenderPassDescriptor descriptor{
            .colorAttachmentCount = 1, .colorAttachments = &colour, .timestampWrites = timestamps ? &*timestamps : nullptr};
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, own, 0, nullptr);
        wgpuRenderPassEncoderSetPipeline(pass, copy);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderSetPipeline(pass, lamp);
        wgpuRenderPassEncoderSetBindGroup(pass, 1, effects, 0, nullptr);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, rects, 0, count * sizeof(glm::vec4));
        wgpuRenderPassEncoderDraw(pass, 6, count, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        if (own) wgpuBindGroupRelease(own);
    }

    [[nodiscard]] WGPUBindGroup group(const WGPUTextureView depth, const WGPUTextureView input) const {
        std::array<WGPUBindGroupEntry, 3> entries{};
        entries[0].binding = 0;
        entries[0].buffer = uniform;
        entries[0].size = sizeof(ShaftUniform);
        entries[1].binding = 1;
        entries[1].textureView = depth;
        entries[2].binding = 2;
        entries[2].textureView = input;
        const WGPUBindGroupDescriptor descriptor{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        return wgpuDeviceCreateBindGroup(device, &descriptor);
    }

    [[nodiscard]] WGPUBindGroup up_group(const WGPUTextureView depth, const WGPUTextureView input, const WGPUTextureView history,
                                         const WGPUTextureView motion) const {
        std::array<WGPUBindGroupEntry, 6> entries{};
        entries[0].binding = 0;
        entries[0].buffer = uniform;
        entries[0].size = sizeof(ShaftUniform);
        entries[1].binding = 1;
        entries[1].textureView = depth;
        entries[2].binding = 2;
        entries[2].textureView = input;
        entries[3].binding = 3;
        entries[3].textureView = history;
        entries[4].binding = 4;
        entries[4].textureView = motion;
        entries[5].binding = 5;
        entries[5].sampler = sampler;
        const WGPUBindGroupDescriptor descriptor{.layout = up_layout, .entryCount = entries.size(), .entries = entries.data()};
        return wgpuDeviceCreateBindGroup(device, &descriptor);
    }

    void pass(const WGPUCommandEncoder encoder, const WGPUTextureView target, const WGPURenderPipeline pipeline, const WGPUBindGroup own,
              const WGPUBindGroup effects, const bool timed) const {
        const WGPURenderPassColorAttachment colour{
            .view = target,
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .loadOp = WGPULoadOp_Clear,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = {0.0, 0.0, 0.0, 0.0},
        };
        const auto timestamps = timed ? render_pass_timestamps(GpuPass::light_shafts) : std::nullopt;
        const WGPURenderPassDescriptor descriptor{
            .colorAttachmentCount = 1, .colorAttachments = &colour, .timestampWrites = timestamps ? &*timestamps : nullptr};
        const auto encoded = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(encoded, pipeline);
        wgpuRenderPassEncoderSetBindGroup(encoded, 0, own, 0, nullptr);
        if (effects) wgpuRenderPassEncoderSetBindGroup(encoded, 1, effects, 0, nullptr);
        wgpuRenderPassEncoderDraw(encoded, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(encoded);
        wgpuRenderPassEncoderRelease(encoded);
    }
};

LightShaftRenderer::LightShaftRenderer(const WGPUDevice device) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    std::array<WGPUBindGroupLayoutEntry, 3> entries{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Fragment;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[0].buffer.minBindingSize = sizeof(ShaftUniform);
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Fragment;
    entries[1].texture.sampleType = WGPUTextureSampleType_Depth;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Fragment;
    entries[2].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    entries[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
    impl.layout = wgpuDeviceCreateBindGroupLayout(device, &layout_descriptor);
    // The way up's: the same three, the last frame's shafts (filtered), the
    // motion and a sampler.
    std::array<WGPUBindGroupLayoutEntry, 6> up_entries{};
    std::copy(entries.begin(), entries.end(), up_entries.begin());
    up_entries[3].binding = 3;
    up_entries[3].visibility = WGPUShaderStage_Fragment;
    up_entries[3].texture.sampleType = WGPUTextureSampleType_Float;
    up_entries[3].texture.viewDimension = WGPUTextureViewDimension_2D;
    up_entries[4].binding = 4;
    up_entries[4].visibility = WGPUShaderStage_Fragment;
    up_entries[4].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    up_entries[4].texture.viewDimension = WGPUTextureViewDimension_2D;
    up_entries[5].binding = 5;
    up_entries[5].visibility = WGPUShaderStage_Fragment;
    up_entries[5].sampler.type = WGPUSamplerBindingType_Filtering;
    const WGPUBindGroupLayoutDescriptor up_descriptor{.entryCount = up_entries.size(), .entries = up_entries.data()};
    impl.up_layout = wgpuDeviceCreateBindGroupLayout(device, &up_descriptor);
    const WGPUSamplerDescriptor sampler{.addressModeU = WGPUAddressMode_ClampToEdge,
                                        .addressModeV = WGPUAddressMode_ClampToEdge,
                                        .addressModeW = WGPUAddressMode_ClampToEdge,
                                        .magFilter = WGPUFilterMode_Linear,
                                        .minFilter = WGPUFilterMode_Linear,
                                        .mipmapFilter = WGPUMipmapFilterMode_Nearest,
                                        .lodMinClamp = 0.0f,
                                        .lodMaxClamp = 1.0f,
                                        .maxAnisotropy = 1};
    impl.sampler = wgpuDeviceCreateSampler(device, &sampler);
    impl.still.ensure(device, 1, 1, "light shafts: no motion");
    impl.effects_layout = create_scene_effects_layout(device);
    const WGPUBufferDescriptor buffer{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(ShaftUniform)};
    impl.uniform = wgpuDeviceCreateBuffer(device, &buffer);
    if (!impl.layout || !impl.up_layout || !impl.sampler || !impl.still.view || !impl.effects_layout || !impl.uniform) return;
    const std::string march = std::string(detail::shader_code("common/effects_struct")) + detail::shader_code("effects/light_shafts_common") + detail::shader_code("effects/sun_in_air")
        + detail::shader_code("effects/light_shafts_march");
    const std::string filter = std::string(detail::shader_code("effects/light_shafts_common")) + detail::shader_code("effects/light_shafts_filter");
    const std::string up = std::string(detail::shader_code("effects/light_shafts_common")) + detail::shader_code("effects/light_shafts_up");
    impl.march = impl.pipeline(march, "fs_march", true);
    impl.blur_x = impl.pipeline(filter, "fs_blur_x", false);
    impl.blur_y = impl.pipeline(filter, "fs_blur_y", false);
    impl.up = impl.pipeline(up, "fs_up", false, impl.up_layout);
}

LightShaftRenderer::~LightShaftRenderer() = default;

WGPUTexture LightShaftRenderer::texture() const noexcept {
    return impl_->full[impl_->current].texture;
}

LightShaftRenderer::LampAirStats LightShaftRenderer::lamp_air() const noexcept { return impl_->lamp_stats; }

bool LightShaftRenderer::ready() const noexcept {
    const auto& impl = *impl_;
    return impl.march && impl.blur_x && impl.blur_y && impl.up && impl.uniform;
}

WGPUTextureView LightShaftRenderer::render(const WGPUCommandEncoder encoder, const WGPUBindGroup effects, const WGPUTextureView depth,
                                           const LightShaftFrame& frame) {
    auto& impl = *impl_;
    if (!ready() || !effects || !depth || frame.width == 0 || frame.height == 0) return nullptr;
    const std::uint32_t half_w = (std::max)((frame.width + 1) / 2, 1u), half_h = (std::max)((frame.height + 1) / 2, 1u);
    const auto in_air = lamps_in_air(frame.lamps, {.view = frame.view,
                                                   .projection = frame.projection,
                                                   .eye = frame.eye,
                                                   .width = half_w,
                                                   .height = half_h,
                                                   .air = frame.air,
                                                   .mist = frame.mist,
                                                   .air_strength = frame.air_strength,
                                                   .strength = frame.lamp_strength,
                                                   .daylight = frame.daylight});
    const bool lamps = in_air.any() && impl.ensure_lamps();
    impl.lamp_stats = {lamps ? in_air.lamps.size() : 0, lamps ? in_air.covered : 0.0f};
    if (!lamps && !(frame.strength > 0.0f) && !frame.beams.any()) {
        impl.had_last = false; // nothing lights the air: no pass at all
        return nullptr;
    }
    impl.a.ensure(impl.device, half_w, half_h, "light shafts a");
    impl.b.ensure(impl.device, half_w, half_h, "light shafts b");
    const bool same_size = impl.full[0].width == frame.width && impl.full[0].height == frame.height;
    impl.full[0].ensure(impl.device, frame.width, frame.height, "light shafts");
    impl.full[1].ensure(impl.device, frame.width, frame.height, "light shafts (the last frame's)");
    if (!impl.a.view || !impl.b.view || !impl.full[0].view || !impl.full[1].view) return nullptr;
    // This frame's into the other image, the last one's read: with the
    // motion, the same size, and no jump of the eye (a cut).
    const std::size_t now = impl.current ^ 1u;
    const bool history = frame.motion && impl.had_last && same_size && glm::distance(frame.eye, impl.last_eye) < 30.0f;

    const float strength = std::clamp(frame.strength, 0.0f, 4.0f);
    const float fog_end = frame.fog_end > 1.0f ? frame.fog_end : 3000.0f;
    ShaftUniform u;
    u.inv_view_projection = glm::inverse(frame.projection * frame.view);
    u.eye = glm::vec4{frame.eye, frame.room ? 1.0f : 0.0f};
    // Outdoors a dust of 1/1500 per metre and half of RTS's haze; in a room
    // 0.3 per metre (a beam through a window shows over a metre).
    const float outdoor = strength * (1.0f / 1500.0f + 0.5f / fog_end);
    const float indoor = strength * 0.3f;
    if (frame.room) {
        u.to_room = frame.room->to_room;
        u.room_lower = glm::vec4{frame.room->lower, indoor};
        u.room_upper = glm::vec4{frame.room->upper, outdoor};
    } else {
        u.room_lower = glm::vec4{0.0f, 0.0f, 0.0f, 0.0f};
        u.room_upper = glm::vec4{0.0f, 0.0f, 0.0f, outdoor};
    }
    u.sizes = glm::vec4{static_cast<float>(half_w), static_cast<float>(half_h), static_cast<float>(frame.width),
                        static_cast<float>(frame.height)};
    u.march = glm::vec4{(std::max)(frame.shadow_distance, 10.0f), 1500.0f, strength > 0.0f ? 1.0f : 0.0f, 0.0f};
    const auto beams = (std::min)(frame.beams.count, static_cast<std::uint32_t>(frame.beams.beams.size()));
    for (std::uint32_t k = 0; k < beams; ++k) {
        const auto& b = frame.beams.beams[k];
        u.beams[k * 3] = glm::vec4{b.apex, b.reach};
        u.beams[k * 3 + 1] = glm::vec4{b.axis, b.tangent};
        u.beams[k * 3 + 2] = glm::vec4{b.colour, 0.0f};
    }
    u.beam = glm::vec4{frame.beams.air > 0.0f ? static_cast<float>(beams) : 0.0f, frame.beams.air, frame.air, frame.air_strength};
    // 0.9 of the last: about ten frames, more than the jitter's 8 phases.
    u.history = glm::vec4{history ? 1.0f : 0.0f, 0.9f, 0.0f, 0.0f};
    if (const auto queue = wgpuDeviceGetQueue(impl.device)) {
        wgpuQueueWriteBuffer(queue, impl.uniform, 0, &u, sizeof(u));
        if (lamps) {
            wgpuQueueWriteBuffer(queue, impl.lamps, 0, in_air.lamps.data(), in_air.lamps.size() * sizeof(LampInAir));
            wgpuQueueWriteBuffer(queue, impl.rects, 0, in_air.rects.data(), in_air.rects.size() * sizeof(glm::vec4));
        }
        wgpuQueueRelease(queue);
    }
    // Marched into a; with lamps in the air on into b with their light, the
    // two blurs then the other way round.
    const auto march_group = impl.group(depth, impl.b.view);
    impl.pass(encoder, impl.a.view, impl.march, march_group, effects, true);
    auto from = impl.a.view, other = impl.b.view;
    if (lamps) {
        impl.lamp_pass(encoder, depth, from, other, effects, static_cast<std::uint32_t>(in_air.lamps.size()));
        std::swap(from, other);
    }
    const auto blur_x_group = impl.group(depth, from);
    const auto blur_y_group = impl.group(depth, other);
    const auto up_group = impl.up_group(depth, from, impl.full[impl.current].view, frame.motion ? frame.motion : impl.still.view);
    impl.pass(encoder, other, impl.blur_x, blur_x_group, nullptr, false);
    impl.pass(encoder, from, impl.blur_y, blur_y_group, nullptr, false);
    impl.pass(encoder, impl.full[now].view, impl.up, up_group, nullptr, false);
    for (auto* g : {march_group, blur_x_group, blur_y_group, up_group})
        if (g) wgpuBindGroupRelease(g);
    impl.current = now;
    impl.had_last = true;
    impl.last_eye = frame.eye;
    return impl.full[now].view;
}

} // namespace openrts::renderer
#endif
