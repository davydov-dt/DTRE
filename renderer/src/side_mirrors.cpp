// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/side_mirrors.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <utility>

#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/webgpu_context.hpp>

#include "shader_code.hpp"

namespace openrts::renderer {

namespace {

// Laid out as `Mirror` in shaders/world/side_mirror.wgsl.
struct MirrorUniform {
    glm::mat4 view_projection{1.0f};
    glm::vec4 eye{0.0f};
    glm::vec4 centre{0.0f};
    glm::vec4 normal{0.0f};
    glm::vec4 glass{0.0f};
    glm::vec4 across{0.0f};
    glm::vec4 down{0.0f};
};
constexpr std::uint64_t uniform_stride = 256;
static_assert(sizeof(MirrorUniform) <= uniform_stride);

[[nodiscard]] WGPUStringView name_of(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

} // namespace

struct SideMirrors::Impl {
    struct Image {
        WGPUTexture colour = nullptr, depth = nullptr, msaa = nullptr;
        WGPUTextureView colour_view = nullptr, depth_view = nullptr, msaa_view = nullptr;
        WGPUBindGroup group = nullptr;
        std::uint32_t width = 0, height = 0;

        void release() {
            if (group) wgpuBindGroupRelease(group);
            for (auto* view : {colour_view, depth_view, msaa_view})
                if (view) wgpuTextureViewRelease(view);
            for (auto* texture : {colour, depth, msaa})
                if (texture) wgpuTextureRelease(texture);
            *this = {};
        }
    };

    WGPUDevice device = nullptr;
    WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    WGPUBindGroupLayout layout = nullptr;
    WGPURenderPipeline pipeline = nullptr;
    WGPURenderPipeline mask = nullptr;
    WGPUSampler sampler = nullptr;
    WGPUBuffer uniforms = nullptr;
    WGPUBuffer vertices = nullptr;
    std::uint64_t vertex_room = 0;
    std::array<Image, side_mirror_images> images;
    std::vector<Shown> shown;
    struct Draw {
        std::size_t image{};
        std::uint32_t first{}, count{}, offset{};
    };
    std::vector<Draw> draws; // as render() drew them, for render_mask()

    ~Impl() {
        for (auto& image : images) image.release();
        for (auto* buffer : {uniforms, vertices})
            if (buffer) wgpuBufferRelease(buffer);
        if (sampler) wgpuSamplerRelease(sampler);
        for (auto* one : {pipeline, mask})
            if (one) wgpuRenderPipelineRelease(one);
        if (layout) wgpuBindGroupLayoutRelease(layout);
    }

    bool ensure(Image& image, const std::uint32_t width, const std::uint32_t height) {
        if (image.group && image.width == width && image.height == height) return true;
        image.release();
        const auto make = [&](WGPUTexture& texture, WGPUTextureView& view, const char* label, const WGPUTextureFormat of, const WGPUTextureUsage usage,
                              const std::uint32_t samples) {
            const WGPUTextureDescriptor descriptor{
                .label = name_of(label),
                .usage = usage,
                .dimension = WGPUTextureDimension_2D,
                .size = {width, height, 1},
                .format = of,
                .mipLevelCount = 1,
                .sampleCount = samples,
            };
            texture = wgpuDeviceCreateTexture(device, &descriptor);
            if (texture) view = wgpuTextureCreateView(texture, nullptr);
        };
        const auto samples = render_sample_count();
        make(image.colour, image.colour_view, "side mirror", format, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding, 1);
        make(image.depth, image.depth_view, "side mirror depth", depth_format, WGPUTextureUsage_RenderAttachment, samples);
        if (samples > 1) {
            make(image.msaa, image.msaa_view, "side mirror samples", format, WGPUTextureUsage_RenderAttachment, samples);
            clear_new_targets(device, {image.colour_view});
        }
        if (!image.colour_view || !image.depth_view || (samples > 1 && !image.msaa_view)) {
            image.release();
            return false;
        }
        std::array<WGPUBindGroupEntry, 3> entries{};
        entries[0] = {.binding = 0, .buffer = uniforms, .size = sizeof(MirrorUniform)};
        entries[1] = {.binding = 1, .textureView = image.colour_view};
        entries[2] = {.binding = 2, .sampler = sampler};
        const WGPUBindGroupDescriptor descriptor{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        image.group = wgpuDeviceCreateBindGroup(device, &descriptor);
        image.width = width;
        image.height = height;
        return image.group != nullptr;
    }

    [[nodiscard]] WGPURenderPipeline make_pipeline(const WGPUShaderModule shader, const WGPUPipelineLayout pipeline_layout, const bool for_mask) const {
        const WGPUVertexAttribute attribute{.format = WGPUVertexFormat_Float32x3, .offset = 0, .shaderLocation = 0};
        const WGPUVertexBufferLayout vertex_layout{
            .stepMode = WGPUVertexStepMode_Vertex, .arrayStride = sizeof(glm::vec3), .attributeCount = 1, .attributes = &attribute};
        constexpr WGPUStencilFaceState keep{.compare = WGPUCompareFunction_Always,
                                            .failOp = WGPUStencilOperation_Keep,
                                            .depthFailOp = WGPUStencilOperation_Keep,
                                            .passOp = WGPUStencilOperation_Keep};
        const WGPUDepthStencilState depth{.format = depth_format,
                                          .depthWriteEnabled = for_mask ? WGPUOptionalBool_False : WGPUOptionalBool_True,
                                          .depthCompare = depth_nearer_or_equal,
                                          .stencilFront = keep,
                                          .stencilBack = keep,
                                          .stencilReadMask = ~0u,
                                          .stencilWriteMask = ~0u};
        const WGPUBlendState over{
            .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_SrcAlpha, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
            .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha}};
        // The mask holds the rain's already: the greater of the two.
        const WGPUBlendState greater{
            .color = {.operation = WGPUBlendOperation_Max, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_One},
            .alpha = {.operation = WGPUBlendOperation_Max, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_One}};
        const WGPUColorTargetState target{
            .format = for_mask ? WGPUTextureFormat_R8Unorm : format, .blend = for_mask ? &greater : &over, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{
            .module = shader, .entryPoint = name_of(for_mask ? "fs_mask" : "fs_mirror"), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .label = name_of(for_mask ? "side mirror mask" : "side mirror"),
            .layout = pipeline_layout,
            .vertex = {.module = shader, .entryPoint = name_of("vs_mirror"), .bufferCount = 1, .buffers = &vertex_layout},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .depthStencil = &depth,
            .multisample = for_mask ? WGPUMultisampleState{.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false} : scene_multisample(),
            .fragment = &fragment,
        };
        return wgpuDeviceCreateRenderPipeline(device, &descriptor);
    }

    void draw(const WGPURenderPassEncoder pass, const WGPURenderPipeline with) const {
        wgpuRenderPassEncoderSetPipeline(pass, with);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertices, 0, WGPU_WHOLE_SIZE);
        for (const auto& one : draws) {
            wgpuRenderPassEncoderSetBindGroup(pass, 0, images[one.image].group, 1, &one.offset);
            wgpuRenderPassEncoderDraw(pass, one.count, 1, one.first, 0);
        }
    }
};

SideMirrors::SideMirrors(const WGPUDevice device, const WGPUTextureFormat format) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    impl.format = format;
    std::array<WGPUBindGroupLayoutEntry, 3> entries{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[0].buffer.hasDynamicOffset = true;
    entries[0].buffer.minBindingSize = sizeof(MirrorUniform);
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Fragment;
    entries[1].texture.sampleType = WGPUTextureSampleType_Float;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Fragment;
    entries[2].sampler.type = WGPUSamplerBindingType_Filtering;
    const WGPUBindGroupLayoutDescriptor layout{.entryCount = entries.size(), .entries = entries.data()};
    impl.layout = wgpuDeviceCreateBindGroupLayout(device, &layout);
    const WGPUBufferDescriptor uniforms{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = uniform_stride * side_mirror_images};
    impl.uniforms = wgpuDeviceCreateBuffer(device, &uniforms);
    WGPUSamplerDescriptor sampler{};
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = WGPUAddressMode_ClampToEdge;
    sampler.magFilter = sampler.minFilter = WGPUFilterMode_Linear;
    sampler.mipmapFilter = WGPUMipmapFilterMode_Nearest;
    sampler.lodMaxClamp = 32.0f;
    sampler.maxAnisotropy = 1;
    impl.sampler = wgpuDeviceCreateSampler(device, &sampler);
    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = name_of(detail::shader_code("world/side_mirror"))};
    const WGPUShaderModuleDescriptor module{.nextInChain = &source.chain};
    const auto shader = wgpuDeviceCreateShaderModule(device, &module);
    const WGPUPipelineLayoutDescriptor pipeline_layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.layout};
    const auto pipelines = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout);
    if (shader && pipelines) {
        impl.pipeline = impl.make_pipeline(shader, pipelines, false);
        impl.mask = impl.make_pipeline(shader, pipelines, true);
    }
    if (pipelines) wgpuPipelineLayoutRelease(pipelines);
    if (shader) wgpuShaderModuleRelease(shader);
}

SideMirrors::~SideMirrors() = default;

bool SideMirrors::ready() const noexcept {
    return impl_->pipeline && impl_->mask && impl_->uniforms && impl_->sampler;
}

WGPURenderPassEncoder SideMirrors::begin(const WGPUCommandEncoder encoder, const std::size_t image, const std::uint32_t width, const std::uint32_t height,
                                         const glm::vec4& clear) {
    if (!ready() || image >= side_mirror_images || width == 0 || height == 0) return nullptr;
    auto& into = impl_->images[image];
    if (!impl_->ensure(into, width, height)) return nullptr;
    const WGPURenderPassColorAttachment colour{
        .view = into.msaa_view ? into.msaa_view : into.colour_view,
        .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
        .resolveTarget = into.msaa_view ? into.colour_view : nullptr,
        .loadOp = WGPULoadOp_Clear,
        .storeOp = into.msaa_view ? WGPUStoreOp_Discard : WGPUStoreOp_Store,
        .clearValue = {.r = clear.r, .g = clear.g, .b = clear.b, .a = clear.a},
    };
    const WGPURenderPassDepthStencilAttachment depth{
        .view = into.depth_view,
        .depthLoadOp = WGPULoadOp_Clear,
        .depthStoreOp = WGPUStoreOp_Discard,
        .depthClearValue = depth_clear_value,
        .depthReadOnly = false,
        .stencilLoadOp = WGPULoadOp_Undefined,
        .stencilStoreOp = WGPUStoreOp_Undefined,
        .stencilReadOnly = true,
    };
    const auto timestamps = render_pass_timestamps(GpuPass::side_mirrors);
    const WGPURenderPassDescriptor descriptor{
        .label = name_of("side mirror"),
        .colorAttachmentCount = 1,
        .colorAttachments = &colour,
        .depthStencilAttachment = &depth,
        .timestampWrites = timestamps ? &*timestamps : nullptr,
    };
    return wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
}

void SideMirrors::show(std::vector<Shown> shown) {
    impl_->shown = std::move(shown);
    impl_->draws.clear();
}

bool SideMirrors::any() const noexcept {
    return !impl_->shown.empty();
}

void SideMirrors::render(const WGPURenderPassEncoder pass, const glm::mat4& view_projection, const glm::vec3& eye) {
    auto& impl = *impl_;
    impl.draws.clear();
    if (impl.shown.empty() || !ready()) return;
    std::vector<glm::vec3> points;
    std::vector<std::byte> uniforms(uniform_stride * side_mirror_images);
    for (const auto& one : impl.shown) {
        if (impl.draws.size() >= side_mirror_images) break;
        if (one.image >= side_mirror_images || !impl.images[one.image].group || one.points.empty()) continue;
        const auto& w = one.window;
        const auto size = w.high - w.low;
        const MirrorUniform uniform{
            .view_projection = view_projection,
            .eye = glm::vec4{eye, frame_linear() ? 1.0f : 0.0f},
            .centre = glm::vec4{w.centre, one.share},
            .normal = glm::vec4{w.normal, 0.0f},
            .glass = glm::vec4{one.normal, 0.0f},
            .across = glm::vec4{w.right / size.x, -w.low.x / size.x},
            .down = glm::vec4{-w.up / size.y, 1.0f + w.low.y / size.y},
        };
        const auto offset = uniform_stride * impl.draws.size();
        std::memcpy(uniforms.data() + offset, &uniform, sizeof(uniform));
        impl.draws.push_back({one.image, static_cast<std::uint32_t>(points.size()), static_cast<std::uint32_t>(one.points.size()), static_cast<std::uint32_t>(offset)});
        points.insert(points.end(), one.points.begin(), one.points.end());
    }
    if (impl.draws.empty()) return;
    const std::uint64_t bytes = points.size() * sizeof(glm::vec3);
    if (!impl.vertices || impl.vertex_room < bytes) {
        if (impl.vertices) wgpuBufferRelease(impl.vertices);
        impl.vertex_room = (std::max)(bytes * 2, std::uint64_t{4096});
        const WGPUBufferDescriptor descriptor{.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst, .size = impl.vertex_room};
        impl.vertices = wgpuDeviceCreateBuffer(impl.device, &descriptor);
    }
    if (!impl.vertices) {
        impl.draws.clear();
        return;
    }
    const auto queue = wgpuDeviceGetQueue(impl.device);
    wgpuQueueWriteBuffer(queue, impl.vertices, 0, points.data(), bytes);
    wgpuQueueWriteBuffer(queue, impl.uniforms, 0, uniforms.data(), uniform_stride * impl.draws.size());
    wgpuQueueRelease(queue);
    impl.draw(pass, impl.pipeline);
}

bool SideMirrors::render_mask(const WGPURenderPassEncoder pass) {
    if (impl_->draws.empty() || !impl_->mask) return false;
    impl_->draw(pass, impl_->mask);
    return true;
}

} // namespace openrts::renderer
#endif
