// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "rml_render.hpp"

#if defined(OPENRTS_HAS_WGPU) && defined(OPENRTS_HAS_RMLUI)
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <iostream>

#include <RmlUi/Core/Vertex.h>
#include <openrts/renderer/webgpu_context.hpp>
#include <openrts/renderer/webgpu_texture.hpp>

namespace openrts::viewer {
namespace {

constexpr WGPUTextureFormat image_format = WGPUTextureFormat_RGBA8Unorm;
// A draw's uniform: its transform (the image's projection times RmlUi's
// transform) and its translation; one slot each, dynamic offsets.
constexpr std::uint64_t uniform_slot = 256;

struct DrawUniform {
    std::array<float, 16> transform{};
    std::array<float, 4> translation{}; // x, y, unused, unused
};
static_assert(sizeof(DrawUniform) <= uniform_slot);

// The documents' geometry: colour and texture premultiplied, blended over
// what is drawn (RmlUi's own backends: One, OneMinusSrcAlpha). Colour stays
// display-encoded, blended as a web page is, as RmlUi's authors expect.
constexpr const char* draw_shader = R"(
struct Draw {
    transform: mat4x4<f32>,
    translation: vec4<f32>,
};
@group(0) @binding(0) var<uniform> draw: Draw;
@group(1) @binding(0) var image: texture_2d<f32>;
@group(1) @binding(1) var image_sampler: sampler;

struct VertexIn {
    @location(0) position: vec2<f32>,
    @location(1) colour: vec4<f32>,
    @location(2) uv: vec2<f32>,
};
struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) colour: vec4<f32>,
    @location(1) uv: vec2<f32>,
};

@vertex
fn vs_main(input: VertexIn) -> VertexOut {
    let p = draw.transform * vec4<f32>(input.position + draw.translation.xy, 0.0, 1.0);
    var out: VertexOut;
    out.position = vec4<f32>(p.x, p.y, 0.0, p.w);
    out.colour = input.colour;
    out.uv = input.uv;
    return out;
}

@fragment
fn fs_main(input: VertexOut) -> @location(0) vec4<f32> {
    return textureSample(image, image_sampler, input.uv) * input.colour;
}
)";

// A mip level from the one above: the bilinear tap in the middle of each
// 2 x 2 block is their average.
constexpr const char* down_shader = R"(
@group(0) @binding(0) var above: texture_2d<f32>;
@group(0) @binding(1) var above_sampler: sampler;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@vertex
fn vs_full(@builtin(vertex_index) index: u32) -> VertexOut {
    let p = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u)) * 2.0 - 1.0;
    var out: VertexOut;
    out.position = vec4<f32>(p, 0.0, 1.0);
    out.uv = vec2<f32>(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return out;
}

@fragment
fn fs_down(input: VertexOut) -> @location(0) vec4<f32> {
    return textureSampleLevel(above, above_sampler, input.uv, 0.0);
}

// A display drawn over a part of an image back into the image's copy: its
// alpha straight again, as the image's own pixels are.
@fragment
fn fs_straight(input: VertexOut) -> @location(0) vec4<f32> {
    let texel = textureSampleLevel(above, above_sampler, input.uv, 0.0);
    return vec4<f32>(select(texel.rgb / texel.a, vec3<f32>(0.0), texel.a <= 0.0), texel.a);
}
)";

[[nodiscard]] WGPUStringView name_of(const char* name) { return {.data = name, .length = WGPU_STRLEN}; }

[[nodiscard]] WGPUShaderModule shader_module(const WGPUDevice device, const char* code) {
    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = name_of(code)};
    const WGPUShaderModuleDescriptor descriptor{.nextInChain = &source.chain};
    return wgpuDeviceCreateShaderModule(device, &descriptor);
}

} // namespace

struct RmlRender::Impl {
    struct Geometry {
        WGPUBuffer vertices = nullptr, indices = nullptr;
        std::uint32_t index_count = 0;
    };
    struct Texture {
        renderer::WgpuTexture texture;
        WGPUTextureView view = nullptr;
        WGPUBindGroup group = nullptr;
    };
    // A texture with its levels, each a view to draw into and a bind group
    // sampling the one above (the mipmaps made on the GPU).
    struct Levels {
        WGPUTexture texture = nullptr;
        WGPUTextureView view = nullptr; // every level
        std::vector<WGPUTextureView> level_views;
        std::vector<WGPUBindGroup> down_groups; // [l]: level l - 1 to sample (none at 0)
        std::uint32_t width = 0, height = 0, levels = 0;

        void release() {
            for (auto* group : down_groups)
                if (group) wgpuBindGroupRelease(group);
            for (auto* level : level_views)
                if (level) wgpuTextureViewRelease(level);
            if (view) wgpuTextureViewRelease(view);
            if (texture) wgpuTextureRelease(texture);
            *this = {};
        }
    };
    // A copy of a shape's image a display is drawn over a part of (set_canvas).
    struct Canvas {
        Levels image;
        WGPUBindGroup source = nullptr; // the target's level 0, to copy into the part
        Texture* background = nullptr; // the part as painted, premultiplied (each drawing starts from it)
        Geometry* quad = nullptr;      // the target's whole area
        std::uint32_t x = 0, y = 0, w = 0, h = 0;
        bool fresh = true; // its mipmaps not made yet
    };
    struct Target {
        Levels image; // the image, with its mipmaps
        WGPUTexture multisampled = nullptr;
        WGPUTextureView multisampled_view = nullptr;
        std::uint32_t samples = 1;
        std::unique_ptr<Canvas> canvas;

        void release();
    };
    struct Command {
        Geometry* geometry = nullptr;
        Texture* texture = nullptr;
        std::uint32_t uniform = 0;
        bool scissor = false;
        Rml::Rectanglei rect;
    };
    struct Pass {
        std::uint32_t target = 0;
        std::vector<Command> commands;
        int x = 0, y = 0; // the context's point at the image's corner
    };

    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    ImageLoader loader;
    WGPUBindGroupLayout uniform_layout = nullptr, texture_layout = nullptr;
    WGPURenderPipeline pipeline_single = nullptr, pipeline_multi = nullptr, down = nullptr;
    WGPURenderPipeline straight = nullptr; // a display drawn over a part of an image back into its copy
    WGPUSampler sampler = nullptr, down_sampler = nullptr;
    WGPUBuffer uniforms = nullptr;
    std::uint64_t uniform_capacity = 0; // slots
    WGPUBindGroup uniform_group = nullptr;
    Texture* white = nullptr;

    std::vector<Target> targets{1}; // [0] none
    std::vector<std::uint32_t> free_targets;
    std::vector<Pass> passes;
    std::vector<DrawUniform> frame_uniforms;
    std::vector<Geometry*> retired_geometry;
    std::vector<Texture*> retired_textures;
    Pass* current = nullptr;
    bool scissor = false;
    Rml::Rectanglei scissor_rect;
    std::array<float, 16> transform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    bool transformed = false;
    std::size_t draws = 0;

    ~Impl() {
        for (auto& target : targets) target.release();
        for (auto* g : retired_geometry) release(g);
        for (auto* t : retired_textures) release(t);
        if (white) release(white);
        if (uniform_group) wgpuBindGroupRelease(uniform_group);
        if (uniforms) wgpuBufferRelease(uniforms);
        for (auto* s : {sampler, down_sampler})
            if (s) wgpuSamplerRelease(s);
        for (auto* p : {pipeline_single, pipeline_multi, down, straight})
            if (p) wgpuRenderPipelineRelease(p);
        for (auto* l : {uniform_layout, texture_layout})
            if (l) wgpuBindGroupLayoutRelease(l);
        if (queue) wgpuQueueRelease(queue);
    }

    static void release(Geometry* g) {
        if (g->vertices) wgpuBufferRelease(g->vertices);
        if (g->indices) wgpuBufferRelease(g->indices);
        delete g;
    }
    static void release(Texture* t) {
        if (t->group) wgpuBindGroupRelease(t->group);
        if (t->view) wgpuTextureViewRelease(t->view);
        delete t;
    }

    // A texture of `width` x `height` with every mip level, its views and
    // the bind groups to make each level from the one above.
    [[nodiscard]] bool make_levels(Levels& out, const std::uint32_t width, const std::uint32_t height, const WGPUTextureUsage usage,
                                   const char* label) const {
        out.width = width;
        out.height = height;
        out.levels = 1;
        for (std::uint32_t side = (std::max)(width, height); side > 1; side >>= 1) ++out.levels;
        const WGPUTextureDescriptor descriptor{
            .label = name_of(label),
            .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | usage,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = width, .height = height, .depthOrArrayLayers = 1},
            .format = image_format,
            .mipLevelCount = out.levels,
            .sampleCount = 1,
        };
        out.texture = wgpuDeviceCreateTexture(device, &descriptor);
        if (!out.texture) return false;
        for (std::uint32_t level = 0; level < out.levels; ++level) {
            const WGPUTextureViewDescriptor view{
                .format = image_format,
                .dimension = WGPUTextureViewDimension_2D,
                .baseMipLevel = level,
                .mipLevelCount = 1,
                .baseArrayLayer = 0,
                .arrayLayerCount = 1,
                .aspect = WGPUTextureAspect_All,
            };
            out.level_views.push_back(wgpuTextureCreateView(out.texture, &view));
            out.down_groups.push_back(level == 0 ? nullptr : texture_group(out.level_views[level - 1], down_sampler));
        }
        out.view = wgpuTextureCreateView(out.texture, nullptr);
        return out.view != nullptr;
    }

    // Levels `first`.. of `levels` from the one above each, within the
    // part of level 0 `x0, y0` .. `x1, y1` (pixels, end not included;
    // everything when x1 is 0), the rest kept.
    void make_mipmaps(const WGPUCommandEncoder encoder, const Levels& levels, const std::uint32_t first, const std::uint32_t x0,
                      const std::uint32_t y0, const std::uint32_t x1, const std::uint32_t y1) const {
        const bool part = x1 != 0;
        WGPURenderPassColorAttachment colour{
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .loadOp = part ? WGPULoadOp_Load : WGPULoadOp_Clear,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = {0.0, 0.0, 0.0, 0.0},
        };
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
        for (std::uint32_t level = (std::max)(first, 1u); level < levels.levels; ++level) {
            const std::uint32_t w = (std::max)(levels.width >> level, 1u), h = (std::max)(levels.height >> level, 1u);
            colour.view = levels.level_views[level];
            const auto down_pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            wgpuRenderPassEncoderSetPipeline(down_pass, down);
            wgpuRenderPassEncoderSetBindGroup(down_pass, 0, levels.down_groups[level], 0, nullptr);
            if (part) {
                // The texels of this level any of the part's pixels fall in.
                const std::uint32_t lx0 = (std::min)(x0 >> level, w - 1), ly0 = (std::min)(y0 >> level, h - 1);
                const std::uint32_t lx1 = (std::min)((x1 + (1u << level) - 1) >> level, w), ly1 = (std::min)((y1 + (1u << level) - 1) >> level, h);
                if (lx1 <= lx0 || ly1 <= ly0) {
                    wgpuRenderPassEncoderEnd(down_pass);
                    wgpuRenderPassEncoderRelease(down_pass);
                    continue;
                }
                wgpuRenderPassEncoderSetScissorRect(down_pass, lx0, ly0, lx1 - lx0, ly1 - ly0);
            }
            wgpuRenderPassEncoderDraw(down_pass, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(down_pass);
            wgpuRenderPassEncoderRelease(down_pass);
        }
    }

    [[nodiscard]] WGPUBuffer buffer_with(const WGPUBufferUsage usage, const void* data, const std::uint64_t size) const {
        const std::uint64_t padded = (std::max<std::uint64_t>)((size + 3) & ~std::uint64_t{3}, 4);
        const WGPUBufferDescriptor descriptor{.usage = usage | WGPUBufferUsage_CopyDst, .size = padded};
        const auto buffer = wgpuDeviceCreateBuffer(device, &descriptor);
        if (!buffer) return nullptr;
        if (size == padded) {
            wgpuQueueWriteBuffer(queue, buffer, 0, data, size);
        } else {
            std::vector<std::uint8_t> bytes(padded, 0);
            std::memcpy(bytes.data(), data, size);
            wgpuQueueWriteBuffer(queue, buffer, 0, bytes.data(), padded);
        }
        return buffer;
    }

    [[nodiscard]] WGPUBindGroup texture_group(const WGPUTextureView view, const WGPUSampler with) const {
        std::array<WGPUBindGroupEntry, 2> entries{};
        entries[0].binding = 0;
        entries[0].textureView = view;
        entries[1].binding = 1;
        entries[1].sampler = with;
        const WGPUBindGroupDescriptor descriptor{.layout = texture_layout, .entryCount = entries.size(), .entries = entries.data()};
        return wgpuDeviceCreateBindGroup(device, &descriptor);
    }

    // A texture from premultiplied RGBA8 pixels.
    [[nodiscard]] Texture* make_texture(const std::uint32_t width, const std::uint32_t height, const std::vector<std::uint8_t>& pixels) const {
        auto uploaded = renderer::upload_rgba8_texture(device, {.width = width, .height = height, .pixels = &pixels}, "display texture",
                                                       image_format);
        if (!uploaded.ok()) return nullptr;
        auto* texture = new Texture;
        texture->texture = std::move(uploaded.texture);
        texture->view = wgpuTextureCreateView(texture->texture.get(), nullptr);
        texture->group = texture->view ? texture_group(texture->view, sampler) : nullptr;
        if (!texture->group) {
            release(texture);
            return nullptr;
        }
        return texture;
    }

    [[nodiscard]] WGPURenderPipeline make_pipeline(const WGPUShaderModule shader, const WGPUPipelineLayout layout,
                                                   const std::uint32_t samples) const {
        const std::array<WGPUVertexAttribute, 3> attributes{{
            {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(Rml::Vertex, position), .shaderLocation = 0},
            {.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(Rml::Vertex, colour), .shaderLocation = 1},
            {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(Rml::Vertex, tex_coord), .shaderLocation = 2},
        }};
        const WGPUVertexBufferLayout vertex_layout{
            .stepMode = WGPUVertexStepMode_Vertex,
            .arrayStride = sizeof(Rml::Vertex),
            .attributeCount = attributes.size(),
            .attributes = attributes.data(),
        };
        const WGPUBlendState premultiplied{
            .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One,
                      .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
            .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One,
                      .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
        };
        const WGPUColorTargetState target{.format = image_format, .blend = &premultiplied, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{.module = shader, .entryPoint = name_of("fs_main"), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .layout = layout,
            .vertex = {.module = shader, .entryPoint = name_of("vs_main"), .bufferCount = 1, .buffers = &vertex_layout},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .multisample = {.count = samples, .mask = ~0u, .alphaToCoverageEnabled = false},
            .fragment = &fragment,
        };
        return wgpuDeviceCreateRenderPipeline(device, &descriptor);
    }

    // Room for `slots` draw uniforms (the bind group made again with it).
    bool reserve_uniforms(const std::uint64_t slots) {
        if (slots <= uniform_capacity && uniforms) return true;
        std::uint64_t capacity = (std::max<std::uint64_t>)(uniform_capacity, 256);
        while (capacity < slots) capacity *= 2;
        if (uniform_group) wgpuBindGroupRelease(uniform_group);
        if (uniforms) wgpuBufferRelease(uniforms);
        uniform_group = nullptr;
        const WGPUBufferDescriptor descriptor{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = capacity * uniform_slot};
        uniforms = wgpuDeviceCreateBuffer(device, &descriptor);
        uniform_capacity = uniforms ? capacity : 0;
        if (!uniforms) return false;
        WGPUBindGroupEntry entry{};
        entry.binding = 0;
        entry.buffer = uniforms;
        entry.size = sizeof(DrawUniform);
        const WGPUBindGroupDescriptor group{.layout = uniform_layout, .entryCount = 1, .entries = &entry};
        uniform_group = wgpuDeviceCreateBindGroup(device, &group);
        return uniform_group != nullptr;
    }
};

RmlRender::RmlRender(const WGPUDevice device, ImageLoader loader) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    impl.loader = std::move(loader);
    if (!device) return;
    impl.queue = wgpuDeviceGetQueue(device);

    WGPUBindGroupLayoutEntry uniform_entry{};
    uniform_entry.binding = 0;
    uniform_entry.visibility = WGPUShaderStage_Vertex;
    uniform_entry.buffer.type = WGPUBufferBindingType_Uniform;
    uniform_entry.buffer.hasDynamicOffset = true;
    uniform_entry.buffer.minBindingSize = sizeof(DrawUniform);
    const WGPUBindGroupLayoutDescriptor uniform_layout{.entryCount = 1, .entries = &uniform_entry};
    impl.uniform_layout = wgpuDeviceCreateBindGroupLayout(device, &uniform_layout);

    std::array<WGPUBindGroupLayoutEntry, 2> texture_entries{};
    texture_entries[0].binding = 0;
    texture_entries[0].visibility = WGPUShaderStage_Fragment;
    texture_entries[0].texture.sampleType = WGPUTextureSampleType_Float;
    texture_entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    texture_entries[1].binding = 1;
    texture_entries[1].visibility = WGPUShaderStage_Fragment;
    texture_entries[1].sampler.type = WGPUSamplerBindingType_Filtering;
    const WGPUBindGroupLayoutDescriptor texture_layout{.entryCount = texture_entries.size(), .entries = texture_entries.data()};
    impl.texture_layout = wgpuDeviceCreateBindGroupLayout(device, &texture_layout);

    WGPUSamplerDescriptor sampler{};
    sampler.addressModeU = WGPUAddressMode_ClampToEdge;
    sampler.addressModeV = WGPUAddressMode_ClampToEdge;
    sampler.addressModeW = WGPUAddressMode_ClampToEdge;
    sampler.magFilter = WGPUFilterMode_Linear;
    sampler.minFilter = WGPUFilterMode_Linear;
    sampler.mipmapFilter = WGPUMipmapFilterMode_Nearest;
    sampler.lodMaxClamp = 0.0f;
    sampler.maxAnisotropy = 1;
    impl.sampler = wgpuDeviceCreateSampler(device, &sampler);
    impl.down_sampler = wgpuDeviceCreateSampler(device, &sampler);

    const std::array<WGPUBindGroupLayout, 2> layouts{impl.uniform_layout, impl.texture_layout};
    const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = layouts.size(), .bindGroupLayouts = layouts.data()};
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
    const auto shader = shader_module(device, draw_shader);
    if (shader && pipeline_layout) {
        impl.pipeline_single = impl.make_pipeline(shader, pipeline_layout, 1);
        impl.pipeline_multi = impl.make_pipeline(shader, pipeline_layout, 4);
    }
    if (shader) wgpuShaderModuleRelease(shader);
    if (pipeline_layout) wgpuPipelineLayoutRelease(pipeline_layout);

    const WGPUPipelineLayoutDescriptor down_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.texture_layout};
    const auto down_layout = wgpuDeviceCreatePipelineLayout(device, &down_layout_descriptor);
    if (const auto down = shader_module(device, down_shader); down && down_layout) {
        const WGPUColorTargetState target{.format = image_format, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{.module = down, .entryPoint = name_of("fs_down"), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor pipeline{
            .layout = down_layout,
            .vertex = {.module = down, .entryPoint = name_of("vs_full")},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .multisample = {.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false},
            .fragment = &fragment,
        };
        impl.down = wgpuDeviceCreateRenderPipeline(device, &pipeline);
        const WGPUFragmentState straight{.module = down, .entryPoint = name_of("fs_straight"), .targetCount = 1, .targets = &target};
        WGPURenderPipelineDescriptor back = pipeline;
        back.fragment = &straight;
        impl.straight = wgpuDeviceCreateRenderPipeline(device, &back);
        wgpuShaderModuleRelease(down);
    }
    if (down_layout) wgpuPipelineLayoutRelease(down_layout);

    // The texture of untextured geometry: one white texel.
    if (impl.texture_layout && impl.sampler) impl.white = impl.make_texture(1, 1, std::vector<std::uint8_t>{255, 255, 255, 255});
}

RmlRender::~RmlRender() = default;

bool RmlRender::ready() const noexcept {
    return impl_->pipeline_single && impl_->pipeline_multi && impl_->down && impl_->white && impl_->queue;
}

void RmlRender::Impl::Target::release() {
    image.release();
    if (multisampled_view) wgpuTextureViewRelease(multisampled_view);
    if (multisampled) wgpuTextureRelease(multisampled);
    multisampled_view = nullptr;
    multisampled = nullptr;
    if (canvas) {
        canvas->image.release();
        if (canvas->source) wgpuBindGroupRelease(canvas->source);
        if (canvas->background) Impl::release(canvas->background);
        if (canvas->quad) Impl::release(canvas->quad);
        canvas.reset();
    }
    samples = 1;
}

std::uint32_t RmlRender::create_target(const std::uint32_t width, const std::uint32_t height, const std::uint32_t samples) {
    auto& impl = *impl_;
    if (!ready() || width == 0 || height == 0 || width > 4096 || height > 4096) return 0;
    Impl::Target target;
    target.samples = samples >= 2 ? 4u : 1u;
    if (!impl.make_levels(target.image, width, height, WGPUTextureUsage_None, "train display")) {
        target.release();
        return 0;
    }
    if (target.samples > 1) {
        const WGPUTextureDescriptor multi{
            .label = name_of("train display (multisampled)"),
            .usage = WGPUTextureUsage_RenderAttachment,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = width, .height = height, .depthOrArrayLayers = 1},
            .format = image_format,
            .mipLevelCount = 1,
            .sampleCount = 4,
        };
        target.multisampled = wgpuDeviceCreateTexture(impl.device, &multi);
        target.multisampled_view = target.multisampled ? wgpuTextureCreateView(target.multisampled, nullptr) : nullptr;
        if (!target.multisampled_view) {
            target.release();
            return 0;
        }
        renderer::clear_new_targets(impl.device, {target.image.level_views[0]});
    }
    std::uint32_t id = 0;
    if (!impl.free_targets.empty()) {
        id = impl.free_targets.back();
        impl.free_targets.pop_back();
        impl.targets[id] = std::move(target);
    } else {
        id = static_cast<std::uint32_t>(impl.targets.size());
        impl.targets.push_back(std::move(target));
    }
    return id;
}

void RmlRender::release_target(const std::uint32_t id) {
    auto& impl = *impl_;
    if (id == 0 || id >= impl.targets.size() || !impl.targets[id].image.texture) return;
    // Not while a pass recorded for it waits.
    impl.passes.erase(std::remove_if(impl.passes.begin(), impl.passes.end(), [&](const Impl::Pass& p) { return p.target == id; }),
                      impl.passes.end());
    impl.targets[id].release();
    impl.free_targets.push_back(id);
}

WGPUTextureView RmlRender::target_view(const std::uint32_t id) const {
    const auto& impl = *impl_;
    if (id == 0 || id >= impl.targets.size()) return nullptr;
    const auto& target = impl.targets[id];
    return target.canvas ? target.canvas->image.view : target.image.view;
}

bool RmlRender::set_canvas(const std::uint32_t id, const std::uint32_t width, const std::uint32_t height,
                           const std::vector<std::uint8_t>& straight_rgba, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                           std::uint32_t h) {
    auto& impl = *impl_;
    if (id == 0 || id >= impl.targets.size() || !impl.targets[id].image.texture || !impl.straight) return false;
    if (width == 0 || height == 0 || width > 4096 || height > 4096 || straight_rgba.size() != static_cast<std::size_t>(width) * height * 4)
        return false;
    x = (std::min)(x, width - 1);
    y = (std::min)(y, height - 1);
    w = std::clamp(w, 1u, width - x);
    h = std::clamp(h, 1u, height - y);
    auto& target = impl.targets[id];
    auto canvas = std::make_unique<Impl::Canvas>();
    if (!impl.make_levels(canvas->image, width, height, WGPUTextureUsage_CopyDst, "train display over an image")) {
        canvas->image.release();
        return false;
    }
    const WGPUTexelCopyTextureInfo destination{.texture = canvas->image.texture, .mipLevel = 0, .origin = {0, 0, 0},
                                               .aspect = WGPUTextureAspect_All};
    const WGPUTexelCopyBufferLayout layout{.offset = 0, .bytesPerRow = width * 4, .rowsPerImage = height};
    const WGPUExtent3D size{.width = width, .height = height, .depthOrArrayLayers = 1};
    wgpuQueueWriteTexture(impl.queue, &destination, straight_rgba.data(), straight_rgba.size(), &layout, &size);
    // The part as painted, premultiplied as RmlUi draws: each drawing of the
    // document starts from it.
    std::vector<std::uint8_t> part(static_cast<std::size_t>(w) * h * 4);
    for (std::uint32_t row = 0; row < h; ++row) {
        for (std::uint32_t column = 0; column < w; ++column) {
            const auto* from = &straight_rgba[((static_cast<std::size_t>(y) + row) * width + x + column) * 4];
            auto* to = &part[(static_cast<std::size_t>(row) * w + column) * 4];
            const unsigned a = from[3];
            for (int c = 0; c < 3; ++c) to[c] = static_cast<std::uint8_t>((from[c] * a + 127) / 255);
            to[3] = from[3];
        }
    }
    canvas->background = impl.make_texture(w, h, part);
    const float tw = static_cast<float>(target.image.width), th = static_cast<float>(target.image.height);
    const Rml::Vertex corners[4] = {{{0.0f, 0.0f}, {255, 255, 255, 255}, {0.0f, 0.0f}},
                                    {{tw, 0.0f}, {255, 255, 255, 255}, {1.0f, 0.0f}},
                                    {{tw, th}, {255, 255, 255, 255}, {1.0f, 1.0f}},
                                    {{0.0f, th}, {255, 255, 255, 255}, {0.0f, 1.0f}}};
    const int indices[6] = {0, 1, 2, 0, 2, 3};
    canvas->quad = new Impl::Geometry;
    canvas->quad->vertices = impl.buffer_with(WGPUBufferUsage_Vertex, corners, sizeof corners);
    canvas->quad->indices = impl.buffer_with(WGPUBufferUsage_Index, indices, sizeof indices);
    canvas->quad->index_count = 6;
    canvas->source = impl.texture_group(target.image.level_views[0], impl.down_sampler);
    canvas->x = x;
    canvas->y = y;
    canvas->w = w;
    canvas->h = h;
    if (!canvas->background || !canvas->quad->vertices || !canvas->quad->indices || !canvas->source) {
        canvas->image.release();
        if (canvas->source) wgpuBindGroupRelease(canvas->source);
        if (canvas->background) Impl::release(canvas->background);
        Impl::release(canvas->quad);
        return false;
    }
    if (target.canvas) {
        target.canvas->image.release();
        if (target.canvas->source) wgpuBindGroupRelease(target.canvas->source);
        if (target.canvas->background) Impl::release(target.canvas->background);
        if (target.canvas->quad) Impl::release(target.canvas->quad);
    }
    target.canvas = std::move(canvas);
    return true;
}

void RmlRender::begin(const std::uint32_t id, const int x, const int y) {
    auto& impl = *impl_;
    impl.passes.push_back({.target = id, .x = x, .y = y});
    impl.current = &impl.passes.back();
    impl.scissor = false;
    impl.transformed = false;
    // Over a part of an image: that part as painted first.
    if (id != 0 && id < impl.targets.size() && impl.targets[id].canvas) {
        const auto& target = impl.targets[id];
        const auto projection = Rml::Matrix4f::ProjectOrtho(0.0f, static_cast<float>(target.image.width),
                                                             static_cast<float>(target.image.height), 0.0f, -10000.0f, 10000.0f);
        DrawUniform uniform;
        std::memcpy(uniform.transform.data(), projection.data(), sizeof(float) * 16);
        impl.frame_uniforms.push_back(uniform);
        impl.current->commands.push_back({.geometry = target.canvas->quad,
                                          .texture = target.canvas->background,
                                          .uniform = static_cast<std::uint32_t>(impl.frame_uniforms.size() - 1)});
    }
}

void RmlRender::end() { impl_->current = nullptr; }

std::size_t RmlRender::last_draws() const noexcept { return impl_->draws; }

void RmlRender::encode(const WGPUCommandEncoder encoder) {
    auto& impl = *impl_;
    impl.draws = 0;
    impl.current = nullptr;
    const auto finish = [&] {
        impl.passes.clear();
        impl.frame_uniforms.clear();
        for (auto* g : impl.retired_geometry) Impl::release(g);
        impl.retired_geometry.clear();
        for (auto* t : impl.retired_textures) Impl::release(t);
        impl.retired_textures.clear();
    };
    if (!ready() || !encoder) {
        finish();
        return;
    }
    // A copy of an image just made: its mipmaps from its pixels.
    for (auto& target : impl.targets) {
        if (!target.canvas || !target.canvas->fresh) continue;
        impl.make_mipmaps(encoder, target.canvas->image, 1, 0, 0, 0, 0);
        target.canvas->fresh = false;
    }
    if (impl.passes.empty()) {
        finish();
        return;
    }
    if (!impl.frame_uniforms.empty()) {
        if (!impl.reserve_uniforms(impl.frame_uniforms.size())) {
            finish();
            return;
        }
        std::vector<std::uint8_t> bytes(impl.frame_uniforms.size() * uniform_slot, 0);
        for (std::size_t i = 0; i < impl.frame_uniforms.size(); ++i)
            std::memcpy(bytes.data() + i * uniform_slot, &impl.frame_uniforms[i], sizeof(DrawUniform));
        wgpuQueueWriteBuffer(impl.queue, impl.uniforms, 0, bytes.data(), bytes.size());
    }
    for (const auto& pass : impl.passes) {
        if (pass.target == 0 || pass.target >= impl.targets.size()) continue;
        const auto& target = impl.targets[pass.target];
        const auto& image = target.image;
        if (!image.texture) continue;
        const bool multi = target.samples > 1;
        WGPURenderPassColorAttachment colour{
            .view = multi ? target.multisampled_view : image.level_views[0],
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .resolveTarget = multi ? image.level_views[0] : nullptr,
            .loadOp = WGPULoadOp_Clear,
            .storeOp = multi ? WGPUStoreOp_Discard : WGPUStoreOp_Store,
            .clearValue = {0.0, 0.0, 0.0, 0.0},
        };
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
        const auto encoded = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(encoded, multi ? impl.pipeline_multi : impl.pipeline_single);
        for (const auto& command : pass.commands) {
            if (!command.geometry || !command.geometry->vertices || !command.geometry->indices || command.geometry->index_count == 0)
                continue;
            const auto offset = static_cast<std::uint32_t>(command.uniform * uniform_slot);
            wgpuRenderPassEncoderSetBindGroup(encoded, 0, impl.uniform_group, 1, &offset);
            wgpuRenderPassEncoderSetBindGroup(encoded, 1, (command.texture ? command.texture : impl.white)->group, 0, nullptr);
            if (command.scissor) {
                const int left = command.rect.Left() - pass.x, top = command.rect.Top() - pass.y;
                const int x0 = std::clamp(left, 0, static_cast<int>(image.width));
                const int y0 = std::clamp(top, 0, static_cast<int>(image.height));
                const int x1 = std::clamp(left + command.rect.Width(), x0, static_cast<int>(image.width));
                const int y1 = std::clamp(top + command.rect.Height(), y0, static_cast<int>(image.height));
                if (x1 <= x0 || y1 <= y0) continue;
                wgpuRenderPassEncoderSetScissorRect(encoded, static_cast<std::uint32_t>(x0), static_cast<std::uint32_t>(y0),
                                                    static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0));
            } else {
                wgpuRenderPassEncoderSetScissorRect(encoded, 0, 0, image.width, image.height);
            }
            wgpuRenderPassEncoderSetVertexBuffer(encoded, 0, command.geometry->vertices, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderSetIndexBuffer(encoded, command.geometry->indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDrawIndexed(encoded, command.geometry->index_count, 1, 0, 0, 0);
            ++impl.draws;
        }
        wgpuRenderPassEncoderEnd(encoded);
        wgpuRenderPassEncoderRelease(encoded);
        if (const auto* canvas = target.canvas.get()) {
            // Over a part of an image: the drawing back into that part of
            // the copy (its alpha straight again), the copy's mipmaps redone
            // about it.
            WGPURenderPassColorAttachment into{
                .view = canvas->image.level_views[0],
                .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                .loadOp = WGPULoadOp_Load,
                .storeOp = WGPUStoreOp_Store,
            };
            const WGPURenderPassDescriptor into_descriptor{.colorAttachmentCount = 1, .colorAttachments = &into};
            const auto back = wgpuCommandEncoderBeginRenderPass(encoder, &into_descriptor);
            wgpuRenderPassEncoderSetPipeline(back, impl.straight);
            wgpuRenderPassEncoderSetBindGroup(back, 0, canvas->source, 0, nullptr);
            wgpuRenderPassEncoderSetViewport(back, static_cast<float>(canvas->x), static_cast<float>(canvas->y), static_cast<float>(canvas->w),
                                             static_cast<float>(canvas->h), 0.0f, 1.0f);
            wgpuRenderPassEncoderDraw(back, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(back);
            wgpuRenderPassEncoderRelease(back);
            impl.make_mipmaps(encoder, canvas->image, 1, canvas->x, canvas->y, canvas->x + canvas->w, canvas->y + canvas->h);
            continue;
        }
        // The mipmaps, each from the one above (seen from afar: no shimmer).
        impl.make_mipmaps(encoder, image, 1, 0, 0, 0, 0);
    }
    finish();
}

Rml::CompiledGeometryHandle RmlRender::CompileGeometry(const Rml::Span<const Rml::Vertex> vertices, const Rml::Span<const int> indices) {
    auto& impl = *impl_;
    if (!ready() || vertices.empty() || indices.empty()) return 0;
    auto* geometry = new Impl::Geometry;
    geometry->vertices = impl.buffer_with(WGPUBufferUsage_Vertex, vertices.data(), vertices.size() * sizeof(Rml::Vertex));
    geometry->indices = impl.buffer_with(WGPUBufferUsage_Index, indices.data(), indices.size() * sizeof(int));
    geometry->index_count = static_cast<std::uint32_t>(indices.size());
    if (!geometry->vertices || !geometry->indices) {
        Impl::release(geometry);
        return 0;
    }
    return reinterpret_cast<Rml::CompiledGeometryHandle>(geometry);
}

void RmlRender::RenderGeometry(const Rml::CompiledGeometryHandle geometry, const Rml::Vector2f translation, const Rml::TextureHandle texture) {
    auto& impl = *impl_;
    if (!impl.current || geometry == 0 || impl.current->target >= impl.targets.size()) return;
    const auto& target = impl.targets[impl.current->target].image;
    if (!target.texture) return;
    // The image's projection: x right, y down in its pixels (from the pass's corner).
    const float x = static_cast<float>(impl.current->x), y = static_cast<float>(impl.current->y);
    const auto projection = Rml::Matrix4f::ProjectOrtho(x, x + static_cast<float>(target.width), y + static_cast<float>(target.height), y,
                                                         -10000.0f, 10000.0f);
    Rml::Matrix4f matrix = projection;
    if (impl.transformed) {
        Rml::Matrix4f user;
        std::memcpy(user.data(), impl.transform.data(), sizeof(float) * 16);
        matrix = projection * user;
    }
    DrawUniform uniform;
    std::memcpy(uniform.transform.data(), matrix.data(), sizeof(float) * 16);
    uniform.translation = {translation.x, translation.y, 0.0f, 0.0f};
    impl.frame_uniforms.push_back(uniform);
    impl.current->commands.push_back({.geometry = reinterpret_cast<Impl::Geometry*>(geometry),
                                      .texture = reinterpret_cast<Impl::Texture*>(texture),
                                      .uniform = static_cast<std::uint32_t>(impl.frame_uniforms.size() - 1),
                                      .scissor = impl.scissor,
                                      .rect = impl.scissor_rect});
}

void RmlRender::ReleaseGeometry(const Rml::CompiledGeometryHandle geometry) {
    // After the frame's draws are encoded (one may still use it).
    if (geometry) impl_->retired_geometry.push_back(reinterpret_cast<Impl::Geometry*>(geometry));
}

Rml::TextureHandle RmlRender::LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) {
    auto& impl = *impl_;
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
    if (!impl.loader || !impl.loader(source, width, height, pixels) || width == 0 || height == 0
        || pixels.size() != static_cast<std::size_t>(width) * height * 4)
        return 0;
    // Straight alpha to premultiplied, as RmlUi blends.
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        const unsigned a = pixels[i + 3];
        for (std::size_t c = 0; c < 3; ++c) pixels[i + c] = static_cast<std::uint8_t>((pixels[i + c] * a + 127) / 255);
    }
    auto* texture = impl.make_texture(width, height, pixels);
    if (!texture) return 0;
    texture_dimensions = {static_cast<int>(width), static_cast<int>(height)};
    return reinterpret_cast<Rml::TextureHandle>(texture);
}

Rml::TextureHandle RmlRender::GenerateTexture(const Rml::Span<const Rml::byte> source, const Rml::Vector2i source_dimensions) {
    auto& impl = *impl_;
    if (!ready() || source_dimensions.x <= 0 || source_dimensions.y <= 0
        || source.size() != static_cast<std::size_t>(source_dimensions.x) * static_cast<std::size_t>(source_dimensions.y) * 4)
        return 0;
    const std::vector<std::uint8_t> pixels(source.begin(), source.end()); // premultiplied already (RmlUi 6)
    auto* texture = impl.make_texture(static_cast<std::uint32_t>(source_dimensions.x), static_cast<std::uint32_t>(source_dimensions.y), pixels);
    return reinterpret_cast<Rml::TextureHandle>(texture);
}

void RmlRender::ReleaseTexture(const Rml::TextureHandle texture) {
    if (texture) impl_->retired_textures.push_back(reinterpret_cast<Impl::Texture*>(texture));
}

void RmlRender::EnableScissorRegion(const bool enable) { impl_->scissor = enable; }

void RmlRender::SetScissorRegion(const Rml::Rectanglei region) { impl_->scissor_rect = region; }

void RmlRender::SetTransform(const Rml::Matrix4f* transform) {
    auto& impl = *impl_;
    impl.transformed = transform != nullptr;
    if (transform) std::memcpy(impl.transform.data(), transform->data(), sizeof(float) * 16);
}

} // namespace openrts::viewer
#endif
