// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "snow_air.hpp"

#ifdef OPENRTS_HAS_WGPU
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include "shader_code.hpp"
#include "shader_loops.hpp"

namespace openrts::renderer::detail {

namespace {

WGPUStringView name(const char* text) {
    return {text, std::strlen(text)};
}

// wind_volume.wgsl's Solve.
struct SolveUniform {
    std::int32_t low[4];
    std::int32_t lmod[4];
    float low_scene[4];
    float wind[4];
    float large[4];
    float gusts[4];
    float cover[4];
    float cover_dy[4];
};

// Its Car.
struct CarBox {
    glm::mat4 to_local;
    glm::vec4 low;
    glm::vec4 high;
    glm::vec4 velocity;
};
static_assert(sizeof(CarBox) == 112);

// snow_cover.wgsl's Cover.
struct CoverUniform {
    float size[4];
};

constexpr std::uint32_t most_cars = 32;
// The shelters' map from 200 m above the eye down to 200 m below it.
constexpr float cover_above = 200.0f;
constexpr float cover_depth = 400.0f;
constexpr std::uint32_t cells = static_cast<std::uint32_t>(wind_cells_x * wind_cells_y * wind_cells_z);

WGPUBuffer storage(const WGPUDevice device, const char* label, const std::uint64_t size, const WGPUBufferUsage extra = WGPUBufferUsage_None) {
    const WGPUBufferDescriptor descriptor{.label = name(label), .usage = WGPUBufferUsage_Storage | extra, .size = size};
    return wgpuDeviceCreateBuffer(device, &descriptor);
}

WGPUBindGroupLayoutEntry buffer_entry(const std::uint32_t binding, const WGPUBufferBindingType type, const std::uint64_t least) {
    WGPUBindGroupLayoutEntry e{};
    e.binding = binding;
    e.visibility = WGPUShaderStage_Compute;
    e.buffer.type = type;
    e.buffer.minBindingSize = least;
    return e;
}

WGPUBindGroupLayoutEntry texture_entry(const std::uint32_t binding, const WGPUTextureSampleType type, const WGPUTextureViewDimension dimension) {
    WGPUBindGroupLayoutEntry e{};
    e.binding = binding;
    e.visibility = WGPUShaderStage_Compute;
    e.texture.sampleType = type;
    e.texture.viewDimension = dimension;
    return e;
}

WGPUBindGroupEntry bound_buffer(const std::uint32_t binding, const WGPUBuffer buffer, const std::uint64_t size) {
    WGPUBindGroupEntry e{};
    e.binding = binding;
    e.buffer = buffer;
    e.size = size;
    return e;
}

WGPUBindGroupEntry bound_view(const std::uint32_t binding, const WGPUTextureView view) {
    WGPUBindGroupEntry e{};
    e.binding = binding;
    e.textureView = view;
    return e;
}

} // namespace

struct SnowAir::Impl {
    WGPUDevice device = nullptr;
    // The air: A (set up), B (carried), C (the result, kept to the next frame).
    std::array<WGPUTexture, 3> air{};
    std::array<WGPUTextureView, 3> air_view{};
    std::array<WGPUBuffer, 2> pressure{};
    WGPUBuffer divergence = nullptr;
    WGPUBuffer stamps = nullptr;
    WGPUBuffer cars = nullptr;
    WGPUBuffer solve_uniform = nullptr;
    WGPUBindGroupLayout solve_layout = nullptr;
    WGPUComputePipeline setup = nullptr, advect = nullptr, divergent = nullptr, jacobi = nullptr, project = nullptr;
    // setup, advect, divergence, jacobi from P0, jacobi from P1, project.
    std::array<WGPUBindGroup, 6> groups{};

    // The shelters' map.
    WGPUTexture cover_depth_texture = nullptr;
    WGPUTextureView cover_depth_view = nullptr;
    WGPUBuffer eroded = nullptr;
    WGPUBuffer heights = nullptr;
    WGPUBuffer cover_uniform = nullptr;
    WGPUBindGroupLayout cover_layout = nullptr;
    WGPUComputePipeline erode = nullptr, dilate = nullptr;
    WGPUBindGroup cover_group = nullptr;
    CoverPlace cover{};
    double cover_shift_y = 0.0; // the origin's shift (y) when it was drawn
    float cover_top = 0.0f;      // its top's height then (scene)

    // The volume this frame: its lowest world cell.
    glm::ivec3 low{0};
    bool solved = false;
    // The cars' last places (world) and speeds, by key.
    struct Track {
        glm::dvec3 place{0.0};
        glm::vec3 velocity{0.0f};
        double time = 0.0;
        bool seen = false;
    };
    std::unordered_map<std::uint64_t, Track> tracks;

    ~Impl() {
        for (auto g : groups)
            if (g) wgpuBindGroupRelease(g);
        for (auto p : {setup, advect, divergent, jacobi, project, erode, dilate})
            if (p) wgpuComputePipelineRelease(p);
        if (cover_group) wgpuBindGroupRelease(cover_group);
        if (cover_layout) wgpuBindGroupLayoutRelease(cover_layout);
        if (solve_layout) wgpuBindGroupLayoutRelease(solve_layout);
        for (auto b : {pressure[0], pressure[1], divergence, stamps, cars, solve_uniform, eroded, heights, cover_uniform})
            if (b) wgpuBufferRelease(b);
        for (auto v : air_view)
            if (v) wgpuTextureViewRelease(v);
        for (auto t : air)
            if (t) wgpuTextureRelease(t);
        if (cover_depth_view) wgpuTextureViewRelease(cover_depth_view);
        if (cover_depth_texture) wgpuTextureRelease(cover_depth_texture);
    }
};

SnowAir::SnowAir(const WGPUDevice device, const WGPUTextureView noise, const WGPUSampler sampler) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    if (!device || !noise || !sampler) return;

    // The air's textures, pressures and the rest.
    for (std::size_t k = 0; k < impl.air.size(); ++k) {
        const WGPUTextureDescriptor texture{
            .label = name("wind-volume"),
            .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_StorageBinding,
            .dimension = WGPUTextureDimension_3D,
            .size = {.width = wind_cells_x, .height = wind_cells_y, .depthOrArrayLayers = wind_cells_z},
            .format = WGPUTextureFormat_RGBA16Float,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        impl.air[k] = wgpuDeviceCreateTexture(device, &texture);
        if (!impl.air[k]) return;
        impl.air_view[k] = wgpuTextureCreateView(impl.air[k], nullptr);
    }
    for (auto& p : impl.pressure) p = storage(device, "wind-pressure", cells * 4u);
    impl.divergence = storage(device, "wind-divergence", cells * 4u);
    impl.stamps = storage(device, "wind-stamps", cells * 4u);
    impl.cars = storage(device, "wind-cars", most_cars * sizeof(CarBox), WGPUBufferUsage_CopyDst);
    {
        const WGPUBufferDescriptor uniform{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(SolveUniform)};
        impl.solve_uniform = wgpuDeviceCreateBuffer(device, &uniform);
    }
    // The shelters' map.
    {
        const WGPUTextureDescriptor texture{
            .label = name("snow-cover-depth"),
            .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = cover_size, .height = cover_size, .depthOrArrayLayers = 1},
            .format = depth_format,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        impl.cover_depth_texture = wgpuDeviceCreateTexture(device, &texture);
        if (!impl.cover_depth_texture) return;
        impl.cover_depth_view = wgpuTextureCreateView(impl.cover_depth_texture, nullptr);
    }
    impl.eroded = storage(device, "snow-cover-eroded", cover_bytes());
    impl.heights = storage(device, "snow-cover", cover_bytes());
    {
        const WGPUBufferDescriptor uniform{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(CoverUniform)};
        impl.cover_uniform = wgpuDeviceCreateBuffer(device, &uniform);
    }
    for (auto b : {impl.pressure[0], impl.pressure[1], impl.divergence, impl.stamps, impl.cars, impl.solve_uniform, impl.eroded,
                   impl.heights, impl.cover_uniform})
        if (!b) return;

    // The cover's pipelines.
    {
        std::array<WGPUBindGroupLayoutEntry, 4> entries{
            buffer_entry(0, WGPUBufferBindingType_Uniform, sizeof(CoverUniform)),
            texture_entry(1, WGPUTextureSampleType_Depth, WGPUTextureViewDimension_2D),
            buffer_entry(2, WGPUBufferBindingType_Storage, 4),
            buffer_entry(3, WGPUBufferBindingType_Storage, 4),
        };
        const WGPUBindGroupLayoutDescriptor layout{.entryCount = entries.size(), .entries = entries.data()};
        impl.cover_layout = wgpuDeviceCreateBindGroupLayout(device, &layout);
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = name(shader_code("world/snow_cover"))};
        const WGPUShaderModuleDescriptor module_descriptor{.nextInChain = &source.chain};
        const auto module = detail::create_own_shader_module(device, &module_descriptor);
        const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.cover_layout};
        const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
        const auto pipeline = [&](const char* entry) {
            const WGPUComputePipelineDescriptor d{.layout = pipeline_layout, .compute = {.module = module, .entryPoint = name(entry)}};
            return wgpuDeviceCreateComputePipeline(device, &d);
        };
        impl.erode = pipeline("cs_erode");
        impl.dilate = pipeline("cs_dilate");
        wgpuPipelineLayoutRelease(pipeline_layout);
        wgpuShaderModuleRelease(module);
        std::array<WGPUBindGroupEntry, 4> bound{
            bound_buffer(0, impl.cover_uniform, sizeof(CoverUniform)),
            bound_view(1, impl.cover_depth_view),
            bound_buffer(2, impl.eroded, cover_bytes()),
            bound_buffer(3, impl.heights, cover_bytes()),
        };
        const WGPUBindGroupDescriptor group{.layout = impl.cover_layout, .entryCount = bound.size(), .entries = bound.data()};
        impl.cover_group = wgpuDeviceCreateBindGroup(device, &group);
    }

    // The solver's.
    {
        WGPUBindGroupLayoutEntry out{};
        out.binding = 6;
        out.visibility = WGPUShaderStage_Compute;
        out.storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
        out.storageTexture.format = WGPUTextureFormat_RGBA16Float;
        out.storageTexture.viewDimension = WGPUTextureViewDimension_3D;
        WGPUBindGroupLayoutEntry filtering{};
        filtering.binding = 2;
        filtering.visibility = WGPUShaderStage_Compute;
        filtering.sampler.type = WGPUSamplerBindingType_Filtering;
        std::array<WGPUBindGroupLayoutEntry, 11> entries{
            buffer_entry(0, WGPUBufferBindingType_Uniform, sizeof(SolveUniform)),
            texture_entry(1, WGPUTextureSampleType_Float, WGPUTextureViewDimension_3D),
            filtering,
            buffer_entry(3, WGPUBufferBindingType_ReadOnlyStorage, 4),
            buffer_entry(4, WGPUBufferBindingType_ReadOnlyStorage, sizeof(CarBox)),
            texture_entry(5, WGPUTextureSampleType_Float, WGPUTextureViewDimension_3D),
            out,
            buffer_entry(7, WGPUBufferBindingType_Storage, 4),
            buffer_entry(8, WGPUBufferBindingType_ReadOnlyStorage, 4),
            buffer_entry(9, WGPUBufferBindingType_Storage, 4),
            buffer_entry(10, WGPUBufferBindingType_Storage, 4),
        };
        const WGPUBindGroupLayoutDescriptor layout{.entryCount = entries.size(), .entries = entries.data()};
        impl.solve_layout = wgpuDeviceCreateBindGroupLayout(device, &layout);
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = name(shader_code("world/wind_volume"))};
        const WGPUShaderModuleDescriptor module_descriptor{.nextInChain = &source.chain};
        const auto module = detail::create_own_shader_module(device, &module_descriptor);
        const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.solve_layout};
        const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
        const auto pipeline = [&](const char* entry) {
            const WGPUComputePipelineDescriptor d{.layout = pipeline_layout, .compute = {.module = module, .entryPoint = name(entry)}};
            return wgpuDeviceCreateComputePipeline(device, &d);
        };
        impl.setup = pipeline("cs_setup");
        impl.advect = pipeline("cs_advect");
        impl.divergent = pipeline("cs_divergence");
        impl.jacobi = pipeline("cs_jacobi");
        impl.project = pipeline("cs_project");
        wgpuPipelineLayoutRelease(pipeline_layout);
        wgpuShaderModuleRelease(module);

        // in, out, the pressure read, the pressure written.
        struct Wiring {
            int in, out, p_in, p_out;
        };
        constexpr std::array<Wiring, 6> wiring{{
            {2, 0, 1, 0}, // setup: last frame's air into A; new cells' pressure into P0
            {0, 1, 0, 1}, // advect: A into B
            {1, 2, 0, 1}, // divergence of B
            {1, 2, 0, 1}, // jacobi P0 -> P1
            {1, 2, 1, 0}, // jacobi P1 -> P0
            {1, 2, 0, 1}, // project B less P0's push into C
        }};
        for (std::size_t g = 0; g < wiring.size(); ++g) {
            const auto& w = wiring[g];
            WGPUBindGroupEntry filtered{};
            filtered.binding = 2;
            filtered.sampler = sampler;
            std::array<WGPUBindGroupEntry, 11> bound{
                bound_buffer(0, impl.solve_uniform, sizeof(SolveUniform)),
                bound_view(1, noise),
                filtered,
                bound_buffer(3, impl.heights, cover_bytes()),
                bound_buffer(4, impl.cars, most_cars * sizeof(CarBox)),
                bound_view(5, impl.air_view[static_cast<std::size_t>(w.in)]),
                bound_view(6, impl.air_view[static_cast<std::size_t>(w.out)]),
                bound_buffer(7, impl.stamps, cells * 4u),
                bound_buffer(8, impl.pressure[static_cast<std::size_t>(w.p_in)], cells * 4u),
                bound_buffer(9, impl.pressure[static_cast<std::size_t>(w.p_out)], cells * 4u),
                bound_buffer(10, impl.divergence, cells * 4u),
            };
            const WGPUBindGroupDescriptor group{.layout = impl.solve_layout, .entryCount = bound.size(), .entries = bound.data()};
            impl.groups[g] = wgpuDeviceCreateBindGroup(device, &group);
        }
    }
}

SnowAir::~SnowAir() = default;

bool SnowAir::ready() const noexcept {
    const auto& impl = *impl_;
    for (auto g : impl.groups)
        if (!g) return false;
    return impl.setup && impl.advect && impl.divergent && impl.jacobi && impl.project && impl.erode && impl.dilate && impl.cover_group;
}

float SnowAir::cover_range(const float reach) noexcept {
    return cover_half(reach) * 1.42f;
}

bool SnowAir::cover_due(const glm::dvec3& eye_world, const float reach, const double now) const {
    return ready() && cover_stale(impl_->cover, {eye_world.x, eye_world.z}, cover_half(reach), now);
}

void SnowAir::draw_cover(const WGPUCommandEncoder encoder, const glm::dvec3& eye_world, const glm::dvec3& origin_shift, const float reach,
                         const double now, const CoverDraw& draw) {
    auto& impl = *impl_;
    if (!ready() || !encoder || !draw) return;
    const float half = cover_half(reach);
    const glm::dvec2 centre = cover_centre({eye_world.x, eye_world.z}, half);
    // From above, the scene's: x to the right, z down the picture (its rows).
    const glm::vec3 at{static_cast<float>(centre.x - origin_shift.x), static_cast<float>(eye_world.y - origin_shift.y) + cover_above,
                       static_cast<float>(centre.y - origin_shift.z)};
    const glm::mat4 view = glm::lookAtRH(at, at - glm::vec3{0.0f, 1.0f, 0.0f}, glm::vec3{0.0f, 0.0f, -1.0f});
    const glm::mat4 projection = glm::orthoRH_ZO(-half, half, -half, half, 0.0f, cover_depth);
    {
        const auto timestamps = render_pass_timestamps(GpuPass::snow_cover);
        WGPURenderPassDepthStencilAttachment depth{};
        depth.view = impl.cover_depth_view;
        depth.depthLoadOp = WGPULoadOp_Clear;
        depth.depthStoreOp = WGPUStoreOp_Store;
        depth.depthClearValue = 1.0f;
        depth.stencilLoadOp = WGPULoadOp_Undefined;
        depth.stencilStoreOp = WGPUStoreOp_Undefined;
        depth.stencilReadOnly = true;
        const WGPURenderPassDescriptor descriptor{
            .label = name("snow-cover"),
            .colorAttachmentCount = 0,
            .depthStencilAttachment = &depth,
            .timestampWrites = timestamps ? &*timestamps : nullptr,
        };
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        draw(pass, projection * view);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }
    // Opened: things narrower than cover_thin taken out.
    const float texel = 2.0f * half / static_cast<float>(cover_size);
    const float radius = std::clamp(std::floor(cover_thin / (2.0f * texel)), 1.0f, 5.0f);
    const CoverUniform u{{static_cast<float>(cover_size), radius, at.y, cover_depth}};
    const auto queue = wgpuDeviceGetQueue(impl.device);
    if (!queue) return;
    wgpuQueueWriteBuffer(queue, impl.cover_uniform, 0, &u, sizeof(u));
    wgpuQueueRelease(queue);
    const WGPUComputePassDescriptor descriptor{.label = name("snow-cover-open")};
    const auto pass = wgpuCommandEncoderBeginComputePass(encoder, &descriptor);
    wgpuComputePassEncoderSetBindGroup(pass, 0, impl.cover_group, 0, nullptr);
    const std::uint32_t groups = (cover_size + 7u) / 8u;
    wgpuComputePassEncoderSetPipeline(pass, impl.erode);
    wgpuComputePassEncoderDispatchWorkgroups(pass, groups, groups, 1);
    wgpuComputePassEncoderSetPipeline(pass, impl.dilate);
    wgpuComputePassEncoderDispatchWorkgroups(pass, groups, groups, 1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    impl.cover = {.centre = centre, .half = half, .time = now, .valid = true};
    impl.cover_shift_y = origin_shift.y;
    impl.cover_top = at.y;
}

void SnowAir::solve(const WGPUCommandEncoder encoder, const Step& step) {
    auto& impl = *impl_;
    if (!ready() || !encoder) return;
    impl.low = wind_window(step.eye_world);
    const glm::ivec3 lmod{wrap_cell(impl.low.x, wind_cells_x), wrap_cell(impl.low.y, wind_cells_y), wrap_cell(impl.low.z, wind_cells_z)};

    // The cars in the volume (and a little round it), each with its speed
    // from its last place, smoothed over some 0.2 s.
    for (auto& [key, track] : impl.tracks) track.seen = false;
    std::vector<CarBox> boxes;
    const glm::dvec3 low_world = glm::dvec3{impl.low} * wind_cell;
    const glm::dvec3 high_world = low_world + glm::dvec3{wind_cells_x, wind_cells_y, wind_cells_z} * wind_cell;
    for (const auto& car : step.cars) {
        const glm::vec3 middle = glm::vec3{car.transform * glm::vec4{(car.low + car.high) * 0.5f, 1.0f}};
        const glm::dvec3 place = glm::dvec3{middle} + step.origin_shift;
        auto& track = impl.tracks[car.key];
        if (track.time > 0.0 && step.time > track.time) {
            const auto v = glm::vec3{(place - track.place) / (step.time - track.time)};
            // A jump (a train put elsewhere): no speed from it.
            if (glm::length(v) < 150.0f) {
                const float keep = std::exp(-static_cast<float>(step.time - track.time) / 0.2f);
                track.velocity = track.velocity * keep + v * (1.0f - keep);
            } else {
                track.velocity = glm::vec3{0.0f};
            }
        }
        if (step.time != track.time) {
            track.place = place;
            track.time = step.time;
        }
        track.seen = true;
        const float reach = glm::length(car.high - car.low) * 0.5f + 3.0f;
        if (boxes.size() >= most_cars) continue;
        bool near = true;
        for (int k = 0; k < 3; ++k)
            if (place[k] < low_world[k] - reach || place[k] > high_world[k] + reach) near = false;
        if (!near) continue;
        boxes.push_back({glm::inverse(car.transform), glm::vec4{car.low, 0.0f}, glm::vec4{car.high, 0.0f}, glm::vec4{track.velocity, 0.0f}});
    }
    std::erase_if(impl.tracks, [](const auto& entry) { return !entry.second.seen; });
    // Paused: the air as it was.
    if (step.dt <= 0.0f && impl.solved) return;

    SolveUniform u{};
    for (int k = 0; k < 3; ++k) {
        u.low[k] = impl.low[k];
        u.lmod[k] = lmod[k];
        u.low_scene[k] = static_cast<float>(low_world[k] - step.origin_shift[k]);
        u.wind[k] = step.wind[k];
    }
    u.lmod[3] = static_cast<std::int32_t>(boxes.size());
    u.low_scene[3] = static_cast<float>(wind_cell);
    u.wind[3] = step.dt;
    for (int k = 0; k < 4; ++k) {
        u.large[k] = step.large[k];
        u.gusts[k] = step.gusts[k];
    }
    const auto place = cover_place(step.origin_shift);
    for (int k = 0; k < 4; ++k) u.cover[k] = place[k];
    u.cover_dy[0] = cover_dy(step.origin_shift);
    const auto queue = wgpuDeviceGetQueue(impl.device);
    if (!queue) return;
    wgpuQueueWriteBuffer(queue, impl.solve_uniform, 0, &u, sizeof(u));
    if (!boxes.empty()) wgpuQueueWriteBuffer(queue, impl.cars, 0, boxes.data(), boxes.size() * sizeof(CarBox));
    wgpuQueueRelease(queue);

    const auto timestamps = compute_pass_timestamps(GpuPass::wind_volume);
    const WGPUComputePassDescriptor descriptor{.label = name("wind-volume"), .timestampWrites = timestamps ? &*timestamps : nullptr};
    const auto pass = wgpuCommandEncoderBeginComputePass(encoder, &descriptor);
    const auto run = [&](const WGPUComputePipeline pipeline, const std::size_t group) {
        wgpuComputePassEncoderSetPipeline(pass, pipeline);
        wgpuComputePassEncoderSetBindGroup(pass, 0, impl.groups[group], 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, wind_cells_x / 4, wind_cells_y / 4, wind_cells_z / 4);
    };
    run(impl.setup, 0);
    run(impl.advect, 1);
    run(impl.divergent, 2);
    for (int k = 0; k < wind_pressure_steps; ++k) run(impl.jacobi, 3 + static_cast<std::size_t>(k & 1));
    run(impl.project, 5);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    impl.solved = true;
}

WGPUTextureView SnowAir::air() const noexcept {
    return impl_->air_view[2];
}

WGPUBuffer SnowAir::cover_heights() const noexcept {
    return impl_->heights;
}

std::uint64_t SnowAir::cover_bytes() noexcept {
    return static_cast<std::uint64_t>(cover_size) * cover_size * 4u;
}

glm::vec4 SnowAir::cover_place(const glm::dvec3& origin_shift) const {
    const auto& c = impl_->cover;
    if (!c.valid) return glm::vec4{0.0f};
    return {static_cast<float>(c.centre.x - origin_shift.x), static_cast<float>(c.centre.y - origin_shift.z), c.half,
            static_cast<float>(cover_size)};
}

float SnowAir::cover_dy(const glm::dvec3& origin_shift) const {
    return static_cast<float>(impl_->cover_shift_y - origin_shift.y);
}

glm::vec4 SnowAir::volume_low(const glm::dvec3& origin_shift) const {
    if (!impl_->solved) return glm::vec4{0.0f};
    const glm::dvec3 low = glm::dvec3{impl_->low} * wind_cell - origin_shift;
    return {static_cast<float>(low.x), static_cast<float>(low.y), static_cast<float>(low.z), static_cast<float>(wind_cell)};
}

glm::vec4 SnowAir::volume_lmod() const {
    const auto& low = impl_->low;
    return {static_cast<float>(wrap_cell(low.x, wind_cells_x)), static_cast<float>(wrap_cell(low.y, wind_cells_y)),
            static_cast<float>(wrap_cell(low.z, wind_cells_z)), 0.0f};
}

} // namespace openrts::renderer::detail
#endif
