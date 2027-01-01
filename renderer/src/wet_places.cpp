// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "wet_places.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace openrts::renderer {

namespace {

[[nodiscard]] float smooth(const float a, const float b, const float x) noexcept {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] float lattice(std::uint32_t x, std::uint32_t y, std::uint32_t octave) noexcept {
    std::uint32_t h = x * 0x9E3779B1u ^ y * 0x85EBCA77u ^ (octave + 11u) * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu);
}

} // namespace

SceneWet scene_wet(const AirWeather& weather, const RainLeft& left) noexcept {
    SceneWet out;
    if (weather.season == rts::Season::winter || (weather.snow && weather.precipitation > 0.0f)) return out;
    const float falling = weather.snow ? 0.0f : std::clamp(weather.precipitation, 0.0f, 1.0f);
    const float damp = dew_wet * (std::max)(mist_of(weather).dew, 0.7f * night_damp(weather.season, weather.time_of_day, weather.sun));
    out.wet = (std::max)(std::clamp(left.wet, 0.0f, 1.0f), damp);
    // Puddles stand on wet ground.
    out.puddles = std::clamp(left.puddles, 0.0f, 1.0f);
    out.falling = falling;
    out.time = static_cast<float>(std::fmod((std::max)(weather.time_of_day, 0.0), 1024.0));
    return out;
}

std::vector<std::uint8_t> wet_picture(const int size) {
    std::vector<std::uint8_t> picture(static_cast<std::size_t>(size) * size);
    constexpr std::array<std::pair<std::uint32_t, float>, 5> octaves{{{6, 0.42f}, {13, 0.27f}, {27, 0.16f}, {55, 0.1f}, {101, 0.05f}}};
    for (int j = 0; j < size; ++j) {
        for (int i = 0; i < size; ++i) {
            float value = 0.0f;
            for (std::uint32_t o = 0; o < octaves.size(); ++o) {
                const auto [count, share] = octaves[o];
                const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(size) * static_cast<float>(count);
                const float v = (static_cast<float>(j) + 0.5f) / static_cast<float>(size) * static_cast<float>(count);
                const auto x = static_cast<std::uint32_t>(u), y = static_cast<std::uint32_t>(v);
                const float fu = smooth(0.0f, 1.0f, u - static_cast<float>(x)), fv = smooth(0.0f, 1.0f, v - static_cast<float>(y));
                const auto at = [&](const std::uint32_t a, const std::uint32_t b) { return lattice(a % count, b % count, o); };
                const float near_row = at(x, y) * (1.0f - fu) + at(x + 1, y) * fu, far_row = at(x, y + 1) * (1.0f - fu) + at(x + 1, y + 1) * fu;
                value += share * (near_row * (1.0f - fv) + far_row * fv);
            }
            // The lattices' sum keeps to the middle: stretched over the whole.
            picture[static_cast<std::size_t>(j) * size + i] = static_cast<std::uint8_t>(std::lround(255.0f * smooth(0.22f, 0.78f, value)));
        }
    }
    return picture;
}

glm::vec4 wet_picture_place(const double x, const double z) noexcept {
    const auto turn = [](const double at, const double side) { return static_cast<float>(at / side - std::floor(at / side)); };
    constexpr double wide = wet_picture_side * wet_picture_wide;
    return {turn(x, wet_picture_side), turn(z, wet_picture_side), turn(x, wide), turn(z, wide)};
}

} // namespace openrts::renderer

#ifdef OPENRTS_HAS_WGPU
#include <cstring>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>

#include "shader_code.hpp"
#include "shader_loops.hpp"

namespace openrts::renderer::detail {

namespace {

[[nodiscard]] WGPUStringView name(const char* text) { return {text, std::strlen(text)}; }

// effects/wet_mask.wgsl's Wet.
struct WetUniform {
    glm::mat4 inv_view_projection{1.0f};
    glm::mat4 to_room{1.0f};
    glm::vec4 eye{0.0f};        // xyz the camera, w 1 in a room
    glm::vec4 room_lower{0.0f};
    glm::vec4 room_upper{0.0f};
    glm::vec4 cover{0.0f};      // xy its corner (scene x, z), z texels a metre, w texels a side (0: no map)
    glm::vec4 weather{0.0f};    // x wet, y puddles, z the rain falling, w the rings' clock (s)
    glm::vec4 picture{0.0f};    // its place at the space's origin (wet_picture_place)
    glm::vec4 scale{0.0f};      // x, y: its turns a metre, near and wide; z: the map's heights' shift (m); w: Frame::night
    glm::vec4 ground{0.0f};     // xy the ground's map's corner (scene x, z), z 1 / its side (0: none), w its base's height (scene)
};

// world/snow_cover.wgsl's Cover.
struct CoverUniform {
    float size[4];
};

// The map from 200 m above the eye down to 200 m below it.
constexpr float cover_above = 200.0f;
constexpr float cover_depth = 400.0f;
constexpr std::uint64_t cover_bytes = std::uint64_t{wet_cover_size} * wet_cover_size * 4u;
constexpr std::uint32_t picture_size = 512;

} // namespace

struct WetPlaces::Impl {
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;

    WGPUTexture cover_depth_texture = nullptr;
    WGPUTextureView cover_depth_view = nullptr;
    WGPUBuffer eroded = nullptr, heights = nullptr, cover_uniform = nullptr, uniform = nullptr;
    WGPUBindGroupLayout cover_layout = nullptr, layout = nullptr;
    WGPUComputePipeline erode = nullptr, dilate = nullptr, places = nullptr;
    WGPUBindGroup cover_group = nullptr;
    WGPUTexture picture = nullptr;
    WGPUTextureView picture_view = nullptr;
    WGPUTexture ground = nullptr;
    WGPUTextureView ground_view = nullptr;
    std::uint64_t ground_number = 0; // the map it holds
    WGPUSampler sampler = nullptr;

    WGPUTexture image_texture = nullptr;
    WGPUTextureView image_view = nullptr;
    std::uint32_t width = 0, height = 0;
    // The image's pass's group, with the depth it was made for.
    WGPUBindGroup group = nullptr;
    WGPUTextureView group_depth = nullptr;

    // The map as it was drawn last: its middle (route x, z), its heights'
    // place (route y less the scene's then), when.
    glm::dvec2 centre{0.0};
    double base = 0.0;
    double drawn_at = 0.0;
    bool drawn = false;
    bool due = false;
    glm::mat4 cover_matrix{1.0f};

    void release_group() {
        if (group) wgpuBindGroupRelease(group);
        group = nullptr;
        group_depth = nullptr;
    }
    void release_image() {
        release_group();
        if (image_view) wgpuTextureViewRelease(image_view);
        if (image_texture) wgpuTextureRelease(image_texture);
        image_view = nullptr;
        image_texture = nullptr;
        width = height = 0;
    }
    ~Impl() {
        release_image();
        for (auto p : {erode, dilate, places})
            if (p) wgpuComputePipelineRelease(p);
        if (cover_group) wgpuBindGroupRelease(cover_group);
        for (auto l : {cover_layout, layout})
            if (l) wgpuBindGroupLayoutRelease(l);
        for (auto b : {eroded, heights, cover_uniform, uniform})
            if (b) wgpuBufferRelease(b);
        for (auto v : {cover_depth_view, picture_view, ground_view})
            if (v) wgpuTextureViewRelease(v);
        for (auto t : {cover_depth_texture, picture, ground})
            if (t) wgpuTextureRelease(t);
        if (sampler) wgpuSamplerRelease(sampler);
        if (queue) wgpuQueueRelease(queue);
    }

    [[nodiscard]] WGPUBuffer buffer(const char* label, const WGPUBufferUsage usage, const std::uint64_t size) const {
        const WGPUBufferDescriptor descriptor{.label = name(label), .usage = usage, .size = size};
        return wgpuDeviceCreateBuffer(device, &descriptor);
    }
    [[nodiscard]] WGPUComputePipeline pipeline(const WGPUBindGroupLayout with, const char* piece, const char* entry) const {
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = name(shader_code(piece))};
        const WGPUShaderModuleDescriptor descriptor{.nextInChain = &source.chain};
        const auto module = create_own_shader_module(device, &descriptor);
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &with};
        const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        const WGPUComputePipelineDescriptor d{.label = name(piece), .layout = pipeline_layout, .compute = {.module = module, .entryPoint = name(entry)}};
        const auto made = wgpuDeviceCreateComputePipeline(device, &d);
        wgpuPipelineLayoutRelease(pipeline_layout);
        wgpuShaderModuleRelease(module);
        return made;
    }
    void make_picture() {
        std::uint32_t mips = 1;
        while ((picture_size >> mips) != 0) ++mips;
        const WGPUTextureDescriptor descriptor{.label = name("wet places"),
                                               .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst,
                                               .dimension = WGPUTextureDimension_2D,
                                               .size = {picture_size, picture_size, 1},
                                               .format = WGPUTextureFormat_R8Unorm,
                                               .mipLevelCount = mips,
                                               .sampleCount = 1};
        picture = wgpuDeviceCreateTexture(device, &descriptor);
        if (!picture) return;
        picture_view = wgpuTextureCreateView(picture, nullptr);
        auto level = wet_picture(picture_size);
        for (std::uint32_t mip = 0, size = picture_size; mip < mips; ++mip, size /= 2) {
            if (mip > 0) {
                std::vector<std::uint8_t> next(static_cast<std::size_t>(size) * size);
                for (std::size_t j = 0; j < size; ++j)
                    for (std::size_t i = 0; i < size; ++i) {
                        const auto* p = &level[(j * 2) * size * 2 + i * 2];
                        next[j * size + i] = static_cast<std::uint8_t>((p[0] + p[1] + p[size * 2] + p[size * 2 + 1] + 2) / 4);
                    }
                level = std::move(next);
            }
            const WGPUTexelCopyTextureInfo target{.texture = picture, .mipLevel = mip};
            const WGPUTexelCopyBufferLayout rows{.bytesPerRow = size, .rowsPerImage = size};
            const WGPUExtent3D extent{size, size, 1};
            wgpuQueueWriteTexture(queue, &target, level.data(), level.size(), &rows, &extent);
        }
    }
};

WetPlaces::WetPlaces(const WGPUDevice device) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    if (!device) return;
    impl.queue = wgpuDeviceGetQueue(device);
    if (!impl.queue) return;
    {
        const WGPUTextureDescriptor texture{.label = name("wet-cover-depth"),
                                            .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding,
                                            .dimension = WGPUTextureDimension_2D,
                                            .size = {wet_cover_size, wet_cover_size, 1},
                                            .format = depth_format,
                                            .mipLevelCount = 1,
                                            .sampleCount = 1};
        impl.cover_depth_texture = wgpuDeviceCreateTexture(device, &texture);
        if (!impl.cover_depth_texture) return;
        impl.cover_depth_view = wgpuTextureCreateView(impl.cover_depth_texture, nullptr);
    }
    impl.eroded = impl.buffer("wet-cover-eroded", WGPUBufferUsage_Storage, cover_bytes);
    impl.heights = impl.buffer("wet-cover", WGPUBufferUsage_Storage, cover_bytes);
    impl.cover_uniform = impl.buffer("wet-cover-numbers", WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, sizeof(CoverUniform));
    impl.uniform = impl.buffer("wet-places-numbers", WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, sizeof(WetUniform));
    impl.make_picture();
    {
        const WGPUTextureDescriptor texture{.label = name("wet-ground"),
                                            .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst,
                                            .dimension = WGPUTextureDimension_2D,
                                            .size = {GroundMistMap::cells, GroundMistMap::cells, 1},
                                            .format = WGPUTextureFormat_RGBA16Float,
                                            .mipLevelCount = 1,
                                            .sampleCount = 1};
        impl.ground = wgpuDeviceCreateTexture(device, &texture);
        if (!impl.ground) return;
        impl.ground_view = wgpuTextureCreateView(impl.ground, nullptr);
    }
    const WGPUSamplerDescriptor sampling{.addressModeU = WGPUAddressMode_Repeat,
                                         .addressModeV = WGPUAddressMode_Repeat,
                                         .addressModeW = WGPUAddressMode_Repeat,
                                         .magFilter = WGPUFilterMode_Linear,
                                         .minFilter = WGPUFilterMode_Linear,
                                         .mipmapFilter = WGPUMipmapFilterMode_Linear,
                                         .lodMinClamp = 0.0f,
                                         .lodMaxClamp = 32.0f,
                                         .maxAnisotropy = 1};
    impl.sampler = wgpuDeviceCreateSampler(device, &sampling);
    if (!impl.eroded || !impl.heights || !impl.cover_uniform || !impl.uniform || !impl.picture_view || !impl.sampler) return;

    const auto of_buffer = [](const std::uint32_t binding, const WGPUBufferBindingType type, const std::uint64_t least) {
        WGPUBindGroupLayoutEntry e{};
        e.binding = binding;
        e.visibility = WGPUShaderStage_Compute;
        e.buffer.type = type;
        e.buffer.minBindingSize = least;
        return e;
    };
    const auto of_texture = [](const std::uint32_t binding, const WGPUTextureSampleType type) {
        WGPUBindGroupLayoutEntry e{};
        e.binding = binding;
        e.visibility = WGPUShaderStage_Compute;
        e.texture.sampleType = type;
        e.texture.viewDimension = WGPUTextureViewDimension_2D;
        return e;
    };
    {
        const std::array<WGPUBindGroupLayoutEntry, 4> entries{of_buffer(0, WGPUBufferBindingType_Uniform, sizeof(CoverUniform)),
                                                              of_texture(1, WGPUTextureSampleType_Depth),
                                                              of_buffer(2, WGPUBufferBindingType_Storage, 4),
                                                              of_buffer(3, WGPUBufferBindingType_Storage, 4)};
        const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
        impl.cover_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
        impl.erode = impl.pipeline(impl.cover_layout, "world/snow_cover", "cs_erode");
        impl.dilate = impl.pipeline(impl.cover_layout, "world/snow_cover", "cs_dilate");
        std::array<WGPUBindGroupEntry, 4> bound{};
        bound[0] = {.binding = 0, .buffer = impl.cover_uniform, .size = sizeof(CoverUniform)};
        bound[1] = {.binding = 1, .textureView = impl.cover_depth_view};
        bound[2] = {.binding = 2, .buffer = impl.eroded, .size = cover_bytes};
        bound[3] = {.binding = 3, .buffer = impl.heights, .size = cover_bytes};
        const WGPUBindGroupDescriptor group{.layout = impl.cover_layout, .entryCount = bound.size(), .entries = bound.data()};
        impl.cover_group = wgpuDeviceCreateBindGroup(device, &group);
    }
    {
        WGPUBindGroupLayoutEntry sampled{};
        sampled.binding = 4;
        sampled.visibility = WGPUShaderStage_Compute;
        sampled.sampler.type = WGPUSamplerBindingType_Filtering;
        WGPUBindGroupLayoutEntry out{};
        out.binding = 5;
        out.visibility = WGPUShaderStage_Compute;
        out.storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
        out.storageTexture.format = WGPUTextureFormat_RGBA8Unorm;
        out.storageTexture.viewDimension = WGPUTextureViewDimension_2D;
        const std::array<WGPUBindGroupLayoutEntry, 7> entries{of_buffer(0, WGPUBufferBindingType_Uniform, sizeof(WetUniform)),
                                                              of_texture(1, WGPUTextureSampleType_Depth),
                                                              of_buffer(2, WGPUBufferBindingType_ReadOnlyStorage, 4),
                                                              of_texture(3, WGPUTextureSampleType_Float),
                                                              sampled,
                                                              out,
                                                              of_texture(6, WGPUTextureSampleType_Float)};
        const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
        impl.layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
        impl.places = impl.pipeline(impl.layout, "effects/wet_mask", "cs_places");
    }
}

WetPlaces::~WetPlaces() = default;

bool WetPlaces::ready() const noexcept { return impl_->erode && impl_->dilate && impl_->places && impl_->cover_group; }

bool WetPlaces::resize(const std::uint32_t width, const std::uint32_t height) {
    auto& impl = *impl_;
    if (!ready() || width == 0 || height == 0) return false;
    if (impl.image_view && impl.width == width && impl.height == height) return true;
    impl.release_image();
    const WGPUTextureDescriptor texture{.label = name("wet places a pixel"),
                                        .usage = WGPUTextureUsage_StorageBinding | WGPUTextureUsage_TextureBinding,
                                        .dimension = WGPUTextureDimension_2D,
                                        .size = {width, height, 1},
                                        .format = WGPUTextureFormat_RGBA8Unorm,
                                        .mipLevelCount = 1,
                                        .sampleCount = 1};
    impl.image_texture = wgpuDeviceCreateTexture(impl.device, &texture);
    if (!impl.image_texture) return false;
    impl.image_view = wgpuTextureCreateView(impl.image_texture, nullptr);
    impl.width = width;
    impl.height = height;
    return impl.image_view != nullptr;
}

void WetPlaces::release_image() { impl_->release_image(); }

WGPUTextureView WetPlaces::image() const noexcept { return impl_->image_view; }

bool WetPlaces::plan_cover(const glm::vec3& eye, const glm::dvec3& origin, const double now) {
    auto& impl = *impl_;
    const glm::dvec2 at{origin.x + eye.x, origin.z + eye.z};
    // Anew 16 m on, or 3 s after (tiles read in meanwhile, the map editor).
    impl.due = ready() && (!impl.drawn || now - impl.drawn_at > 3.0 || now < impl.drawn_at || glm::length(at - impl.centre) > 16.0);
    if (!impl.due) return false;
    // On whole texels of the route, so its edges stay where they were.
    constexpr double texel = 2.0 * static_cast<double>(wet_cover_half) / wet_cover_size;
    impl.centre = glm::round(at / texel) * texel;
    impl.drawn_at = now;
    impl.drawn = true;
    const glm::vec3 from{static_cast<float>(impl.centre.x - origin.x), eye.y + cover_above, static_cast<float>(impl.centre.y - origin.z)};
    // Its heights are the scene's of now; the scene's origin may move on.
    impl.base = origin.y;
    impl.cover_matrix = glm::orthoRH_ZO(-wet_cover_half, wet_cover_half, -wet_cover_half, wet_cover_half, 0.0f, cover_depth)
                        * glm::lookAtRH(from, from - glm::vec3{0.0f, 1.0f, 0.0f}, glm::vec3{0.0f, 0.0f, -1.0f});
    const float radius = std::clamp(std::floor(wet_cover_thin / (2.0f * static_cast<float>(texel))), 1.0f, 5.0f);
    const CoverUniform numbers{{static_cast<float>(wet_cover_size), radius, from.y, cover_depth}};
    wgpuQueueWriteBuffer(impl.queue, impl.cover_uniform, 0, &numbers, sizeof(numbers));
    return true;
}

void WetPlaces::prepare(const Frame& frame) {
    auto& impl = *impl_;
    if (!ready()) return;
    WetUniform u;
    u.inv_view_projection = glm::inverse(frame.view_projection);
    u.eye = {frame.eye, frame.in_room ? 1.0f : 0.0f};
    if (frame.in_room) {
        u.to_room = frame.to_room;
        u.room_lower = {frame.room_lower, 0.0f};
        u.room_upper = {frame.room_upper, 0.0f};
    }
    if (impl.drawn) {
        u.cover = {static_cast<float>(impl.centre.x - frame.origin.x) - wet_cover_half, static_cast<float>(impl.centre.y - frame.origin.z) - wet_cover_half,
                   static_cast<float>(wet_cover_size) / (2.0f * wet_cover_half), static_cast<float>(wet_cover_size)};
    }
    u.weather = {frame.wet.wet, frame.wet.puddles, frame.wet.falling, frame.wet.time};
    u.picture = wet_picture_place(frame.origin.x, frame.origin.z);
    u.scale = {static_cast<float>(1.0 / wet_picture_side), static_cast<float>(1.0 / (wet_picture_side * wet_picture_wide)),
               static_cast<float>(impl.base - frame.origin.y), frame.night};
    if (const auto& map = frame.ground; map && map->wet_halves.size() == static_cast<std::size_t>(GroundMistMap::cells) * GroundMistMap::cells * 4) {
        if (map->number != impl.ground_number) {
            const WGPUTexelCopyTextureInfo target{.texture = impl.ground};
            const WGPUTexelCopyBufferLayout rows{.bytesPerRow = GroundMistMap::cells * 8, .rowsPerImage = GroundMistMap::cells};
            const WGPUExtent3D extent{GroundMistMap::cells, GroundMistMap::cells, 1};
            wgpuQueueWriteTexture(impl.queue, &target, map->wet_halves.data(), map->wet_halves.size() * sizeof(std::uint16_t), &rows, &extent);
            impl.ground_number = map->number;
        }
        u.ground = {static_cast<float>(map->west - frame.origin.x), static_cast<float>(map->south - frame.origin.z), static_cast<float>(1.0 / GroundMistMap::side),
                    static_cast<float>(map->base - frame.origin.y)};
    }
    wgpuQueueWriteBuffer(impl.queue, impl.uniform, 0, &u, sizeof(u));
}

void WetPlaces::record(const WGPUCommandEncoder encoder, const WGPUTextureView depth, const CoverDraw& draw) {
    auto& impl = *impl_;
    if (!ready() || !encoder || !depth || !impl.image_view) return;
    if (impl.due) {
        {
            const auto timestamps = render_pass_timestamps(GpuPass::wet_cover);
            const WGPURenderPassDepthStencilAttachment attachment{.view = impl.cover_depth_view,
                                                                  .depthLoadOp = WGPULoadOp_Clear,
                                                                  .depthStoreOp = WGPUStoreOp_Store,
                                                                  .depthClearValue = 1.0f,
                                                                  .depthReadOnly = false,
                                                                  .stencilLoadOp = WGPULoadOp_Undefined,
                                                                  .stencilStoreOp = WGPUStoreOp_Undefined,
                                                                  .stencilReadOnly = true};
            const WGPURenderPassDescriptor descriptor{.label = name("wet-cover"),
                                                      .depthStencilAttachment = &attachment,
                                                      .timestampWrites = timestamps ? &*timestamps : nullptr};
            const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            if (draw) draw(pass, impl.cover_matrix);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
        const auto writes = compute_pass_timestamps(GpuPass::wet_cover);
        const WGPUComputePassDescriptor descriptor{.label = name("wet-cover-open"), .timestampWrites = writes ? &*writes : nullptr};
        const auto pass = wgpuCommandEncoderBeginComputePass(encoder, &descriptor);
        constexpr std::uint32_t groups = (wet_cover_size + 7u) / 8u;
        wgpuComputePassEncoderSetBindGroup(pass, 0, impl.cover_group, 0, nullptr);
        wgpuComputePassEncoderSetPipeline(pass, impl.erode);
        wgpuComputePassEncoderDispatchWorkgroups(pass, groups, groups, 1);
        wgpuComputePassEncoderSetPipeline(pass, impl.dilate);
        wgpuComputePassEncoderDispatchWorkgroups(pass, groups, groups, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
        impl.due = false;
    }
    if (!impl.group || impl.group_depth != depth) {
        impl.release_group();
        std::array<WGPUBindGroupEntry, 7> bound{};
        bound[6] = {.binding = 6, .textureView = impl.ground_view};
        bound[0] = {.binding = 0, .buffer = impl.uniform, .size = sizeof(WetUniform)};
        bound[1] = {.binding = 1, .textureView = depth};
        bound[2] = {.binding = 2, .buffer = impl.heights, .size = cover_bytes};
        bound[3] = {.binding = 3, .textureView = impl.picture_view};
        bound[4] = {.binding = 4, .sampler = impl.sampler};
        bound[5] = {.binding = 5, .textureView = impl.image_view};
        const WGPUBindGroupDescriptor descriptor{.layout = impl.layout, .entryCount = bound.size(), .entries = bound.data()};
        impl.group = wgpuDeviceCreateBindGroup(impl.device, &descriptor);
        impl.group_depth = depth;
        if (!impl.group) return;
    }
    const auto writes = compute_pass_timestamps(GpuPass::wet_places);
    const WGPUComputePassDescriptor descriptor{.label = name("wet-places"), .timestampWrites = writes ? &*writes : nullptr};
    const auto pass = wgpuCommandEncoderBeginComputePass(encoder, &descriptor);
    wgpuComputePassEncoderSetPipeline(pass, impl.places);
    wgpuComputePassEncoderSetBindGroup(pass, 0, impl.group, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass, (impl.width + 7u) / 8u, (impl.height + 7u) / 8u, 1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
}

} // namespace openrts::renderer::detail
#endif
