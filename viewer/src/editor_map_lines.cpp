// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "editor_map_lines.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <utility>

#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>

namespace openrts::viewer {
namespace {

using Point = editor::MapLines::Point;
static_assert(sizeof(Point) == 16 && offsetof(Point, colour) == 12);

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

// The uniforms as the shader has them.
struct LinesUniforms {
    float to_clip[16];
    float to_scene[16];
    float offset[4]; // the points' tile from the scene's origin, metres; how far they are drawn
    float sizes[4];  // the target's width, height; the depth's
    float look[4];   // the target sRGB (0, 1); the interface's scale
};
static_assert(sizeof(LinesUniforms) == 176);

constexpr const char* shader_head = R"(
struct Lines {
    to_clip: mat4x4f,
    to_scene: mat4x4f,
    offset: vec4f,
    sizes: vec4f,
    look: vec4f,
};
@group(0) @binding(0) var<uniform> lines: Lines;
)";

constexpr const char* shader_single = R"(
@group(0) @binding(1) var depth: texture_2d<f32>;
fn depth_at(texel: vec2i) -> f32 { return textureLoad(depth, texel, 0).x; }
)";

constexpr const char* shader_multi = R"(
@group(0) @binding(1) var depth: texture_depth_multisampled_2d;
fn depth_at(texel: vec2i) -> f32 { return textureLoad(depth, texel, 0); }
)";

// An instance is a piece from b to c, a and d the points beside it (the
// same ones at a run's ends). Its four corners stand half the width off it
// on the screen, along the bisector where the next piece goes on, so that
// neighbours share their edge. The part behind the camera is cut off.
// A pixel is hidden when the depth has something nearer: by a fair share
// of the way, or higher than the line there by more than the ground's
// coarser shape far off explains.
constexpr const char* shader_body = R"(
struct Corner {
    @builtin(position) position: vec4f,
    @location(0) @interpolate(linear) across: f32,
    @location(1) @interpolate(flat) half_width: f32,
    @location(2) @interpolate(flat) colour: vec4f,
    @location(3) away: f32,
    @location(4) height: f32,
};

const nearest = 0.3;

fn to_clip(p: vec3f) -> vec4f { return lines.to_clip * vec4f(p + lines.offset.xyz, 1.0); }

// On the target, pixels (y down); behind the camera: along the piece.
fn on_screen(p: vec4f) -> vec2f { return vec2f(p.x / p.w * 0.5 + 0.5, 0.5 - p.y / p.w * 0.5) * lines.sizes.xy; }

fn way(from_point: vec2f, to_point: vec2f, otherwise: vec2f) -> vec2f {
    let d = to_point - from_point;
    let l = length(d);
    return select(otherwise, d / max(l, 1e-6), l > 0.01);
}

@vertex fn vs_main(@builtin(vertex_index) i: u32, @location(0) a: vec3f, @location(1) b: vec3f, @location(2) colour: vec4f,
                   @location(3) c: vec3f, @location(4) d: vec3f) -> Corner {
    var out: Corner;
    out.position = vec4f(2.0, 2.0, 0.0, 1.0); // off the screen
    var pb = to_clip(b);
    var pc = to_clip(c);
    if (colour.a <= 0.0 || (pb.w < nearest && pc.w < nearest) || min(pb.w, pc.w) > lines.offset.w) {
        return out;
    }
    var hb = b.y + lines.offset.y;
    var hc = c.y + lines.offset.y;
    let cut_b = pb.w < nearest;
    let cut_c = pc.w < nearest;
    if (cut_b) {
        let t = (nearest - pb.w) / (pc.w - pb.w);
        pb = mix(pb, pc, t);
        hb = mix(hb, hc, t);
    }
    if (cut_c) {
        let t = (nearest - pc.w) / (pb.w - pc.w);
        pc = mix(pc, pb, t);
        hc = mix(hc, hb, t);
    }
    let sb = on_screen(pb);
    let sc = on_screen(pc);
    let along = way(sb, sc, vec2f(1.0, 0.0));
    let at_end = i >= 2u;
    let side = select(-1.0, 1.0, (i & 1u) == 1u);
    let here = select(sb, sc, at_end);
    let clip = select(pb, pc, at_end);
    // The piece beside it at this end.
    var beside = along;
    var last = true;
    if (at_end) {
        let pd = to_clip(d);
        if (!cut_c && pd.w > nearest && any(d != c)) {
            beside = way(sc, on_screen(pd), along);
            last = false;
        }
    } else {
        let pa = to_clip(a);
        if (!cut_b && pa.w > nearest && any(a != b)) {
            beside = way(on_screen(pa), sb, along);
            last = false;
        }
    }
    // Half a metre of the ground, three pixels at least (two far off), six at most.
    let pixels_a_metre = lines.sizes.y * 0.5 * length(vec3f(lines.to_clip[0].y, lines.to_clip[1].y, lines.to_clip[2].y)) / max(pb.w, 0.5);
    let least = mix(1.4, 0.8, smoothstep(1500.0, 5000.0, pb.w));
    let core = clamp(pixels_a_metre * 0.25, least * lines.look.y, 3.0 * lines.look.y);
    let half_width = core + 1.6 * lines.look.y; // the rim and its soft edge
    let normal = vec2f(-along.y, along.x);
    var off = normal;
    let bisector = way(vec2f(0.0), along + beside, along);
    let miter = vec2f(-bisector.y, bisector.x);
    let share = dot(miter, normal);
    if (share > 0.5) {
        off = miter / share;
    }
    var at = here + off * side * half_width;
    if (last) {
        at = at + along * select(-1.0, 1.0, at_end) * core;
    }
    let ndc = vec2f(at.x / lines.sizes.x * 2.0 - 1.0, 1.0 - at.y / lines.sizes.y * 2.0);
    out.position = vec4f(ndc * clip.w, 0.5 * clip.w, clip.w);
    out.across = side * half_width;
    out.half_width = core;
    out.colour = colour;
    out.away = clip.w;
    out.height = select(hb, hc, at_end);
    return out;
}

fn to_linear(c: vec3f) -> vec3f {
    return select(pow((c + vec3f(0.055)) / 1.055, vec3f(2.4)), c / 12.92, c <= vec3f(0.04045));
}

@fragment fn fs_main(in: Corner) -> @location(0) vec4f {
    let uv = in.position.xy / lines.sizes.xy;
    let texel = vec2i(clamp(uv * lines.sizes.zw, vec2f(0.0), lines.sizes.zw - vec2f(1.0)));
    let d = depth_at(texel);
    var shown = 1.0;
    if (d > 0.0) {
        let seen = lines.to_scene * vec4f(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
        let away = 1.0 / max(seen.w, 1e-9);
        let height = seen.y / max(seen.w, 1e-9);
        let before = in.away - away;
        let over = height - in.height;
        let tall = smoothstep(0.6 + 0.003 * in.away, 1.2 + 0.006 * in.away, over) * smoothstep(0.3, 1.0, before);
        let far_before = smoothstep(6.0 + 0.10 * in.away, 10.0 + 0.16 * in.away, before);
        shown = mix(1.0, 0.22, max(tall, far_before));
    }
    let pixel = lines.look.y;
    let off = abs(in.across);
    let core = 1.0 - smoothstep(in.half_width - 0.5, in.half_width + 0.5, off);
    let rim = (1.0 - smoothstep(in.half_width + 0.6 * pixel, in.half_width + 1.6 * pixel, off)) * 0.5;
    let faded = 1.0 - smoothstep(0.7, 1.0, in.away / lines.offset.w);
    let strength = in.colour.a * shown * faded;
    var rgb = in.colour.rgb;
    if (lines.look.x > 0.5) {
        rgb = to_linear(rgb);
    }
    // The line over its dark rim.
    let alpha = core + rim * (1.0 - core);
    if (alpha * strength <= 0.003) {
        discard;
    }
    return vec4f(rgb * core * strength, alpha * strength);
}
)";

} // namespace

EditorMapLines::EditorMapLines(const WGPUDevice device) : device_(device) {
    const WGPUBufferDescriptor descriptor{
        .usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(LinesUniforms), .mappedAtCreation = false};
    uniforms_ = wgpuDeviceCreateBuffer(device_, &descriptor);
}

EditorMapLines::~EditorMapLines() {
    for (auto* pipeline : {&single_, &multi_}) {
        if (pipeline->pipeline) wgpuRenderPipelineRelease(pipeline->pipeline);
        if (pipeline->layout) wgpuBindGroupLayoutRelease(pipeline->layout);
    }
    if (points_) wgpuBufferRelease(points_);
    if (uniforms_) wgpuBufferRelease(uniforms_);
}

void EditorMapLines::set(std::shared_ptr<const editor::MapLines> lines) {
    if (lines == lines_) return;
    lines_ = std::move(lines);
    count_ = 0;
    if (!lines_ || lines_->points.size() < 4) {
        lines_.reset();
        return;
    }
    // At most 64 MB of points: what a card always takes in one buffer.
    const auto count = (std::min)(lines_->points.size(), (std::size_t{64} << 20) / sizeof(Point));
    const auto bytes = static_cast<std::uint64_t>(count * sizeof(Point));
    if (bytes > room_) {
        if (points_) wgpuBufferRelease(points_);
        room_ = (std::min)(std::uint64_t{64} << 20, (std::max)(bytes + bytes / 2, std::uint64_t{1} << 16) / 16 * 16);
        const WGPUBufferDescriptor descriptor{.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst, .size = room_, .mappedAtCreation = false};
        points_ = wgpuDeviceCreateBuffer(device_, &descriptor);
    }
    if (!points_) {
        room_ = 0;
        lines_.reset();
        return;
    }
    const auto queue = wgpuDeviceGetQueue(device_);
    wgpuQueueWriteBuffer(queue, points_, 0, lines_->points.data(), bytes);
    wgpuQueueRelease(queue);
    count_ = static_cast<std::uint32_t>(count);
}

void EditorMapLines::make(Pipeline& pipeline, const WGPUTextureFormat format, const bool multisampled) {
    if (pipeline.pipeline) wgpuRenderPipelineRelease(pipeline.pipeline);
    pipeline.pipeline = nullptr;
    pipeline.format = format;
    if (!pipeline.layout) {
        std::array<WGPUBindGroupLayoutEntry, 2> entries{};
        entries[0].binding = 0;
        entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
        entries[0].buffer.type = WGPUBufferBindingType_Uniform;
        entries[0].buffer.minBindingSize = sizeof(LinesUniforms);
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
    // The same points four times, each a point further: a piece's own two
    // and those beside it.
    const std::array<WGPUVertexAttribute, 1> before{WGPUVertexAttribute{.format = WGPUVertexFormat_Float32x3, .offset = 0, .shaderLocation = 0}};
    const std::array<WGPUVertexAttribute, 2> from{
        WGPUVertexAttribute{.format = WGPUVertexFormat_Float32x3, .offset = 0, .shaderLocation = 1},
        WGPUVertexAttribute{.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(Point, colour), .shaderLocation = 2}};
    const std::array<WGPUVertexAttribute, 1> to{WGPUVertexAttribute{.format = WGPUVertexFormat_Float32x3, .offset = 0, .shaderLocation = 3}};
    const std::array<WGPUVertexAttribute, 1> after{WGPUVertexAttribute{.format = WGPUVertexFormat_Float32x3, .offset = 0, .shaderLocation = 4}};
    const auto points_of = [](const auto& attributes) {
        return WGPUVertexBufferLayout{
            .stepMode = WGPUVertexStepMode_Instance, .arrayStride = sizeof(Point), .attributeCount = attributes.size(), .attributes = attributes.data()};
    };
    const std::array<WGPUVertexBufferLayout, 4> buffers{points_of(before), points_of(from), points_of(to), points_of(after)};
    // Premultiplied: over the frame, the frame's alpha kept.
    const WGPUBlendState blend{
        .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
        .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_Zero, .dstFactor = WGPUBlendFactor_One},
    };
    const WGPUColorTargetState target{.format = format, .blend = &blend, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name("fs_main"), .targetCount = 1, .targets = &target};
    const WGPURenderPipelineDescriptor descriptor{
        .layout = pipeline_layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_main"), .bufferCount = buffers.size(), .buffers = buffers.data()},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleStrip},
        .multisample = {.count = 1, .mask = ~0u},
        .fragment = &fragment,
    };
    pipeline.pipeline = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
    wgpuPipelineLayoutRelease(pipeline_layout);
    wgpuShaderModuleRelease(shader);
}

void EditorMapLines::draw(const WGPUCommandEncoder encoder, const WGPUTextureView target, const WGPUTextureFormat format, const std::uint32_t width,
                          const std::uint32_t height, const WGPUTextureView depth, const bool multisampled, const std::uint32_t depth_width,
                          const std::uint32_t depth_height, const glm::mat4& view_projection, const formats::RoutePosition& origin, const float scale) {
    if (!uniforms_ || !lines_ || !points_ || count_ < 4 || !target || !depth || width == 0 || height == 0 || depth_width == 0 || depth_height == 0) return;
    auto& pipeline = multisampled ? multi_ : single_;
    if (!pipeline.pipeline || pipeline.format != format) make(pipeline, format, multisampled);
    if (!pipeline.pipeline) return;
    LinesUniforms uniforms{};
    const glm::mat4 to_scene = glm::inverse(view_projection);
    std::copy_n(glm::value_ptr(view_projection), 16, uniforms.to_clip);
    std::copy_n(glm::value_ptr(to_scene), 16, uniforms.to_scene);
    uniforms.offset[0] = static_cast<float>((lines_->tile_x - origin.tile_x) * static_cast<double>(formats::route_tile_size) - origin.x);
    uniforms.offset[1] = static_cast<float>(-origin.y);
    uniforms.offset[2] = static_cast<float>((lines_->tile_z - origin.tile_z) * static_cast<double>(formats::route_tile_size) - origin.z);
    uniforms.offset[3] = lines_->reach;
    uniforms.sizes[0] = static_cast<float>(width);
    uniforms.sizes[1] = static_cast<float>(height);
    uniforms.sizes[2] = static_cast<float>(depth_width);
    uniforms.sizes[3] = static_cast<float>(depth_height);
    uniforms.look[0] = format == WGPUTextureFormat_BGRA8UnormSrgb || format == WGPUTextureFormat_RGBA8UnormSrgb ? 1.0f : 0.0f;
    uniforms.look[1] = (std::max)(scale, 0.5f);
    const auto queue = wgpuDeviceGetQueue(device_);
    wgpuQueueWriteBuffer(queue, uniforms_, 0, &uniforms, sizeof(uniforms));
    wgpuQueueRelease(queue);

    const std::array<WGPUBindGroupEntry, 2> entries{
        WGPUBindGroupEntry{.binding = 0, .buffer = uniforms_, .offset = 0, .size = sizeof(LinesUniforms)},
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
    const std::uint32_t pieces = count_ - 3;
    for (std::uint32_t slot = 0; slot < 4; ++slot)
        wgpuRenderPassEncoderSetVertexBuffer(pass, slot, points_, slot * sizeof(Point), static_cast<std::uint64_t>(pieces) * sizeof(Point));
    wgpuRenderPassEncoderDraw(pass, 4, pieces, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    wgpuBindGroupRelease(group);
}

} // namespace openrts::viewer
