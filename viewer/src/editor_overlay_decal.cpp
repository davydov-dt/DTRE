// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "editor_overlay_decal.hpp"

#include <array>
#include <string>

#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>

namespace openrts::viewer {
namespace {

constexpr std::uint32_t slot_count = 9;

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

// The uniforms as the shader has them.
struct OverlayUniforms {
    float to_scene[16];
    float origin[4]; // the scene origin's metres in its tile (x east, z north); the target sRGB (0, 1); the pictures' size
    float sizes[4];  // the target's width, height; the depth's
    std::int32_t tiles[slot_count][4]; // a layer's tile from the origin's (dx, dz), used (0, 1)
};
static_assert(sizeof(OverlayUniforms) == 240);

constexpr const char* shader_head = R"(
struct Overlay {
    to_scene: mat4x4f,
    origin: vec4f,
    sizes: vec4f,
    tiles: array<vec4i, 9>,
};
@group(0) @binding(0) var<uniform> overlay: Overlay;
@group(0) @binding(2) var pictures: texture_2d_array<f32>;
@group(0) @binding(3) var pictures_sampler: sampler;
)";

constexpr const char* shader_single = R"(
@group(0) @binding(1) var depth: texture_2d<f32>;
fn depth_at(texel: vec2i) -> f32 { return textureLoad(depth, texel, 0).x; }
)";

constexpr const char* shader_multi = R"(
@group(0) @binding(1) var depth: texture_depth_multisampled_2d;
fn depth_at(texel: vec2i) -> f32 { return textureLoad(depth, texel, 0); }
)";

// One triangle over the target. Each pixel's point from the depth (reversed
// Z: 0 the sky), its neighbours' for the surface's slope (the nearer of
// the two on either side, so an edge in the depth gives no false slope);
// its terrain tile and place there; the tile's picture at the mip level
// of its texels' size on the screen; faded out on steep faces.
constexpr const char* shader_body = R"(
@vertex fn vs_main(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4f(p * 2.0 - 1.0, 0.0, 1.0);
}

fn point_at(texel: vec2i) -> vec4f {
    let t = clamp(texel, vec2i(0), vec2i(overlay.sizes.zw) - vec2i(1));
    let d = depth_at(t);
    let uv = (vec2f(t) + vec2f(0.5)) / overlay.sizes.zw;
    let seen = overlay.to_scene * vec4f(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let w = select(seen.w, 1.0, abs(seen.w) < 1e-12);
    return vec4f(seen.xyz / w, d);
}

fn nearer(centre: vec3f, a: vec4f, b: vec4f) -> vec3f {
    return select(b.xyz - centre, centre - a.xyz, length(a.xyz - centre) < length(b.xyz - centre));
}

fn to_linear(c: vec3f) -> vec3f {
    return select(pow((c + vec3f(0.055)) / 1.055, vec3f(2.4)), c / 12.92, c <= vec3f(0.04045));
}

@fragment fn fs_main(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let uv = position.xy / overlay.sizes.xy;
    let texel = vec2i(clamp(uv * overlay.sizes.zw, vec2f(0.0), overlay.sizes.zw - vec2f(1.0)));
    let here = point_at(texel);
    if (here.w <= 0.0) {
        discard;
    }
    let p = here.xyz;
    let across = nearer(p, point_at(texel - vec2i(1, 0)), point_at(texel + vec2i(1, 0)));
    let down = nearer(p, point_at(texel - vec2i(0, 1)), point_at(texel + vec2i(0, 1)));
    let n = normalize(cross(across, down));
    let facing = smoothstep(0.35, 0.65, abs(n.y));
    if (facing <= 0.0) {
        discard;
    }
    // The terrain tile and the place in it.
    let gx = overlay.origin.x + p.x;
    let gz = overlay.origin.y + p.z;
    let tx = floor((gx + 1024.0) / 2048.0);
    let tz = floor((gz + 1024.0) / 2048.0);
    var layer = -1;
    for (var i = 0; i < 9; i = i + 1) {
        let t = overlay.tiles[i];
        if (t.z != 0 && f32(t.x) == tx && f32(t.y) == tz) {
            layer = i;
        }
    }
    if (layer < 0) {
        discard;
    }
    let lx = gx - tx * 2048.0;
    let lz = gz - tz * 2048.0;
    let at = vec2f((lx + 1024.0) / 2048.0, (1024.0 - lz) / 2048.0);
    // Metres a screen pixel covers here (along the slope), in texels.
    let pixel = max(length(across), length(down)) / max(abs(n.y), 0.25);
    let lod = log2(max(pixel * overlay.origin.w / 2048.0, 1e-4));
    let c = textureSampleLevel(pictures, pictures_sampler, at, layer, lod);
    if (c.a <= 0.002) {
        discard;
    }
    var rgb = c.rgb;
    if (overlay.origin.z > 0.5) {
        rgb = to_linear(rgb / c.a) * c.a;
    }
    return vec4f(rgb * facing, c.a * facing);
}
)";

} // namespace

OverlayDecal::OverlayDecal(const WGPUDevice device) : device_(device), slots_(slot_count) {
    const WGPUBufferDescriptor descriptor{
        .usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(OverlayUniforms), .mappedAtCreation = false};
    uniforms_ = wgpuDeviceCreateBuffer(device_, &descriptor);
    const WGPUSamplerDescriptor sampler{
        .addressModeU = WGPUAddressMode_ClampToEdge,
        .addressModeV = WGPUAddressMode_ClampToEdge,
        .addressModeW = WGPUAddressMode_ClampToEdge,
        .magFilter = WGPUFilterMode_Linear,
        .minFilter = WGPUFilterMode_Linear,
        .mipmapFilter = WGPUMipmapFilterMode_Linear,
        .lodMaxClamp = 32.0f,
        .maxAnisotropy = 1,
    };
    sampler_ = wgpuDeviceCreateSampler(device_, &sampler);
}

OverlayDecal::~OverlayDecal() {
    for (auto* pipeline : {&single_, &multi_}) {
        if (pipeline->pipeline) wgpuRenderPipelineRelease(pipeline->pipeline);
        if (pipeline->layout) wgpuBindGroupLayoutRelease(pipeline->layout);
    }
    if (view_) wgpuTextureViewRelease(view_);
    if (texture_) wgpuTextureRelease(texture_);
    if (sampler_) wgpuSamplerRelease(sampler_);
    if (uniforms_) wgpuBufferRelease(uniforms_);
}

bool OverlayDecal::ensure_texture(const std::uint32_t size, const std::uint32_t levels) {
    if (texture_ && size_ == size && levels_ == levels) return true;
    if (view_) wgpuTextureViewRelease(view_);
    if (texture_) wgpuTextureRelease(texture_);
    view_ = nullptr;
    texture_ = nullptr;
    for (auto& slot : slots_) slot = {};
    const WGPUTextureDescriptor descriptor{
        .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst,
        .dimension = WGPUTextureDimension_2D,
        .size = {.width = size, .height = size, .depthOrArrayLayers = slot_count},
        .format = WGPUTextureFormat_RGBA8Unorm,
        .mipLevelCount = levels,
        .sampleCount = 1,
    };
    texture_ = wgpuDeviceCreateTexture(device_, &descriptor);
    if (!texture_) return false;
    const WGPUTextureViewDescriptor view{
        .format = WGPUTextureFormat_RGBA8Unorm,
        .dimension = WGPUTextureViewDimension_2DArray,
        .baseMipLevel = 0,
        .mipLevelCount = levels,
        .baseArrayLayer = 0,
        .arrayLayerCount = slot_count,
        .aspect = WGPUTextureAspect_All,
    };
    view_ = wgpuTextureCreateView(texture_, &view);
    size_ = size;
    levels_ = levels;
    return view_ != nullptr;
}

void OverlayDecal::set_pictures(const std::span<const OverlayDecalPicture> pictures) {
    // Tiles no longer shown free their layers.
    for (auto& slot : slots_) {
        if (!slot.used) continue;
        bool still = false;
        for (const auto& p : pictures) still = still || (p.tile_x == slot.tile_x && p.tile_z == slot.tile_z && p.levels);
        if (!still) slot = {};
    }
    const auto queue = wgpuDeviceGetQueue(device_);
    for (const auto& p : pictures) {
        if (!p.levels || p.levels->empty() || p.size == 0) continue;
        if (!ensure_texture(p.size, static_cast<std::uint32_t>(p.levels->size()))) break;
        Slot* slot = nullptr;
        for (auto& s : slots_)
            if (s.used && s.tile_x == p.tile_x && s.tile_z == p.tile_z) slot = &s;
        if (slot && slot->owner == p.owner) continue;
        if (!slot)
            for (auto& s : slots_)
                if (!s.used && !slot) slot = &s;
        if (!slot) continue;
        const auto layer = static_cast<std::uint32_t>(slot - slots_.data());
        std::uint32_t side = p.size;
        for (std::uint32_t level = 0; level < p.levels->size() && side > 0; ++level, side /= 2) {
            const auto& pixels = (*p.levels)[level];
            if (pixels.size() < static_cast<std::size_t>(side) * side * 4) break;
            const WGPUTexelCopyTextureInfo destination{
                .texture = texture_, .mipLevel = level, .origin = {.x = 0, .y = 0, .z = layer}, .aspect = WGPUTextureAspect_All};
            const WGPUTexelCopyBufferLayout layout{.offset = 0, .bytesPerRow = side * 4, .rowsPerImage = side};
            const WGPUExtent3D extent{.width = side, .height = side, .depthOrArrayLayers = 1};
            wgpuQueueWriteTexture(queue, &destination, pixels.data(), static_cast<std::size_t>(side) * side * 4, &layout, &extent);
        }
        slot->used = true;
        slot->tile_x = p.tile_x;
        slot->tile_z = p.tile_z;
        slot->owner = p.owner;
    }
    wgpuQueueRelease(queue);
}

bool OverlayDecal::empty() const noexcept {
    for (const auto& slot : slots_)
        if (slot.used) return false;
    return true;
}

void OverlayDecal::make(Pipeline& pipeline, const WGPUTextureFormat format, const bool multisampled) {
    if (pipeline.pipeline) wgpuRenderPipelineRelease(pipeline.pipeline);
    pipeline.pipeline = nullptr;
    pipeline.format = format;
    if (!pipeline.layout) {
        std::array<WGPUBindGroupLayoutEntry, 4> entries{};
        entries[0].binding = 0;
        entries[0].visibility = WGPUShaderStage_Fragment;
        entries[0].buffer.type = WGPUBufferBindingType_Uniform;
        entries[0].buffer.minBindingSize = sizeof(OverlayUniforms);
        entries[1].binding = 1;
        entries[1].visibility = WGPUShaderStage_Fragment;
        // One sample: read as plain numbers, which wgpu's GLSL can and a depth texture's textureLoad cannot (OpenGL).
        entries[1].texture.sampleType = multisampled ? WGPUTextureSampleType_Depth : WGPUTextureSampleType_UnfilterableFloat;
        entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
        entries[1].texture.multisampled = multisampled;
        entries[2].binding = 2;
        entries[2].visibility = WGPUShaderStage_Fragment;
        entries[2].texture.sampleType = WGPUTextureSampleType_Float;
        entries[2].texture.viewDimension = WGPUTextureViewDimension_2DArray;
        entries[3].binding = 3;
        entries[3].visibility = WGPUShaderStage_Fragment;
        entries[3].sampler.type = WGPUSamplerBindingType_Filtering;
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
    // Premultiplied: the picture over the frame, the frame's alpha kept.
    const WGPUBlendState blend{
        .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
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

void OverlayDecal::draw(const WGPUCommandEncoder encoder, const WGPUTextureView target, const WGPUTextureFormat format, const std::uint32_t width,
                        const std::uint32_t height, const WGPUTextureView depth, const bool multisampled, const std::uint32_t depth_width,
                        const std::uint32_t depth_height, const glm::mat4& view_projection, const OverlayDecalOrigin& origin) {
    if (!uniforms_ || !sampler_ || !view_ || !target || !depth || width == 0 || height == 0 || depth_width == 0 || depth_height == 0 || empty())
        return;
    auto& pipeline = multisampled ? multi_ : single_;
    if (!pipeline.pipeline || pipeline.format != format) make(pipeline, format, multisampled);
    if (!pipeline.pipeline) return;
    OverlayUniforms uniforms{};
    const glm::mat4 to_scene = glm::inverse(view_projection);
    const float* m = glm::value_ptr(to_scene);
    for (int i = 0; i < 16; ++i) uniforms.to_scene[i] = m[i];
    uniforms.origin[0] = origin.x;
    uniforms.origin[1] = origin.z;
    const bool srgb = format == WGPUTextureFormat_BGRA8UnormSrgb || format == WGPUTextureFormat_RGBA8UnormSrgb;
    uniforms.origin[2] = srgb ? 1.0f : 0.0f;
    uniforms.origin[3] = static_cast<float>(size_);
    uniforms.sizes[0] = static_cast<float>(width);
    uniforms.sizes[1] = static_cast<float>(height);
    uniforms.sizes[2] = static_cast<float>(depth_width);
    uniforms.sizes[3] = static_cast<float>(depth_height);
    for (std::uint32_t i = 0; i < slot_count; ++i) {
        uniforms.tiles[i][0] = slots_[i].tile_x - origin.tile_x;
        uniforms.tiles[i][1] = slots_[i].tile_z - origin.tile_z;
        uniforms.tiles[i][2] = slots_[i].used ? 1 : 0;
    }
    const auto queue = wgpuDeviceGetQueue(device_);
    wgpuQueueWriteBuffer(queue, uniforms_, 0, &uniforms, sizeof(uniforms));
    wgpuQueueRelease(queue);

    const std::array<WGPUBindGroupEntry, 4> entries{
        WGPUBindGroupEntry{.binding = 0, .buffer = uniforms_, .offset = 0, .size = sizeof(OverlayUniforms)},
        WGPUBindGroupEntry{.binding = 1, .textureView = depth},
        WGPUBindGroupEntry{.binding = 2, .textureView = view_},
        WGPUBindGroupEntry{.binding = 3, .sampler = sampler_},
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
