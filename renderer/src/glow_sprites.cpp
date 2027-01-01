// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/glow_sprites.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/screen_quads.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>

#include <glm/matrix.hpp>
#include "shader_code.hpp"

namespace openrts::renderer {
namespace {

struct FrameUniform {
    glm::mat4 view_projection;
    glm::vec4 right;
    glm::vec4 up;
    glm::vec4 eye;
};

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

// The built-in sprite: a white disc with a soft edge.
[[nodiscard]] std::vector<std::uint8_t> round_glow(std::uint32_t size) {
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
            const float dy = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
            const float r = std::sqrt(dx * dx + dy * dy);
            const float core = std::clamp((0.55f - r) / 0.2f, 0.0f, 1.0f);
            const float halo = std::clamp(1.0f - r, 0.0f, 1.0f);
            const float alpha = std::clamp(core + halo * halo * 0.35f, 0.0f, 1.0f);
            auto* p = &pixels[(static_cast<std::size_t>(y) * size + x) * 4];
            p[0] = p[1] = p[2] = 255;
            p[3] = static_cast<std::uint8_t>(alpha * 255.0f);
        }
    }
    return pixels;
}

} // namespace

bool paint_texture(const Rgba8ImageView& image) noexcept {
    if (!image.pixels) return false;
    const auto& pixels = *image.pixels;
    std::uint64_t shown = 0, light = 0;
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const std::uint64_t alpha = pixels[i + 3];
        shown += alpha;
        light += alpha * (std::max)({pixels[i], pixels[i + 1], pixels[i + 2]});
    }
    return shown > 0 && light * 10 < shown * 255; // under a tenth of full brightness
}

struct GlowSpriteRenderer::Impl {
    struct Texture {
        WgpuTexture texture;
        WGPUTextureView view = nullptr;
        WGPUBindGroup group = nullptr;
        // Paint (paint_texture): once more, premultiplied, its mipmaps made
        // from that, as the cab's screens have their characters. The file's
        // clear texels are white and its own mipmaps mix them into the
        // letters' edges: a light rim round each.
        WgpuTexture paint;
        WGPUTextureView paint_view = nullptr;
        WGPUBindGroup paint_group = nullptr;
    };
    WGPUDevice device = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPURenderPipeline pipeline = nullptr;      // GlowBlend::added
    WGPURenderPipeline over_pipeline = nullptr; // GlowBlend::over
    WGPURenderPipeline paint_pipeline = nullptr; // paint among lights added
    WGPURenderPipeline bloom_pipeline = nullptr; // render_bloom: single-sample HDR, added
    WGPUBuffer uniform = nullptr;
    WGPUSampler sampler = nullptr;
    std::vector<Texture> textures;
    WGPUBuffer instances = nullptr;
    std::uint64_t capacity = 0;
    float size_factor = light_size_factor;
    // The sprites of one texture, one after another: a draw each.
    struct Range {
        std::uint32_t texture{};
        std::uint32_t first{};
        std::uint32_t count{};
    };
    std::vector<Range> ranges;

    // The frame's uniform (the same for the scene's and the bloom's pass).
    void write_frame(const glm::mat4& projection, const glm::mat4& view, const float viewport_height) const {
        const glm::mat4 inverse = glm::inverse(view);
        FrameUniform frame{
            .view_projection = projection * view,
            .right = glm::vec4{view[0][0], view[1][0], view[2][0], 0.0f},
            .up = glm::vec4{view[0][1], view[1][1], view[2][1], frame_linear() ? 1.0f : 0.0f},
            .eye = glm::vec4{glm::vec3{inverse[3]}, 0.0f},
        };
        // A pixel's size a metre away: the view's height over the pixels (the
        // zoom included).
        frame.right.w = 2.0f / ((std::max)(projection[1][1], 1e-4f) * (std::max)(viewport_height, 1.0f));
        // RTS's fov / 45 at its installed FOV of 65 degrees, fixed (see set_sprites).
        frame.eye.w = size_factor;
        if (const auto queue = wgpuDeviceGetQueue(device)) {
            wgpuQueueWriteBuffer(queue, uniform, 0, &frame, sizeof(frame));
            wgpuQueueRelease(queue);
        }
    }

    ~Impl() {
        for (auto& texture : textures) {
            if (texture.group) wgpuBindGroupRelease(texture.group);
            if (texture.view) wgpuTextureViewRelease(texture.view);
            if (texture.paint_group) wgpuBindGroupRelease(texture.paint_group);
            if (texture.paint_view) wgpuTextureViewRelease(texture.paint_view);
        }
        if (instances) wgpuBufferRelease(instances);
        if (sampler) wgpuSamplerRelease(sampler);
        if (uniform) wgpuBufferRelease(uniform);
        if (pipeline) wgpuRenderPipelineRelease(pipeline);
        if (bloom_pipeline) wgpuRenderPipelineRelease(bloom_pipeline);
        if (over_pipeline) wgpuRenderPipelineRelease(over_pipeline);
        if (paint_pipeline) wgpuRenderPipelineRelease(paint_pipeline);
        if (layout) wgpuBindGroupLayoutRelease(layout);
    }

    [[nodiscard]] WGPUBindGroup texture_group(const WGPUTextureView view) const {
        std::array<WGPUBindGroupEntry, 3> entries{};
        entries[0].binding = 0;
        entries[0].buffer = uniform;
        entries[0].size = sizeof(FrameUniform);
        entries[1].binding = 1;
        entries[1].textureView = view;
        entries[2].binding = 2;
        entries[2].sampler = sampler;
        const WGPUBindGroupDescriptor descriptor{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        return wgpuDeviceCreateBindGroup(device, &descriptor);
    }

    std::uint32_t add(const Rgba8ImageView image, const bool light) {
        auto upload = upload_rgba8_texture(device, image, "light sprite");
        if (!upload.ok()) return 0;
        Texture texture{.texture = std::move(upload.texture)};
        texture.view = wgpuTextureCreateView(texture.texture.get(), nullptr);
        texture.group = texture_group(texture.view);
        if (light && paint_texture(image)) {
            auto levels = premultiplied_linear_levels(image.width, image.height, *image.pixels);
            if (!levels.empty()) {
                const std::vector<std::vector<std::uint8_t>> mips(std::make_move_iterator(levels.begin() + 1),
                                                                  std::make_move_iterator(levels.end()));
                auto paint = upload_rgba8_texture(device, {.width = image.width, .height = image.height, .pixels = &levels[0], .mips = &mips},
                                                  "light sprite (paint)", WGPUTextureFormat_RGBA8UnormSrgb);
                if (paint.ok()) {
                    texture.paint = std::move(paint.texture);
                    texture.paint_view = wgpuTextureCreateView(texture.paint.get(), nullptr);
                    texture.paint_group = texture_group(texture.paint_view);
                }
            }
        }
        textures.push_back(std::move(texture));
        return static_cast<std::uint32_t>(textures.size() - 1);
    }

    // One range's sprites, whatever the pipeline set.
    void draw(const WGPURenderPassEncoder pass, const WGPUBindGroup group, const Range& range) const {
        wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, 6, range.count, 0, range.first);
    }
};

GlowSpriteRenderer::GlowSpriteRenderer(const WGPUDevice device, const WGPUTextureFormat target_format)
    : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    std::array<WGPUBindGroupLayoutEntry, 3> entries{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment; // the fragment: the frame's encoding
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[0].buffer.minBindingSize = sizeof(FrameUniform);
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Fragment;
    entries[1].texture.sampleType = WGPUTextureSampleType_Float;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Fragment;
    entries[2].sampler.type = WGPUSamplerBindingType_Filtering;
    const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
    impl.layout = wgpuDeviceCreateBindGroupLayout(device, &layout_descriptor);
    const WGPUBufferDescriptor uniform_descriptor{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst,
                                                  .size = sizeof(FrameUniform)};
    impl.uniform = wgpuDeviceCreateBuffer(device, &uniform_descriptor);
    WGPUSamplerDescriptor sampler{};
    sampler.addressModeU = WGPUAddressMode_ClampToEdge;
    sampler.addressModeV = WGPUAddressMode_ClampToEdge;
    sampler.addressModeW = WGPUAddressMode_ClampToEdge;
    sampler.magFilter = WGPUFilterMode_Linear;
    sampler.minFilter = WGPUFilterMode_Linear;
    // Mipmapped as every RTS texture (0x44150C: GL_LINEAR_MIPMAP_LINEAR; the
    // ACE's levels come with the image, Rgba8ImageView::mips).
    sampler.mipmapFilter = WGPUMipmapFilterMode_Linear;
    sampler.lodMaxClamp = 32.0f;
    sampler.maxAnisotropy = 1;
    impl.sampler = wgpuDeviceCreateSampler(device, &sampler);

    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = wgsl_name(detail::shader_code("world/glow_sprites"))};
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
    const auto shader = wgpuDeviceCreateShaderModule(device, &shader_descriptor);
    const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.layout};
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
    const std::array<WGPUVertexAttribute, 9> attributes{{
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(GlowSprite, position), .shaderLocation = 0},
        {.format = WGPUVertexFormat_Float32, .offset = offsetof(GlowSprite, radius), .shaderLocation = 1},
        {.format = WGPUVertexFormat_Float32x4, .offset = offsetof(GlowSprite, uv), .shaderLocation = 2},
        {.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(GlowSprite, colour), .shaderLocation = 3},
        {.format = WGPUVertexFormat_Float32, .offset = offsetof(GlowSprite, far_scale), .shaderLocation = 4},
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(GlowSprite, axis_x), .shaderLocation = 5},
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(GlowSprite, axis_y), .shaderLocation = 6},
        {.format = WGPUVertexFormat_Float32, .offset = offsetof(GlowSprite, min_pixels), .shaderLocation = 7},
        {.format = WGPUVertexFormat_Float32, .offset = offsetof(GlowSprite, spread_light), .shaderLocation = 8},
    }};
    const WGPUVertexBufferLayout vertex_layout{
        .stepMode = WGPUVertexStepMode_Instance,
        .arrayStride = sizeof(GlowSprite),
        .attributeCount = attributes.size(),
        .attributes = attributes.data(),
    };
    constexpr WGPUStencilFaceState keep{
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = WGPUStencilOperation_Keep,
    };
    const WGPUDepthStencilState depth{
        .format = depth_format,
        .depthWriteEnabled = WGPUOptionalBool_False,
        .depthCompare = depth_nearer_or_equal,
        .stencilFront = keep,
        .stencilBack = keep,
        .stencilReadMask = ~0u,
        .stencilWriteMask = ~0u,
    };
    const WGPUBlendState additive{
        .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_One},
        .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_Zero, .dstFactor = WGPUBlendFactor_One},
    };
    // RTS's light loop (0x449818) blends with the frame's standing
    // GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA: premultiplied, One / OneMinusSrcAlpha.
    const WGPUBlendState over{
        .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
        .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_Zero, .dstFactor = WGPUBlendFactor_One},
    };
    struct Kind {
        WGPURenderPipeline Impl::*pipeline;
        const char* entry;
        const WGPUBlendState* blend;
    };
    for (const auto& kind : {Kind{&Impl::pipeline, "fs_main", &additive}, Kind{&Impl::over_pipeline, "fs_over", &over},
                             Kind{&Impl::paint_pipeline, "fs_paint", &over}}) {
        const WGPUColorTargetState target{.format = target_format, .blend = kind.blend, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name(kind.entry), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .layout = pipeline_layout,
            .vertex = {.module = shader, .entryPoint = wgsl_name("vs_main"), .bufferCount = 1, .buffers = &vertex_layout},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .depthStencil = &depth,
            .multisample = scene_multisample(),
            .fragment = &fragment,
        };
        impl.*kind.pipeline = wgpuDeviceCreateRenderPipeline(device, &descriptor);
    }
    {
        // The bloom's source (BloomRenderer::begin_sources): one sample,
        // the HDR format, depth-tested against the camera's pre-pass.
        const WGPUColorTargetState target{.format = hdr_format, .blend = &additive, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name("fs_main"), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .layout = pipeline_layout,
            .vertex = {.module = shader, .entryPoint = wgsl_name("vs_main"), .bufferCount = 1, .buffers = &vertex_layout},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .depthStencil = &depth,
            .multisample = {.count = 1, .mask = ~0u},
            .fragment = &fragment,
        };
        impl.bloom_pipeline = wgpuDeviceCreateRenderPipeline(device, &descriptor);
    }
    wgpuPipelineLayoutRelease(pipeline_layout);
    wgpuShaderModuleRelease(shader);

    // Texture 0: the built-in round glow.
    const auto pixels = round_glow(64);
    impl.add({.width = 64, .height = 64, .pixels = &pixels}, false);
}

GlowSpriteRenderer::~GlowSpriteRenderer() = default;

bool GlowSpriteRenderer::ready() const noexcept {
    return impl_->pipeline && impl_->over_pipeline && impl_->paint_pipeline && !impl_->textures.empty();
}

std::uint32_t GlowSpriteRenderer::add_texture(const Rgba8ImageView image, const bool light) {
    return impl_->add(image, light);
}

void GlowSpriteRenderer::set_sprites(std::vector<GlowSprite> sprites) {
    put_sprites(sprites);
}

void GlowSpriteRenderer::put_sprites(const std::span<GlowSprite> sprites) {
    auto& impl = *impl_;
    for (auto& sprite : sprites) {
        if (sprite.texture >= impl.textures.size()) sprite.texture = 0;
    }
    // By texture, the paint last: a route board's lit strip, first used after
    // its letters, was laid over them (in the .eng the strip's light stands
    // before theirs).
    const auto before = [&](const GlowSprite& a, const GlowSprite& b) {
        const bool paint_a = impl.textures[a.texture].paint_group != nullptr, paint_b = impl.textures[b.texture].paint_group != nullptr;
        return paint_a != paint_b ? paint_b : a.texture < b.texture;
    };
    if (!std::is_sorted(sprites.begin(), sprites.end(), before)) std::stable_sort(sprites.begin(), sprites.end(), before);
    impl.ranges.clear();
    for (std::uint32_t i = 0; i < sprites.size(); ++i) {
        if (impl.ranges.empty() || impl.ranges.back().texture != sprites[i].texture)
            impl.ranges.push_back({.texture = sprites[i].texture, .first = i});
        ++impl.ranges.back().count;
    }
    if (sprites.empty()) return;
    const auto bytes = static_cast<std::uint64_t>(sprites.size_bytes());
    if (bytes > impl.capacity) {
        if (impl.instances) wgpuBufferRelease(impl.instances);
        impl.capacity = bytes * 2;
        const WGPUBufferDescriptor descriptor{.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst, .size = impl.capacity};
        impl.instances = wgpuDeviceCreateBuffer(impl.device, &descriptor);
    }
    if (const auto queue = wgpuDeviceGetQueue(impl.device)) {
        wgpuQueueWriteBuffer(queue, impl.instances, 0, sprites.data(), bytes);
        wgpuQueueRelease(queue);
    }
}

void GlowSpriteRenderer::render(const WGPURenderPassEncoder pass, const glm::mat4& projection, const glm::mat4& view,
                                const float viewport_height, const GlowBlend blend) {
    auto& impl = *impl_;
    if (!ready() || impl.ranges.empty()) return;
    impl.write_frame(projection, view, viewport_height);
    wgpuRenderPassEncoderSetPipeline(pass, blend == GlowBlend::over ? impl.over_pipeline : impl.pipeline);
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, impl.instances, 0, WGPU_WHOLE_SIZE);
    bool painting = false;
    for (const auto& range : impl.ranges) {
        const auto& texture = impl.textures[range.texture];
        const bool paint = blend == GlowBlend::added && texture.paint_group;
        if (paint && !painting) wgpuRenderPassEncoderSetPipeline(pass, impl.paint_pipeline); // the last ranges
        painting = paint;
        impl.draw(pass, paint ? texture.paint_group : texture.group, range);
    }
}

void GlowSpriteRenderer::render_bloom(const WGPURenderPassEncoder pass, const glm::mat4& projection, const glm::mat4& view,
                                      const float viewport_height) {
    auto& impl = *impl_;
    if (!impl.bloom_pipeline || !ready() || impl.ranges.empty()) return;
    impl.write_frame(projection, view, viewport_height);
    wgpuRenderPassEncoderSetPipeline(pass, impl.bloom_pipeline);
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, impl.instances, 0, WGPU_WHOLE_SIZE);
    for (const auto& range : impl.ranges) {
        const auto& texture = impl.textures[range.texture];
        if (texture.paint_group) break; // the last ranges: they give no light
        impl.draw(pass, texture.group, range);
    }
}

void GlowSpriteRenderer::set_size_factor(const float factor) noexcept {
    if (impl_) impl_->size_factor = factor;
}

} // namespace openrts::renderer
#endif
