// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "bones_studio.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>
#include <optional>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <openrts/anim/schema.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/person_shape.hpp>
#include <openrts/renderer/webgpu_context.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

// The light stands by the eye: ahead of it, up, to the picture's right.
const glm::vec3 key_by_eye{0.60f, -0.74f, 0.30f};
constexpr std::uint32_t map_side = 1024;
constexpr std::uint32_t most_frame_side = 8192;
constexpr std::uint64_t most_larger_pixels = 4000000;

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

[[nodiscard]] std::string utf8(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

struct FloorUniform {
    glm::mat4 view_projection;
    glm::mat4 key; // world -> the light's map
    glm::mat4 top; // world -> the map from above
    glm::vec4 middle;   // xyz: what the floor lies round; w: its reach, m
    glm::vec4 size;     // the frame's width, height; a cell, m; how far the floor went back, m
    glm::vec4 blur;     // a tap's step in the light's map, in the one from above; the bias of each
    glm::vec4 back;     // rgb; a: 1 the floor is drawn (the eye is over it)
    glm::vec4 floor;    // rgb
    glm::vec4 line;     // rgb
};
static_assert(sizeof(FloorUniform) % 16 == 0);

// The backdrop, and the floor with its grid and the model's shadow, going
// over into the backdrop with the distance.
constexpr const char* floor_shader = R"(
struct Floor {
    view_projection: mat4x4<f32>,
    key: mat4x4<f32>,
    top: mat4x4<f32>,
    middle: vec4<f32>,
    size: vec4<f32>,
    blur: vec4<f32>,
    back: vec4<f32>,
    floor: vec4<f32>,
    line: vec4<f32>,
};
@group(0) @binding(0) var<uniform> stage: Floor;
@group(0) @binding(1) var key_map: texture_depth_2d;
@group(0) @binding(2) var top_map: texture_depth_2d;
@group(0) @binding(3) var shadow_sampler: sampler_comparison;

struct Surface {
    @builtin(position) clip: vec4<f32>,
    @location(0) world: vec3<f32>,
};

@vertex fn vs_back(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}

@vertex fn vs_floor(@builtin(vertex_index) i: u32) -> Surface {
    let p = vec2<f32>(f32(i & 1u), f32((i >> 1u) & 1u)) * 2.0 - 1.0;
    var out: Surface;
    out.world = vec3<f32>(stage.middle.x + p.x * stage.middle.w, 0.0, stage.middle.z + p.y * stage.middle.w);
    out.clip = stage.view_projection * vec4<f32>(out.world, 1.0);
    return out;
}

fn backdrop(row: f32) -> vec3<f32> {
    let t = clamp(row / max(stage.size.y, 1.0), 0.0, 1.0);
    return mix(stage.back.rgb, mix(stage.back.rgb, stage.floor.rgb, 0.45), smoothstep(0.0, 1.0, t));
}

fn grain(at: vec2<f32>) -> f32 {
    return fract(52.9829189 * fract(dot(at, vec2<f32>(0.06711056, 0.00583715))));
}

fn lit(map: texture_depth_2d, to_map: mat4x4<f32>, step: f32, bias: f32, world: vec3<f32>, at: vec2<f32>) -> f32 {
    let clip = to_map * vec4<f32>(world, 1.0);
    let shift = (vec2<f32>(grain(at), grain(at + vec2<f32>(37.0, 17.0))) - 0.5) * step;
    let uv = vec2<f32>(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5) + shift;
    var sum = 0.0;
    for (var j = -2; j <= 2; j = j + 1) {
        for (var i = -2; i <= 2; i = i + 1) {
            sum = sum + textureSampleCompareLevel(map, shadow_sampler, uv + vec2<f32>(f32(i), f32(j)) * step, clip.z - bias);
        }
    }
    let inside = uv.x > 0.0 && uv.x < 1.0 && uv.y > 0.0 && uv.y < 1.0 && clip.z < 1.0;
    return select(1.0, sum / 25.0, inside);
}

// A line at every whole number, `wide` pixels.
fn line_at(place: vec2<f32>, wide: f32) -> f32 {
    let step = max(fwidth(place), vec2<f32>(1e-6));
    let off = abs(fract(place - 0.5) - 0.5) / step;
    // Lines closer than a few pixels melt into an even tone.
    let far = clamp(1.2 - max(step.x, step.y) * 3.0, 0.0, 1.0);
    return clamp(wide - min(off.x, off.y), 0.0, 1.0) * far;
}

@fragment fn fs_back(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    return vec4<f32>(backdrop(at.y), 1.0);
}

@fragment fn fs_floor(input: Surface) -> @location(0) vec4<f32> {
    let place = vec2<f32>(input.world.x, input.world.z + stage.size.w) / stage.size.z;
    let grid = max(line_at(place, 1.0) * 0.45, line_at(place / 4.0, 1.4) * 0.8);
    let d = length(input.world.xz - stage.middle.xz) / stage.middle.w;
    let key = lit(key_map, stage.key, stage.blur.x, stage.blur.z, input.world, input.clip.xy);
    let sky = lit(top_map, stage.top, stage.blur.y, stage.blur.w, input.world, input.clip.xy);
    let pool = 1.0 + 0.20 * exp(-d * d * 14.0);
    let colour = mix(stage.floor.rgb * pool, stage.line.rgb, grid) * (1.0 - 0.46 * (1.0 - key)) * (1.0 - 0.42 * (1.0 - sky));
    return vec4<f32>(mix(colour, backdrop(input.clip.y), smoothstep(0.30, 0.95, d)), 1.0);
}
)";

// The frame to the picture ImGui shows: a pixel is the mean of its own.
constexpr const char* present_shader = R"(
@group(0) @binding(0) var<uniform> side: vec4<f32>;
@group(0) @binding(1) var frame: texture_2d<f32>;

@vertex fn vs_present(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}

@fragment fn fs_present(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    let wide = max(i32(side.x), 1);
    var colour = vec3<f32>(0.0);
    for (var j = 0; j < wide; j = j + 1) {
        for (var i = 0; i < wide; i = i + 1) {
            colour = colour + max(textureLoad(frame, vec2<i32>(at.xy) * wide + vec2<i32>(i, j), 0).rgb, vec3<f32>(0.0));
        }
    }
    // A little noise against the bands of a dark gradient in 8 bits.
    let noise = fract(52.9829189 * fract(dot(at.xy, vec2<f32>(0.06711056, 0.00583715)))) - 0.5;
    return vec4<f32>(clamp(colour / f32(wide * wide) + noise / 255.0, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}
)";

struct Texture {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;

    void release() {
        if (view) wgpuTextureViewRelease(view);
        if (texture) wgpuTextureRelease(texture);
        view = nullptr;
        texture = nullptr;
    }
};

[[nodiscard]] Texture make_texture(const WGPUDevice device, const std::uint32_t width, const std::uint32_t height, const WGPUTextureFormat format,
                                   const WGPUTextureUsage usage, const std::uint32_t samples) {
    Texture made;
    const WGPUTextureDescriptor descriptor{
        .usage = usage,
        .dimension = WGPUTextureDimension_2D,
        .size = {width, height, 1},
        .format = format,
        .mipLevelCount = 1,
        .sampleCount = samples,
    };
    made.texture = wgpuDeviceCreateTexture(device, &descriptor);
    if (made.texture) made.view = wgpuTextureCreateView(made.texture, nullptr);
    return made;
}

[[nodiscard]] WGPUBuffer make_uniform(const WGPUDevice device, const std::uint64_t size) {
    const WGPUBufferDescriptor descriptor{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = size};
    return wgpuDeviceCreateBuffer(device, &descriptor);
}

// A light's map over a box: world -> its clip space (ordinary depth, 0 near).
struct LightMap {
    glm::mat4 matrix{1.0f};
    float width = 1.0f, depth = 1.0f;
};
[[nodiscard]] LightMap light_map(const glm::vec3& travels, const glm::vec3& up, const glm::vec3& low, const glm::vec3& high) {
    const glm::vec3 centre = 0.5f * (low + high);
    const float reach = glm::length(high - low);
    const auto view = glm::lookAtRH(centre - travels * reach, centre, up);
    glm::vec3 least{1e9f}, most{-1e9f};
    for (int k = 0; k < 8; ++k) {
        const glm::vec3 corner{(k & 1) ? high.x : low.x, (k & 2) ? high.y : low.y, (k & 4) ? high.z : low.z};
        const glm::vec3 seen{view * glm::vec4{corner, 1.0f}};
        least = glm::min(least, seen);
        most = glm::max(most, seen);
    }
    // Square, for a tap as wide as it is high.
    const float half = 0.5f * (std::max)(most.x - least.x, most.y - least.y);
    const glm::vec2 middle{0.5f * (most.x + least.x), 0.5f * (most.y + least.y)};
    const float near_plane = -most.z - 0.1f, far_plane = -least.z + 0.1f;
    LightMap map;
    map.matrix = glm::orthoRH_ZO(middle.x - half, middle.x + half, middle.y - half, middle.y + half, near_plane, far_plane) * view;
    map.width = 2.0f * half;
    map.depth = far_plane - near_plane;
    return map;
}

[[nodiscard]] std::uint64_t mixed(std::uint64_t hash, const std::uint64_t value) {
    hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
    return hash;
}
[[nodiscard]] std::uint64_t bits(const float value) {
    std::uint32_t out = 0;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

} // namespace

struct BonesStudio::Impl {
    WGPUDevice device = nullptr;
    std::shared_ptr<const core::Vfs> vfs;
    std::unique_ptr<renderer::ModelRenderer> renderer;
    std::unique_ptr<renderer::ModelLibrary> library;
    std::uint32_t samples = 1, oversample = 2;

    WGPUBindGroupLayout floor_layout = nullptr, present_layout = nullptr;
    WGPURenderPipeline back_pipeline = nullptr, floor_pipeline = nullptr, present_pipeline = nullptr;
    WGPUSampler shadow_sampler = nullptr;
    WGPUBuffer floor_buffer = nullptr, present_buffer = nullptr;
    WGPUBindGroup floor_group = nullptr, present_group = nullptr;
    Texture key_map, top_map, colour, hdr, msaa, depth;
    std::uint32_t width = 0, height = 0, wide = 1;

    // The model shown: its path among the library's, what was asked for.
    std::string of;
    core::VirtualPath path;
    std::string error;
    std::future<renderer::StreamedModelAsset> load;
    std::vector<std::future<renderer::StreamedModelAsset>> orphans; // of models let go meanwhile

    editor::BonesViewAsk ask; // its spans empty
    std::vector<anim::Matrix34> bones, before;
    bool wanted = false;
    std::uint64_t drawn = 0; // what the picture shows (a hash); 0: nothing
    float draw_ms = 0.0f;
    // Pictures ImGui was given, let go since: released two frames on.
    std::vector<std::pair<Texture, std::uint64_t>> retired;
    std::uint64_t frame = 0;
    // close() was called: let go if nobody asks again soon (another graph's
    // tab opened: its preview takes the place of this one's).
    std::optional<std::chrono::steady_clock::time_point> closed;

    ~Impl() {
        let_go();
        for (auto& [texture, since] : retired) texture.release();
        for (auto& one : orphans)
            if (one.valid()) one.wait();
    }

    void drop_retired() {
        std::erase_if(retired, [&](auto& one) {
            if (one.second + 2 > frame) return false;
            one.first.release();
            return true;
        });
        std::erase_if(orphans, [](auto& one) { return !one.valid() || one.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
    }

    void release_frame() {
        for (auto* texture : {&hdr, &msaa, &depth}) texture->release();
        if (present_group) wgpuBindGroupRelease(present_group);
        present_group = nullptr;
    }

    void forget_model() {
        if (load.valid()) orphans.push_back(std::move(load));
        load = {};
        if (library && !path.str().empty()) library->remove(path);
        of.clear();
        path = {};
        error.clear();
        drawn = 0;
    }

    void let_go() {
        forget_model();
        if (library) library->clear();
        library.reset();
        if (renderer) {
            const auto queue = wgpuDeviceGetQueue(device);
            renderer->frame_submitted(queue);
            if (queue) wgpuQueueRelease(queue);
            renderer->collect_retired();
        }
        renderer.reset();
        release_frame();
        if (colour.view || colour.texture) retired.emplace_back(std::exchange(colour, {}), frame);
        width = height = 0;
        key_map.release();
        top_map.release();
        if (floor_group) wgpuBindGroupRelease(floor_group);
        floor_group = nullptr;
        for (auto* buffer : {&floor_buffer, &present_buffer}) {
            if (*buffer) wgpuBufferRelease(*buffer);
            *buffer = nullptr;
        }
        for (auto* pipeline : {&back_pipeline, &floor_pipeline, &present_pipeline}) {
            if (*pipeline) wgpuRenderPipelineRelease(*pipeline);
            *pipeline = nullptr;
        }
        for (auto* layout : {&floor_layout, &present_layout}) {
            if (*layout) wgpuBindGroupLayoutRelease(*layout);
            *layout = nullptr;
        }
        if (shadow_sampler) wgpuSamplerRelease(shadow_sampler);
        shadow_sampler = nullptr;
    }

    [[nodiscard]] bool ready() const { return renderer && renderer->ready() && back_pipeline && floor_pipeline && present_pipeline && floor_group; }

    void make() {
        samples = (std::max)(renderer::render_sample_count(), std::uint32_t{1});
        oversample = samples >= 4 ? 1 : 2;
        renderer = std::make_unique<renderer::ModelRenderer>(device, renderer::hdr_format);
        if (!renderer->ready()) return;
        renderer->set_cover(true); // the light's maps on the RTS path too
        library = std::make_unique<renderer::ModelLibrary>(*renderer, vfs);

        const auto shader_of = [&](const char* code) {
            const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = wgsl_name(code)};
            const WGPUShaderModuleDescriptor descriptor{.nextInChain = &source.chain};
            return wgpuDeviceCreateShaderModule(device, &descriptor);
        };
        const auto layout_of = [&](const WGPUBindGroupLayout group) {
            const WGPUPipelineLayoutDescriptor descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &group};
            return wgpuDeviceCreatePipelineLayout(device, &descriptor);
        };
        constexpr WGPUStencilFaceState keep{.compare = WGPUCompareFunction_Always,
                                            .failOp = WGPUStencilOperation_Keep,
                                            .depthFailOp = WGPUStencilOperation_Keep,
                                            .passOp = WGPUStencilOperation_Keep};
        {
            std::array<WGPUBindGroupLayoutEntry, 4> entries{};
            entries[0].binding = 0;
            entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
            entries[0].buffer.type = WGPUBufferBindingType_Uniform;
            entries[0].buffer.minBindingSize = sizeof(FloorUniform);
            for (std::uint32_t k = 1; k <= 2; ++k) {
                entries[k].binding = k;
                entries[k].visibility = WGPUShaderStage_Fragment;
                entries[k].texture.sampleType = WGPUTextureSampleType_Depth;
                entries[k].texture.viewDimension = WGPUTextureViewDimension_2D;
            }
            entries[3].binding = 3;
            entries[3].visibility = WGPUShaderStage_Fragment;
            entries[3].sampler.type = WGPUSamplerBindingType_Comparison;
            const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
            floor_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
            const auto layout = layout_of(floor_layout);
            const auto shader = shader_of(floor_shader);
            const WGPUColorTargetState target{.format = renderer::hdr_format, .writeMask = WGPUColorWriteMask_All};
            const auto pipeline_of = [&](const bool backdrop) {
                const WGPUDepthStencilState stands{
                    .format = renderer::depth_format,
                    .depthWriteEnabled = backdrop ? WGPUOptionalBool_False : WGPUOptionalBool_True,
                    .depthCompare = backdrop ? WGPUCompareFunction_Always : renderer::depth_nearer_or_equal,
                    .stencilFront = keep,
                    .stencilBack = keep,
                    .stencilReadMask = ~0u,
                    .stencilWriteMask = ~0u,
                };
                const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name(backdrop ? "fs_back" : "fs_floor"), .targetCount = 1, .targets = &target};
                const WGPURenderPipelineDescriptor pipeline{
                    .layout = layout,
                    .vertex = {.module = shader, .entryPoint = wgsl_name(backdrop ? "vs_back" : "vs_floor")},
                    .primitive = {.topology = backdrop ? WGPUPrimitiveTopology_TriangleList : WGPUPrimitiveTopology_TriangleStrip},
                    .depthStencil = &stands,
                    .multisample = {.count = samples, .mask = ~0u},
                    .fragment = &fragment,
                };
                return wgpuDeviceCreateRenderPipeline(device, &pipeline);
            };
            if (shader && layout) {
                back_pipeline = pipeline_of(true);
                floor_pipeline = pipeline_of(false);
            }
            if (shader) wgpuShaderModuleRelease(shader);
            if (layout) wgpuPipelineLayoutRelease(layout);
        }
        {
            std::array<WGPUBindGroupLayoutEntry, 2> entries{};
            entries[0].binding = 0;
            entries[0].visibility = WGPUShaderStage_Fragment;
            entries[0].buffer.type = WGPUBufferBindingType_Uniform;
            entries[0].buffer.minBindingSize = sizeof(glm::vec4);
            entries[1].binding = 1;
            entries[1].visibility = WGPUShaderStage_Fragment;
            entries[1].texture.sampleType = WGPUTextureSampleType_Float;
            entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
            const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
            present_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
            const auto layout = layout_of(present_layout);
            const auto shader = shader_of(present_shader);
            const WGPUColorTargetState target{.format = WGPUTextureFormat_RGBA8Unorm, .writeMask = WGPUColorWriteMask_All};
            const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name("fs_present"), .targetCount = 1, .targets = &target};
            const WGPURenderPipelineDescriptor pipeline{
                .layout = layout,
                .vertex = {.module = shader, .entryPoint = wgsl_name("vs_present")},
                .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
                .multisample = {.count = 1, .mask = ~0u},
                .fragment = &fragment,
            };
            if (shader && layout) present_pipeline = wgpuDeviceCreateRenderPipeline(device, &pipeline);
            if (shader) wgpuShaderModuleRelease(shader);
            if (layout) wgpuPipelineLayoutRelease(layout);
        }
        const WGPUSamplerDescriptor sampler{
            .addressModeU = WGPUAddressMode_ClampToEdge,
            .addressModeV = WGPUAddressMode_ClampToEdge,
            .addressModeW = WGPUAddressMode_ClampToEdge,
            .magFilter = WGPUFilterMode_Linear,
            .minFilter = WGPUFilterMode_Linear,
            .mipmapFilter = WGPUMipmapFilterMode_Nearest,
            .lodMaxClamp = 32.0f,
            .compare = WGPUCompareFunction_LessEqual,
            .maxAnisotropy = 1,
        };
        shadow_sampler = wgpuDeviceCreateSampler(device, &sampler);
        constexpr auto drawn_and_read = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        key_map = make_texture(device, map_side, map_side, renderer::depth_format, drawn_and_read, 1);
        top_map = make_texture(device, map_side, map_side, renderer::depth_format, drawn_and_read, 1);
        floor_buffer = make_uniform(device, sizeof(FloorUniform));
        present_buffer = make_uniform(device, sizeof(glm::vec4));
        if (!floor_layout || !shadow_sampler || !key_map.view || !top_map.view || !floor_buffer || !present_buffer) return;
        const std::array<WGPUBindGroupEntry, 4> entries{
            WGPUBindGroupEntry{.binding = 0, .buffer = floor_buffer, .offset = 0, .size = sizeof(FloorUniform)},
            WGPUBindGroupEntry{.binding = 1, .textureView = key_map.view},
            WGPUBindGroupEntry{.binding = 2, .textureView = top_map.view},
            WGPUBindGroupEntry{.binding = 3, .sampler = shadow_sampler},
        };
        const WGPUBindGroupDescriptor descriptor{.layout = floor_layout, .entryCount = entries.size(), .entries = entries.data()};
        floor_group = wgpuDeviceCreateBindGroup(device, &descriptor);
    }

    [[nodiscard]] bool ensure(const std::uint32_t w, const std::uint32_t h) {
        if (width == w && height == h && colour.view && present_group) return true;
        release_frame();
        if (colour.view || colour.texture) retired.emplace_back(std::exchange(colour, {}), frame);
        width = w;
        height = h;
        drawn = 0;
        const bool larger = w * oversample <= most_frame_side && h * oversample <= most_frame_side && std::uint64_t{w} * h * oversample * oversample <= most_larger_pixels;
        wide = larger ? oversample : 1;
        constexpr auto drawn_and_read = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        colour = make_texture(device, w, h, WGPUTextureFormat_RGBA8Unorm, drawn_and_read, 1);
        hdr = make_texture(device, w * wide, h * wide, renderer::hdr_format, drawn_and_read, 1);
        depth = make_texture(device, w * wide, h * wide, renderer::depth_format, WGPUTextureUsage_RenderAttachment, samples);
        if (samples > 1) msaa = make_texture(device, w * wide, h * wide, renderer::hdr_format, WGPUTextureUsage_RenderAttachment, samples);
        if (!colour.view || !hdr.view || !depth.view || (samples > 1 && !msaa.view)) return false;
        if (samples > 1) renderer::clear_new_targets(device, {hdr.view});
        const std::array<WGPUBindGroupEntry, 2> entries{
            WGPUBindGroupEntry{.binding = 0, .buffer = present_buffer, .offset = 0, .size = sizeof(glm::vec4)},
            WGPUBindGroupEntry{.binding = 1, .textureView = hdr.view},
        };
        const WGPUBindGroupDescriptor descriptor{.layout = present_layout, .entryCount = entries.size(), .entries = entries.data()};
        present_group = wgpuDeviceCreateBindGroup(device, &descriptor);
        return present_group != nullptr;
    }

    // The model asked for, read aside.
    void want() {
        std::string now = ask.file.empty() ? ask.model + "." + std::to_string(ask.colours) : utf8(ask.file) + "." + std::to_string(ask.version);
        if (now == of) return;
        forget_model();
        of = std::move(now);
        if (!ask.file.empty()) {
            // A file of a folder: the pictures beside it are found as in a mod's.
            const auto name = core::VirtualPath::parse(utf8(ask.file.filename()));
            if (!name) return void(error = tr("the file does not open"));
            path = *name;
            load = std::async(std::launch::async, [folder = ask.file.parent_path(), path = path] {
                const core::LoadSlot load_slot;
                core::Vfs files;
                files.mount_directory(folder);
                files.build_index();
                return renderer::load_model_asset(files, path, {});
            });
            return;
        }
        const auto file = ask.model.find('.') == std::string::npos ? renderer::person_path(ask.model, ask.colours) : core::VirtualPath::parse(ask.model).value_or(core::VirtualPath{});
        path = file;
        load = std::async(std::launch::async, [files = vfs, path = path] {
            const core::LoadSlot load_slot;
            return renderer::load_model_asset(*files, path, {});
        });
    }

    void draw() {
        want();
        if (load.valid() && load.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto asset = load.get();
            if (asset.ok()) library->add(std::move(asset));
            else error = asset.error;
        }
        library->update(2);
        auto* model = path.str().empty() ? nullptr : library->find(path);
        if (!model && !load.valid() && error.empty() && !library->pending(path)) error = tr("the file does not open");
        const auto changes = library->changes();
        std::uint64_t now = mixed(mixed(0x51ED270B1ull, ask.stamp), changes.made);
        now = mixed(mixed(now, changes.let_go), model != nullptr);
        for (const float value : {ask.eye.x, ask.eye.y, ask.eye.z, ask.target.x, ask.target.y, ask.target.z, ask.fov, ask.floor_shift, ask.background[0], ask.background[1], ask.background[2]})
            now = mixed(now, bits(value));
        if (now == drawn || !ensure(static_cast<std::uint32_t>(ask.width), static_cast<std::uint32_t>(ask.height))) return;
        drawn = now;

        const float distance = (std::max)(glm::length(ask.target - ask.eye), 0.05f);
        // The game's x is mirrored on the screen.
        const auto view = glm::scale(glm::mat4{1.0f}, glm::vec3{-1.0f, 1.0f, 1.0f}) * glm::lookAtRH(ask.eye, ask.target, glm::vec3{0.0f, 1.0f, 0.0f});
        const auto view_projection =
            renderer::reversed_z_perspective(ask.fov, static_cast<float>(width) / static_cast<float>(height), (std::max)(distance * 0.02f, 0.01f), distance * 100.0f) * view;
        glm::vec3 ahead{ask.target.x - ask.eye.x, 0.0f, ask.target.z - ask.eye.z};
        ahead = glm::length(ahead) > 1e-4f ? glm::normalize(ahead) : glm::vec3{0.0f, 0.0f, 1.0f};
        const glm::vec3 right{ahead.z, 0.0f, -ahead.x};
        const auto key_light = glm::normalize(key_by_eye.x * ahead + glm::vec3{0.0f, key_by_eye.y, 0.0f} + key_by_eye.z * right);

        // What casts a shadow: the model at rest and room for its moves.
        const auto bounds = model ? model->bounds() : renderer::ModelBounds{.center = {0.0f, 0.9f, 0.0f}, .radius = 1.0f};
        const float reach = (std::max)(bounds.radius * 1.35f, 0.1f);
        const glm::vec3 low{bounds.center.x - reach, (std::min)(-0.02f * reach, bounds.center.y - reach), bounds.center.z - reach}, high = bounds.center + glm::vec3{reach};
        const auto key = light_map(key_light, glm::vec3{0.0f, 1.0f, 0.0f}, low, high);
        const auto top = light_map(glm::vec3{0.0f, -1.0f, 0.0f}, glm::vec3{1.0f, 0.0f, 0.0f}, low, high);

        renderer::ModelLighting lighting;
        lighting.sun_diffuse = glm::vec4{1.0f, 0.985f, 0.96f, 1.0f};
        lighting.sun_ambient = glm::vec4{0.56f, 0.58f, 0.62f, 1.0f};
        lighting.sun_direction = key_light;
        const auto encoding = std::exchange(renderer::frame_encoding(), renderer::FrameEncoding::gamma);
        renderer->begin_frame({.view_projection = view_projection, .camera_position = ask.eye, .lighting = lighting});
        renderer->set_effects(nullptr);
        if (model) renderer->submit(*model, glm::mat4{1.0f}, renderer::BonePose{.bones = bones, .before = before, .stood = std::nullopt, .stamp = ask.stamp});
        renderer->prepare();
        renderer::frame_encoding() = encoding;

        FloorUniform uniform{};
        uniform.view_projection = view_projection;
        uniform.key = key.matrix;
        uniform.top = top.matrix;
        const float floor_reach = (std::max)(distance * 3.0f, reach * 2.5f);
        uniform.middle = glm::vec4{bounds.center.x, 0.0f, bounds.center.z, floor_reach};
        const float cell = distance > 40.0f ? 5.0f : distance > 12.0f ? 1.0f : distance > 1.0f ? 0.25f : 0.05f;
        uniform.size = glm::vec4{static_cast<float>(width * wide), static_cast<float>(height * wide), cell, std::fmod(ask.floor_shift, cell * 4.0f)};
        uniform.blur = glm::vec4{reach * 0.010f / key.width, reach * 0.045f / top.width, reach * 0.01f / key.depth, reach * 0.01f / top.depth};
        const glm::vec3 window{ask.background[0], ask.background[1], ask.background[2]};
        const bool dark = glm::dot(window, glm::vec3{0.299f, 0.587f, 0.114f}) < 0.5f;
        uniform.back = glm::vec4{window, 1.0f};
        const glm::vec3 ground = dark ? window * 1.25f + glm::vec3{0.15f, 0.155f, 0.165f} : window * 0.90f;
        uniform.floor = glm::vec4{ground, 1.0f};
        uniform.line = glm::vec4{dark ? ground * 1.75f : ground * 0.72f, 1.0f};
        const glm::vec4 side{static_cast<float>(wide), 0.0f, 0.0f, 0.0f};
        const auto queue = wgpuDeviceGetQueue(device);
        wgpuQueueWriteBuffer(queue, floor_buffer, 0, &uniform, sizeof(uniform));
        wgpuQueueWriteBuffer(queue, present_buffer, 0, &side, sizeof(side));

        const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
        const auto depth_of = [](const WGPUTextureView target, const float clear, const WGPUStoreOp store) {
            return WGPURenderPassDepthStencilAttachment{
                .view = target,
                .depthLoadOp = WGPULoadOp_Clear,
                .depthStoreOp = store,
                .depthClearValue = clear,
                .depthReadOnly = false,
                .stencilLoadOp = WGPULoadOp_Undefined,
                .stencilStoreOp = WGPUStoreOp_Undefined,
                .stencilReadOnly = true,
            };
        };
        const auto map_pass = [&](const Texture& map, const std::uint32_t slot, const glm::mat4& matrix) {
            const auto attached = depth_of(map.view, 1.0f, WGPUStoreOp_Store);
            const WGPURenderPassDescriptor descriptor{.depthStencilAttachment = &attached};
            const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            renderer->render_depth(pass, slot, matrix, renderer::DepthPassKind::shadow);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        };
        map_pass(key_map, 0, key.matrix);
        map_pass(top_map, 1, top.matrix);
        {
            const WGPURenderPassColorAttachment into{
                .view = samples > 1 ? msaa.view : hdr.view,
                .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                .resolveTarget = samples > 1 ? hdr.view : nullptr,
                .loadOp = WGPULoadOp_Clear,
                .storeOp = samples > 1 ? WGPUStoreOp_Discard : WGPUStoreOp_Store,
                .clearValue = {0.0, 0.0, 0.0, 1.0},
            };
            const auto attached = depth_of(depth.view, renderer::depth_clear_value, WGPUStoreOp_Discard);
            const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &into, .depthStencilAttachment = &attached};
            const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, floor_group, 0, nullptr);
            wgpuRenderPassEncoderSetPipeline(pass, back_pipeline);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            if (ask.eye.y > 0.0f) { // from below there is no floor
                wgpuRenderPassEncoderSetPipeline(pass, floor_pipeline);
                wgpuRenderPassEncoderDraw(pass, 4, 1, 0, 0);
            }
            renderer->render(pass);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
        {
            const WGPURenderPassColorAttachment into{.view = colour.view, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store};
            const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &into};
            const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            wgpuRenderPassEncoderSetPipeline(pass, present_pipeline);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, present_group, 0, nullptr);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
        const auto commands = renderer::finish_commands(encoder);
        if (commands) wgpuQueueSubmit(queue, 1, &commands);
        renderer->frame_submitted(queue);
        if (commands) wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
        if (queue) wgpuQueueRelease(queue);
    }
};

BonesStudio::BonesStudio(const WGPUDevice device) : impl_(std::make_unique<Impl>()) {
    impl_->device = device;
}

BonesStudio::~BonesStudio() = default;

std::vector<editor::BonesModel> BonesStudio::people(const core::Vfs& vfs) {
    std::vector<editor::BonesModel> out;
    const auto folder = core::VirtualPath::parse(std::string(renderer::people_folder));
    if (!folder) return out;
    for (const auto& entry : vfs.list(*folder)) {
        if (entry.directory || entry.path.extension() != ".figure") continue;
        const std::string name(entry.path.with_extension("").filename());
        const auto figure = renderer::load_person_figure(vfs, name);
        if (!figure || !figure->ok() || !figure->rig) continue;
        out.push_back({.id = name, .name = name, .graph = figure->graph, .colours = (std::max)(figure->colour_sets, std::uint32_t{1})});
    }
    return out;
}

std::shared_ptr<const anim::Rig> BonesStudio::rig(const core::Vfs& vfs, const std::string& id, std::string& error) {
    const auto figure = renderer::load_person_figure(vfs, id);
    if (!figure) return nullptr;
    error = figure->error;
    return figure->rig;
}

editor::BonesViewShown BonesStudio::view(const editor::BonesViewAsk& ask, std::shared_ptr<const core::Vfs> vfs) {
    auto& impl = *impl_;
    editor::BonesViewShown shown;
    if (!vfs || ask.width < 8 || ask.height < 8) return shown;
    if (vfs != impl.vfs || (impl.renderer && impl.samples != (std::max)(renderer::render_sample_count(), std::uint32_t{1}))) impl.let_go();
    impl.vfs = std::move(vfs);
    if (!impl.renderer) impl.make();
    if (!impl.ready()) return shown;
    impl.ask = ask;
    impl.ask.width = (std::min)(ask.width, 4096);
    impl.ask.height = (std::min)(ask.height, 4096);
    impl.bones.assign(ask.bones.begin(), ask.bones.end());
    impl.before.assign(ask.before.begin(), ask.before.end());
    impl.ask.bones = impl.ask.before = {};
    impl.wanted = true;
    impl.closed.reset();
    // As of the last drawing; none of another size.
    if (impl.drawn != 0) shown.texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(impl.colour.view));
    shown.error = impl.error;
    shown.loading = impl.error.empty() && (impl.path.str().empty() || !impl.library->find(impl.path));
    shown.draw_ms = impl.draw_ms;
    return shown;
}

void BonesStudio::draw() {
    auto& impl = *impl_;
    ++impl.frame;
    impl.drop_retired();
    if (impl.closed && std::chrono::steady_clock::now() - *impl.closed > std::chrono::seconds(3)) {
        impl.closed.reset();
        impl.let_go();
        impl.vfs.reset();
    }
    if (!std::exchange(impl.wanted, false) || !impl.ready()) return;
    const auto begun = std::chrono::steady_clock::now();
    impl.draw();
    impl.renderer->collect_retired();
    impl.draw_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - begun).count();
}

void BonesStudio::close() {
    if (impl_->renderer) impl_->closed = std::chrono::steady_clock::now();
}

} // namespace openrts::viewer
