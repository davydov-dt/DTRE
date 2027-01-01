// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "editor_brush_decal.hpp"

#include <array>
#include <string>

#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>

namespace openrts::viewer {
namespace {

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

// The uniforms as the shader has them (80 floats' worth, 16-aligned).
struct BrushUniforms {
    float to_scene[16];
    float centre[4]; // xyz, the radius
    float start[4];  // xyz, a ramp's top half-width
    float colour[4];
    float shape[4];  // the inner ring's radius, ramp (0, 1), active (0, 1)
    float sizes[4];  // the target's width, height; the depth's
};
static_assert(sizeof(BrushUniforms) == 144);

// One triangle over the target; each pixel's point from the depth (reversed
// Z: 0 the far plane, the sky), its distance across the ground (x, z) from
// the brush's centre, or from a ramp's band. A ring two pixels wide at the
// radius, a thinner one at the full strength's edge, a light fill within;
// over nothing where the depth is the sky's.
constexpr const char* shader_head = R"(
struct Brush {
    to_scene: mat4x4f,
    centre: vec4f,
    start: vec4f,
    colour: vec4f,
    shape: vec4f,
    sizes: vec4f,
};
@group(0) @binding(0) var<uniform> brush: Brush;
)";

constexpr const char* shader_single = R"(
@group(0) @binding(1) var depth: texture_2d<f32>;
fn depth_at(texel: vec2i) -> f32 { return textureLoad(depth, texel, 0).x; }
)";

constexpr const char* shader_multi = R"(
@group(0) @binding(1) var depth: texture_depth_multisampled_2d;
fn depth_at(texel: vec2i) -> f32 { return textureLoad(depth, texel, 0); }
)";

constexpr const char* shader_body = R"(
@vertex fn vs_main(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4f(p * 2.0 - 1.0, 0.0, 1.0);
}

fn segment_distance(p: vec2f, a: vec2f, b: vec2f) -> f32 {
    let ab = b - a;
    let length2 = dot(ab, ab);
    let t = select(clamp(dot(p - a, ab) / length2, 0.0, 1.0), 0.0, length2 < 1e-6);
    return length(p - (a + ab * t));
}

fn ring(distance: f32, at: f32, half_width: f32, pixel: f32) -> f32 {
    return 1.0 - smoothstep(half_width * pixel, (half_width + 1.0) * pixel, abs(distance - at));
}

@fragment fn fs_main(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let uv = position.xy / brush.sizes.xy;
    let texel = vec2i(clamp(uv * brush.sizes.zw, vec2f(0.0), brush.sizes.zw - vec2f(1.0)));
    let d = depth_at(texel);
    let ndc = vec4f(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let seen = brush.to_scene * ndc;
    let w = select(seen.w, 1.0, abs(seen.w) < 1e-12);
    let point = seen.xyz / w;
    let ramp = brush.shape.y > 0.5;
    let radius = brush.centre.w;
    var distance = length(point.xz - brush.centre.xz);
    var outer = radius;
    var inner = brush.shape.x;
    if (ramp) {
        distance = segment_distance(point.xz, brush.start.xz, brush.centre.xz);
        outer = brush.start.w + radius;
        inner = brush.start.w;
    }
    // Metres a pixel across here (the ring's width the same on the screen
    // near and far): the distance's change to the next pixel, kept within
    // a few pixels' width at this depth (across an edge in the depth, a
    // hill's against the ground far behind, the change is the gap's: the
    // ring was drawn along such edges).
    let beside = brush.to_scene * vec4f(ndc.x + 2.0 / brush.sizes.x, ndc.y, d, 1.0);
    let beside_w = select(beside.w, 1.0, abs(beside.w) < 1e-12);
    let across = max(length(beside.xyz / beside_w - point), 1e-4);
    let pixel = clamp(fwidth(distance), across * 0.5, across * 6.0);
    if (d <= 0.0 || abs(seen.w) < 1e-12) {
        discard;
    }
    // Not far over or under the brush (a bridge, the sky's objects).
    if (abs(point.y - brush.centre.y) > radius + brush.start.w + 60.0) {
        discard;
    }
    var alpha = ring(distance, outer, 1.0, pixel);
    if (inner > 0.0) {
        alpha = max(alpha, 0.6 * ring(distance, inner, 0.5, pixel));
    }
    let fill = select(0.10, 0.18, brush.shape.z > 0.5);
    if (distance < outer) {
        alpha = max(alpha, fill);
    }
    // The centre: a dot.
    alpha = max(alpha, 1.0 - smoothstep(2.0 * pixel, 3.0 * pixel, length(point.xz - brush.centre.xz)));
    if (alpha <= 0.0) {
        discard;
    }
    return vec4f(brush.colour.rgb, alpha * brush.colour.a);
}
)";

} // namespace

BrushDecal::BrushDecal(const WGPUDevice device) : device_(device) {
    const WGPUBufferDescriptor descriptor{
        .usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(BrushUniforms), .mappedAtCreation = false};
    uniforms_ = wgpuDeviceCreateBuffer(device_, &descriptor);
}

BrushDecal::~BrushDecal() {
    for (auto* pipeline : {&single_, &multi_}) {
        if (pipeline->pipeline) wgpuRenderPipelineRelease(pipeline->pipeline);
        if (pipeline->layout) wgpuBindGroupLayoutRelease(pipeline->layout);
    }
    if (uniforms_) wgpuBufferRelease(uniforms_);
}

void BrushDecal::make(Pipeline& pipeline, const WGPUTextureFormat format, const bool multisampled) {
    if (pipeline.pipeline) wgpuRenderPipelineRelease(pipeline.pipeline);
    pipeline.pipeline = nullptr;
    pipeline.format = format;
    if (!pipeline.layout) {
        std::array<WGPUBindGroupLayoutEntry, 2> entries{};
        entries[0].binding = 0;
        entries[0].visibility = WGPUShaderStage_Fragment;
        entries[0].buffer.type = WGPUBufferBindingType_Uniform;
        entries[0].buffer.minBindingSize = sizeof(BrushUniforms);
        entries[1].binding = 1;
        entries[1].visibility = WGPUShaderStage_Fragment;
        // One sample: read as plain numbers, which wgpu's GLSL can and a depth texture's textureLoad cannot (OpenGL).
        entries[1].texture.sampleType = multisampled ? WGPUTextureSampleType_Depth : WGPUTextureSampleType_UnfilterableFloat;
        entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
        entries[1].texture.multisampled = multisampled;
        const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
        pipeline.layout = wgpuDeviceCreateBindGroupLayout(device_, &layout_descriptor);
        if (!pipeline.layout) return;
    }
    const std::string code = std::string(shader_head) + (multisampled ? shader_multi : shader_single) + shader_body;
    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {.data = code.data(), .length = code.size()}};
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
    const auto shader = wgpuDeviceCreateShaderModule(device_, &shader_descriptor);
    if (!shader) return;
    const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &pipeline.layout};
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device_, &pipeline_layout_descriptor);
    const WGPUBlendState blend{
        .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_SrcAlpha, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
        .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_Zero, .dstFactor = WGPUBlendFactor_One},
    };
    const WGPUColorTargetState target{.format = format, .blend = &blend, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name("fs_main"), .targetCount = 1, .targets = &target};
    const WGPURenderPipelineDescriptor descriptor{
        .layout = pipeline_layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_main")},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .multisample = {.count = 1, .mask = ~0u},
        .fragment = &fragment,
    };
    pipeline.pipeline = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
    wgpuPipelineLayoutRelease(pipeline_layout);
    wgpuShaderModuleRelease(shader);
}

void BrushDecal::draw(const WGPUCommandEncoder encoder, const WGPUTextureView target, const WGPUTextureFormat format, const std::uint32_t width,
                      const std::uint32_t height, const WGPUTextureView depth, const bool multisampled, const std::uint32_t depth_width,
                      const std::uint32_t depth_height, const glm::mat4& view_projection, const BrushDecalShape& shape) {
    if (!uniforms_ || !target || !depth || width == 0 || height == 0 || depth_width == 0 || depth_height == 0 || shape.radius <= 0.0f) return;
    auto& pipeline = multisampled ? multi_ : single_;
    if (!pipeline.pipeline || pipeline.format != format) make(pipeline, format, multisampled);
    if (!pipeline.pipeline) return;
    BrushUniforms uniforms{};
    const glm::mat4 to_scene = glm::inverse(view_projection);
    const float* m = glm::value_ptr(to_scene);
    for (int i = 0; i < 16; ++i) uniforms.to_scene[i] = m[i];
    uniforms.centre[0] = shape.centre.x;
    uniforms.centre[1] = shape.centre.y;
    uniforms.centre[2] = shape.centre.z;
    uniforms.centre[3] = shape.radius;
    uniforms.start[0] = shape.ramp ? shape.start.x : shape.centre.x;
    uniforms.start[1] = shape.ramp ? shape.start.y : shape.centre.y;
    uniforms.start[2] = shape.ramp ? shape.start.z : shape.centre.z;
    uniforms.start[3] = shape.ramp ? shape.half_width : 0.0f;
    for (int i = 0; i < 4; ++i) uniforms.colour[i] = shape.colour[i];
    uniforms.shape[0] = shape.ramp ? 0.0f : shape.inner;
    uniforms.shape[1] = shape.ramp ? 1.0f : 0.0f;
    uniforms.shape[2] = shape.active ? 1.0f : 0.0f;
    uniforms.sizes[0] = static_cast<float>(width);
    uniforms.sizes[1] = static_cast<float>(height);
    uniforms.sizes[2] = static_cast<float>(depth_width);
    uniforms.sizes[3] = static_cast<float>(depth_height);
    const auto queue = wgpuDeviceGetQueue(device_);
    wgpuQueueWriteBuffer(queue, uniforms_, 0, &uniforms, sizeof(uniforms));
    wgpuQueueRelease(queue);

    const std::array<WGPUBindGroupEntry, 2> entries{
        WGPUBindGroupEntry{.binding = 0, .buffer = uniforms_, .offset = 0, .size = sizeof(BrushUniforms)},
        WGPUBindGroupEntry{.binding = 1, .textureView = depth},
    };
    const WGPUBindGroupDescriptor group_descriptor{.layout = pipeline.layout, .entryCount = entries.size(), .entries = entries.data()};
    const auto group = wgpuDeviceCreateBindGroup(device_, &group_descriptor);
    if (!group) return;
    const WGPURenderPassColorAttachment colour{
        .view = target, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Load, .storeOp = WGPUStoreOp_Store};
    const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
    wgpuRenderPassEncoderSetPipeline(pass, pipeline.pipeline);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    wgpuBindGroupRelease(group);
}

} // namespace openrts::viewer
