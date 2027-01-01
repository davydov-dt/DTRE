// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/weather_particles.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/scene_effects.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <glm/vector_relational.hpp>
#include "rts_light_shapes.hpp"
#include "shader_code.hpp"
#include "shader_loops.hpp"
#include "snow_air.hpp"

namespace openrts::renderer {

namespace {

// The trains' cars round the eye no snow falls inside (WeatherParticles::cars):
// the nearest so many.
constexpr std::size_t max_cars = 8;

struct Uniform {
    glm::mat4 view_projection;
    glm::mat4 view;
    float eye[4];      // xyz the eye, w the time
    float flow[4];     // xyz the wind (m/s, world), w 1: snow
    float eye_vel[4];  // xyz the camera's velocity, w the projection's y scale
    float light[4];    // rgb the light (display), a 1: the frame is linear
    float params[4];   // x the box's half width, y its half height, z the count, w the viewport's height
    glm::mat4 to_room;
    float room_lower[4]; // w 1: there is a room
    float room_upper[4];
    float origin[4];     // the origin's shift, within the box
    // Each lamp: apex and reach, axis and the tangent of its half angle, colour.
    float lamps[WeatherParticles::max_lamps][3][4];
    float lamp_count[4];
    // x 1: snow in the wind's eddies (the flakes kept); y 1: the drifting
    // snow drawn, z its first particle, w its strength.
    float mode[4];
    // The ground round the eye (WeatherParticles::ground): x, y its first
    // point (scene x, z), z its step, w 1: there is one; its heights.
    float ground[4];
    float ground_heights[WeatherParticles::ground_side * WeatherParticles::ground_side];
    // The cars none fall inside: x how many; each from the scene into the
    // car's own space and its box there.
    float car_count[4];
    struct Car {
        glm::mat4 to_local;
        float low[4];
        float high[4];
    } cars[max_cars];
    // The lit look (weather_particles_lit.wgsl): x 1 on, y 1 the lamps'
    // physical fall-off, z the night's sky light factor, w how mild the
    // weather is for big flakes; the lamps as the surfaces' shaders take them.
    float lit[4];
    float lying[4]; // x the snow lying (0..1), y its reflectance
    detail::GpuLight lights[WeatherParticles::max_lamps];
    float baked[4]; // the flakes' light texture (light()): x its width, y its rows, z 1 drawn from it
};
static_assert(sizeof(Uniform) % 16 == 0);

// How mild the weather is for big wet flakes (0..1): a calm (under some
// 2 m/s, none from 5) and a light snow (none from a heavy one, 1.8).
float mild_weather(const WeatherParticles& weather) {
    const float wind = glm::length(glm::vec2{weather.wind.x, weather.wind.z});
    return std::clamp(1.8f - weather.amount, 0.0f, 1.0f) * std::clamp((5.0f - wind) / 3.0f, 0.0f, 1.0f);
}

// weather_flow.wgsl's Flow.
struct FlowUniform {
    float eye[4];
    float wind[4];
    float box[4];
    float shift[4];
    float large[4];
    float small[4];
    float gusts[4];
    float origin[4];
    float volume[4];      // the air round the eye: its lowest corner (scene), w a cell (0: none)
    float volume_lmod[4]; // its lowest cell modulo the cells
    float cover[4];       // the shelters: centre (scene x, z), half the side, texels (0: none)
    float ground[4];      // x the shelters' heights to the scene's; y the drifting snow's strength, z its count, w its first
    float powder[4];      // the snow thrown up: the ring's first new, how many new, emitters, the ring's size
    float seed[4];        // x this step's number
};

// weather_flow.wgsl's Emitter.
struct EmitterGpu {
    float place[4];    // xyz, w its new grains' running total
    float velocity[4]; // xyz, w its strength
    float across[4];   // xyz, w 1 a plough
};
static_assert(sizeof(EmitterGpu) == 48);

// The snow thrown up: grains in a ring (48 bytes each), the emitters a step.
constexpr std::uint32_t powder_pool = 65536;
// The quads' index buffer: as many quads, drawn again from each next
// first vertex for more (draw_quads).
constexpr std::uint32_t quad_chunk = 65536;
// The falling flakes' light lit once each (light()): its texture's width,
// a texel a flake.
constexpr std::uint32_t baked_width = 2048;
constexpr std::uint32_t powder_grain_bytes = 48;
constexpr std::uint32_t most_emitters = 64;
// weather_particles.wgsl's powder_base: its vertices from there.
constexpr std::uint32_t powder_base = 0x08000000u;
// The drifting snow: so many grains a square metre of the box, at most so many.
constexpr float drift_density = 5.0f;
constexpr std::uint32_t drift_room_size = 65536;

WGPUStringView name(const char* text) {
    return {text, std::strlen(text)};
}

// The eddies' noise texture: its side, texels (1 m each for the large ones).
constexpr std::uint32_t eddy_size = 32;
// The noise's eddies kept at 1/2.5 in 8 bits (weather_flow.wgsl's eddy_scale).
constexpr float eddy_scale = 2.5f;
// Where the noise repeats, m: the gusts' 64 m (the large eddies 32, the
// small 8): offsets and the origin kept within it.
constexpr double eddy_repeat = 64.0;

// The box round the eye, half its width and height (m): snow's or rain's.
glm::vec2 box_half(const bool snow) {
    const float wide = std::clamp(precipitation_reach(), 18.0f, 60.0f) / 18.0f;
    return {(snow ? 18.0f : 22.0f) * wide, (snow ? 10.0f : 14.0f) * std::sqrt(wide)};
}

// A gradient noise repeating every `period` lattice cells (Perlin's: a
// random unit gradient at each corner, a quintic blend between).
struct PeriodicNoise {
    std::uint32_t period = 4;
    std::uint32_t seed = 1;

    [[nodiscard]] glm::vec3 gradient(const std::int64_t x, const std::int64_t y, const std::int64_t z) const {
        const auto wrap = [&](const std::int64_t v) {
            const auto p = static_cast<std::int64_t>(period);
            return static_cast<std::uint32_t>(((v % p) + p) % p);
        };
        std::uint32_t h = wrap(x) * 73856093u ^ wrap(y) * 19349663u ^ wrap(z) * 83492791u ^ seed * 2654435761u;
        glm::vec3 g;
        for (int k = 0; k < 3; ++k) {
            h = (h ^ (h >> 16)) * 2246822519u;
            h = (h ^ (h >> 13)) * 3266489917u;
            h ^= h >> 16;
            g[k] = static_cast<float>(h & 0xFFFFFFu) / 8388608.0f - 1.0f;
        }
        const float l = glm::length(g);
        return l > 1e-6f ? g / l : glm::vec3{1.0f, 0.0f, 0.0f};
    }

    [[nodiscard]] float at(const glm::vec3& p) const {
        const glm::vec3 base = glm::floor(p);
        const glm::vec3 f = p - base;
        const glm::vec3 s = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
        float corners[8];
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 o{static_cast<float>(c & 1), static_cast<float>((c >> 1) & 1), static_cast<float>((c >> 2) & 1)};
            const auto g = gradient(static_cast<std::int64_t>(base.x + o.x), static_cast<std::int64_t>(base.y + o.y),
                                    static_cast<std::int64_t>(base.z + o.z));
            corners[c] = glm::dot(g, f - o);
        }
        const auto mix = [](const float a, const float b, const float t) { return a + (b - a) * t; };
        const float x00 = mix(corners[0], corners[1], s.x), x10 = mix(corners[2], corners[3], s.x);
        const float x01 = mix(corners[4], corners[5], s.x), x11 = mix(corners[6], corners[7], s.x);
        return mix(mix(x00, x10, s.y), mix(x01, x11, s.y), s.z);
    }
};

} // namespace

std::vector<glm::vec4> eddy_noise(const std::uint32_t size) {
    std::vector<glm::vec4> out;
    if (size < 4) return out;
    const std::size_t n = static_cast<std::size_t>(size) * size * size;
    // The air's potential: three noises, 4 cells a repeat (eddies some 8
    // texels across); the gusts' one coarser, 2 cells.
    constexpr std::uint32_t cells = 4;
    const PeriodicNoise psi[3] = {{cells, 11u}, {cells, 23u}, {cells, 37u}};
    const PeriodicNoise gusts{2u, 51u};
    const auto index = [&](const std::uint32_t x, const std::uint32_t y, const std::uint32_t z) {
        return (static_cast<std::size_t>(z) * size + y) * size + x;
    };
    std::vector<glm::vec3> potential(n);
    for (std::uint32_t z = 0; z < size; ++z)
        for (std::uint32_t y = 0; y < size; ++y)
            for (std::uint32_t x = 0; x < size; ++x) {
                const glm::vec3 q = (glm::vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} + 0.5f)
                    * (static_cast<float>(cells) / static_cast<float>(size));
                potential[index(x, y, z)] = {psi[0].at(q), psi[1].at(q), psi[2].at(q)};
            }
    // Its curl by central differences on the repeating grid: no divergence
    // (the same differences taken again cancel).
    out.resize(n);
    double square = 0.0;
    float gust_most = 1e-6f;
    for (std::uint32_t z = 0; z < size; ++z)
        for (std::uint32_t y = 0; y < size; ++y)
            for (std::uint32_t x = 0; x < size; ++x) {
                const auto at = [&](const std::uint32_t i, const std::uint32_t j, const std::uint32_t k) {
                    return potential[index(i % size, j % size, k % size)];
                };
                const glm::vec3 dx = (at(x + 1, y, z) - at(x + size - 1, y, z)) * 0.5f;
                const glm::vec3 dy = (at(x, y + 1, z) - at(x, y + size - 1, z)) * 0.5f;
                const glm::vec3 dz = (at(x, y, z + 1) - at(x, y, z + size - 1)) * 0.5f;
                const glm::vec3 curl{dy.z - dz.y, dz.x - dx.z, dx.y - dy.x};
                square += glm::dot(curl, curl);
                const glm::vec3 q = (glm::vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} + 0.5f)
                    * (2.0f / static_cast<float>(size));
                const float g = gusts.at(q);
                gust_most = (std::max)(gust_most, std::abs(g));
                out[index(x, y, z)] = {curl, g};
            }
    const float rms = static_cast<float>(std::sqrt(square / static_cast<double>(n)));
    for (auto& v : out) {
        if (rms > 1e-9f) v = {glm::vec3{v} / rms, v.w};
        v.w /= gust_most;
    }
    return out;
}

namespace {

std::int8_t snorm8(const float v) {
    return static_cast<std::int8_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 127.0f));
}

} // namespace

struct WeatherParticleRenderer::Impl {
    WGPUDevice device = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPUBuffer uniform = nullptr;
    WGPUBindGroup group = nullptr;
    WGPURenderPipeline pipeline = nullptr;
    WGPURenderPipeline mask_pipeline = nullptr; // render_mask: R8, one sample
    WGPURenderPipeline single_pipeline = nullptr; // render(..., single_sample): over an upscaler's output
    // The lit look's (render()'s `effects`: SceneEffects' group as group 1):
    // the frame's, over an upscaler's output, the mask.
    WGPUBindGroupLayout effects_layout = nullptr;
    WGPURenderPipeline lit_pipeline = nullptr;
    WGPURenderPipeline lit_single_pipeline = nullptr;
    WGPURenderPipeline lit_mask_pipeline = nullptr;
    bool lit_drawn = false; // render() drew the lit look this frame (render_mask the same)
    // The falling flakes lit once each before the scene (light()): a point a
    // flake into a texel of `baked` (rgba16float, baked_width wide), then
    // drawn with it (vs_baked): their light taken once, not at each vertex.
    WGPUBindGroupLayout baked_layout = nullptr;
    WGPURenderPipeline light_pipeline = nullptr;
    WGPURenderPipeline baked_pipeline = nullptr;
    WGPURenderPipeline baked_single_pipeline = nullptr;
    WGPUTexture baked = nullptr;
    WGPUTextureView baked_view = nullptr;
    WGPUBindGroup baked_group = nullptr;
    std::uint32_t baked_rows = 0;  // its rows
    std::uint32_t baked_count = 0; // the flakes light() lit this frame (render() draws them so)
    std::uint32_t drawn = 0;                    // render()'s particles this frame
    // Snow in the wind's eddies: the flakes kept (two vec4 each; a small
    // one bound while there are none), the noise, the pass moving them.
    WGPUBuffer flakes = nullptr;
    std::uint32_t capacity = 0; // flakes the buffer holds
    WGPUBuffer no_flakes = nullptr;
    WGPUBuffer flow_uniform = nullptr;
    WGPUBindGroupLayout flow_layout = nullptr;
    WGPUComputePipeline flow_pipeline = nullptr;
    WGPUBindGroup flow_group = nullptr;
    WGPUTexture noise = nullptr;
    WGPUTextureView noise_view = nullptr;
    WGPUSampler noise_sampler = nullptr;
    bool flowing = false; // update() moved them: render() draws them
    bool has_last = false;
    float last_time = 0.0f;
    glm::dvec3 last_origin{0.0};
    // Where the eddies have been carried (m, within eddy_repeat).
    glm::dvec3 large_carried{0.0}, small_carried{0.0}, gusts_carried{0.0};

    // The air round the eye (made when first wanted) and what it moves
    // besides the flakes: the drifting snow (in the flakes' buffer after
    // them, from flake_room) and the snow thrown up (its ring of grains,
    // its emitters a step).
    std::unique_ptr<detail::SnowAir> air;
    WGPUComputePipeline drift_pipeline = nullptr;
    WGPUComputePipeline powder_pipeline = nullptr;
    WGPUBuffer grains = nullptr;
    WGPUBuffer emitters = nullptr;
    WGPUBuffer no_grains = nullptr;
    WGPUBuffer no_emitters = nullptr; // its own: the grains' is written in the same pass
    WGPUBuffer no_cover = nullptr;
    WGPUTexture no_air = nullptr;
    WGPUTextureView no_air_view = nullptr;
    std::uint32_t flake_room = 0; // the flakes' part of the buffer
    std::uint32_t drift_room = 0; // the drifting snow's, after it
    std::uint32_t drift_drawn = 0;
    float drift_shown = 0.0f;     // its strength as update() moved it
    bool powder_on = false;
    float powder_until = -1.0f;   // the weather's clock: a grain may live till then
    std::uint32_t ring = 0;       // the ring's next grain
    std::uint32_t steps = 0;
    SnowDustAccount account;
    // render()'s draws this frame (vertices, the first), for render_mask.
    struct Draw {
        std::uint32_t count, first;
    };
    std::vector<Draw> draws;
    // Each quad's corners 0 1 2, 0 2 5 (quad(): 3 is 0, 4 is 2): 4 vertices
    // a flake, not 6, the index of each its vertex_index as drawn unindexed.
    WGPUBuffer quads = nullptr;

    // The drawing's bindings: the uniform, the flakes (or none), the grains
    // (or none); the flakes' pass's.
    void bind() {
        if (group) wgpuBindGroupRelease(group);
        group = nullptr;
        const std::uint64_t flake_bytes = flakes ? static_cast<std::uint64_t>(capacity) * 32u : 32u;
        const std::uint64_t grain_bytes = grains ? static_cast<std::uint64_t>(powder_pool) * powder_grain_bytes : powder_grain_bytes;
        std::array<WGPUBindGroupEntry, 3> bound{};
        bound[0].binding = 0;
        bound[0].buffer = uniform;
        bound[0].size = sizeof(Uniform);
        bound[1].binding = 1;
        bound[1].buffer = flakes ? flakes : no_flakes;
        bound[1].size = flake_bytes;
        bound[2].binding = 2;
        bound[2].buffer = grains ? grains : no_grains;
        bound[2].size = grain_bytes;
        const WGPUBindGroupDescriptor descriptor{.layout = layout, .entryCount = bound.size(), .entries = bound.data()};
        group = wgpuDeviceCreateBindGroup(device, &descriptor);
        if (flow_group) wgpuBindGroupRelease(flow_group);
        flow_group = nullptr;
        if (!flow_layout || !noise_view || !noise_sampler || !no_air_view || !no_cover || !no_emitters) return;
        std::array<WGPUBindGroupEntry, 8> flow{};
        flow[0].binding = 0;
        flow[0].buffer = flow_uniform;
        flow[0].size = sizeof(FlowUniform);
        flow[1].binding = 1;
        flow[1].buffer = flakes ? flakes : no_flakes;
        flow[1].size = flake_bytes;
        flow[2].binding = 2;
        flow[2].textureView = noise_view;
        flow[3].binding = 3;
        flow[3].sampler = noise_sampler;
        flow[4].binding = 4;
        flow[4].textureView = air ? air->air() : no_air_view;
        flow[5].binding = 5;
        flow[5].buffer = air ? air->cover_heights() : no_cover;
        flow[5].size = air ? detail::SnowAir::cover_bytes() : 16u;
        flow[6].binding = 6;
        flow[6].buffer = grains ? grains : no_grains;
        flow[6].size = grain_bytes;
        flow[7].binding = 7;
        flow[7].buffer = emitters ? emitters : no_emitters;
        flow[7].size = emitters ? static_cast<std::uint64_t>(most_emitters) * sizeof(EmitterGpu) : powder_grain_bytes;
        const WGPUBindGroupDescriptor flow_descriptor{.layout = flow_layout, .entryCount = flow.size(), .entries = flow.data()};
        flow_group = wgpuDeviceCreateBindGroup(device, &flow_descriptor);
    }

    // The air round the eye, its grains and emitters: made the first time
    // they are wanted.
    bool ensure_air() {
        if (air) return air->ready() && grains && emitters;
        if (!noise_view || !noise_sampler) return false;
        air = std::make_unique<detail::SnowAir>(device, noise_view, noise_sampler);
        const WGPUBufferDescriptor ring_descriptor{.label = name("snow-dust"), .usage = WGPUBufferUsage_Storage,
                                                   .size = static_cast<std::uint64_t>(powder_pool) * powder_grain_bytes};
        grains = wgpuDeviceCreateBuffer(device, &ring_descriptor);
        const WGPUBufferDescriptor emitter_descriptor{.label = name("snow-dust-emitters"),
                                                      .usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                                      .size = static_cast<std::uint64_t>(most_emitters) * sizeof(EmitterGpu)};
        emitters = wgpuDeviceCreateBuffer(device, &emitter_descriptor);
        bind();
        return air->ready() && grains && emitters;
    }

    ~Impl() {
        air.reset();
        if (flow_group) wgpuBindGroupRelease(flow_group);
        if (flow_pipeline) wgpuComputePipelineRelease(flow_pipeline);
        if (drift_pipeline) wgpuComputePipelineRelease(drift_pipeline);
        if (powder_pipeline) wgpuComputePipelineRelease(powder_pipeline);
        for (auto b : {grains, emitters, no_grains, no_emitters, no_cover})
            if (b) wgpuBufferRelease(b);
        if (no_air_view) wgpuTextureViewRelease(no_air_view);
        if (no_air) wgpuTextureRelease(no_air);
        if (flow_layout) wgpuBindGroupLayoutRelease(flow_layout);
        if (flow_uniform) wgpuBufferRelease(flow_uniform);
        if (flakes) wgpuBufferRelease(flakes);
        if (no_flakes) wgpuBufferRelease(no_flakes);
        if (noise_sampler) wgpuSamplerRelease(noise_sampler);
        if (noise_view) wgpuTextureViewRelease(noise_view);
        if (noise) wgpuTextureRelease(noise);
        if (mask_pipeline) wgpuRenderPipelineRelease(mask_pipeline);
        if (single_pipeline) wgpuRenderPipelineRelease(single_pipeline);
        for (auto p : {lit_pipeline, lit_single_pipeline, lit_mask_pipeline, light_pipeline, baked_pipeline, baked_single_pipeline})
            if (p) wgpuRenderPipelineRelease(p);
        release_baked();
        if (baked_layout) wgpuBindGroupLayoutRelease(baked_layout);
        if (effects_layout) wgpuBindGroupLayoutRelease(effects_layout);
        if (pipeline) wgpuRenderPipelineRelease(pipeline);
        if (group) wgpuBindGroupRelease(group);
        if (uniform) wgpuBufferRelease(uniform);
        if (quads) wgpuBufferRelease(quads);
        if (layout) wgpuBindGroupLayoutRelease(layout);
    }

    void release_baked() {
        if (baked_group) wgpuBindGroupRelease(baked_group);
        if (baked_view) wgpuTextureViewRelease(baked_view);
        if (baked) wgpuTextureRelease(baked);
        baked_group = nullptr;
        baked_view = nullptr;
        baked = nullptr;
        baked_rows = 0;
    }
};

namespace {

// One of render()'s draws `d` as indexed `quads` (Impl's), quad_chunk at a
// time.
template <class Draw>
void draw_quads(const WGPURenderPassEncoder pass, const WGPUBuffer quads, const Draw& d) {
    wgpuRenderPassEncoderSetIndexBuffer(pass, quads, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
    for (std::uint32_t done = 0; done < d.count; done += quad_chunk * 6u) {
        const std::uint32_t count = (std::min)(d.count - done, quad_chunk * 6u);
        wgpuRenderPassEncoderDrawIndexed(pass, count, 1, 0, static_cast<std::int32_t>(d.first + done), 0);
    }
}

} // namespace

std::uint32_t WeatherParticleRenderer::count(const float amount, const bool snow) noexcept {
    // A blizzard (snow past 2) thickens fast: 3 is 300 000 flakes.
    const float a = std::clamp(amount, 0.0f, snow ? 3.0f : 2.0f);
    float n = (snow ? 40000.0f : 60000.0f) * a * (snow && a > 2.0f ? 1.0f + 1.5f * (a - 2.0f) : 1.0f);
    // The box grows with the reach: as many more as its volume (the
    // density kept), at most 1.2 million.
    const float wide = std::clamp(precipitation_reach(), 18.0f, 60.0f) / 18.0f;
    n *= wide * wide * std::sqrt(wide);
    return static_cast<std::uint32_t>((std::min)(n, 1200000.0f));
}

WeatherParticleRenderer::WeatherParticleRenderer(const WGPUDevice device, const WGPUTextureFormat target_format)
    : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    std::array<WGPUBindGroupLayoutEntry, 3> entries{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[0].buffer.minBindingSize = sizeof(Uniform);
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Vertex;
    entries[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[1].buffer.minBindingSize = 32;
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Vertex;
    entries[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[2].buffer.minBindingSize = powder_grain_bytes;
    const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
    impl.layout = wgpuDeviceCreateBindGroupLayout(device, &layout_descriptor);
    const WGPUBufferDescriptor buffer{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(Uniform)};
    impl.uniform = wgpuDeviceCreateBuffer(device, &buffer);
    const WGPUBufferDescriptor none{.usage = WGPUBufferUsage_Storage, .size = 32};
    impl.no_flakes = wgpuDeviceCreateBuffer(device, &none);
    const WGPUBufferDescriptor no_grains{.usage = WGPUBufferUsage_Storage, .size = powder_grain_bytes};
    impl.no_grains = wgpuDeviceCreateBuffer(device, &no_grains);
    impl.no_emitters = wgpuDeviceCreateBuffer(device, &no_grains);
    const WGPUBufferDescriptor no_cover{.usage = WGPUBufferUsage_Storage, .size = 16};
    impl.no_cover = wgpuDeviceCreateBuffer(device, &no_cover);
    {
        std::vector<std::uint32_t> indices(std::size_t{quad_chunk} * 6u);
        constexpr std::array<std::uint32_t, 6> corners{0u, 1u, 2u, 0u, 2u, 5u};
        for (std::uint32_t q = 0; q < quad_chunk; ++q)
            for (std::uint32_t k = 0; k < 6u; ++k) indices[std::size_t{q} * 6u + k] = q * 6u + corners[k];
        const WGPUBufferDescriptor quads{.label = name("weather-quads"),
                                         .usage = WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst,
                                         .size = indices.size() * sizeof(std::uint32_t)};
        impl.quads = wgpuDeviceCreateBuffer(device, &quads);
        const auto queue = wgpuDeviceGetQueue(device);
        if (impl.quads && queue) wgpuQueueWriteBuffer(queue, impl.quads, 0, indices.data(), quads.size);
        if (queue) wgpuQueueRelease(queue);
    }
    {
        // The air's stand-in while there is none (never read then).
        const WGPUTextureDescriptor texture{
            .label = name("no-wind-volume"),
            .usage = WGPUTextureUsage_TextureBinding,
            .dimension = WGPUTextureDimension_3D,
            .size = {.width = 1, .height = 1, .depthOrArrayLayers = 1},
            .format = WGPUTextureFormat_RGBA16Float,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        impl.no_air = wgpuDeviceCreateTexture(device, &texture);
        if (impl.no_air) impl.no_air_view = wgpuTextureCreateView(impl.no_air, nullptr);
    }
    impl.bind();

    // Snow in the wind's eddies: its pass, its noise.
    {
        const WGPUBufferDescriptor flow_buffer{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(FlowUniform)};
        impl.flow_uniform = wgpuDeviceCreateBuffer(device, &flow_buffer);
        std::array<WGPUBindGroupLayoutEntry, 8> flow{};
        flow[0].binding = 0;
        flow[0].visibility = WGPUShaderStage_Compute;
        flow[0].buffer.type = WGPUBufferBindingType_Uniform;
        flow[0].buffer.minBindingSize = sizeof(FlowUniform);
        flow[1].binding = 1;
        flow[1].visibility = WGPUShaderStage_Compute;
        flow[1].buffer.type = WGPUBufferBindingType_Storage;
        flow[1].buffer.minBindingSize = 32;
        flow[2].binding = 2;
        flow[2].visibility = WGPUShaderStage_Compute;
        flow[2].texture.sampleType = WGPUTextureSampleType_Float;
        flow[2].texture.viewDimension = WGPUTextureViewDimension_3D;
        flow[3].binding = 3;
        flow[3].visibility = WGPUShaderStage_Compute;
        flow[3].sampler.type = WGPUSamplerBindingType_Filtering;
        flow[4].binding = 4;
        flow[4].visibility = WGPUShaderStage_Compute;
        flow[4].texture.sampleType = WGPUTextureSampleType_Float;
        flow[4].texture.viewDimension = WGPUTextureViewDimension_3D;
        flow[5].binding = 5;
        flow[5].visibility = WGPUShaderStage_Compute;
        flow[5].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        flow[5].buffer.minBindingSize = 4;
        flow[6].binding = 6;
        flow[6].visibility = WGPUShaderStage_Compute;
        flow[6].buffer.type = WGPUBufferBindingType_Storage;
        flow[6].buffer.minBindingSize = powder_grain_bytes;
        flow[7].binding = 7;
        flow[7].visibility = WGPUShaderStage_Compute;
        flow[7].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        flow[7].buffer.minBindingSize = sizeof(EmitterGpu);
        const WGPUBindGroupLayoutDescriptor flow_layout{.entryCount = flow.size(), .entries = flow.data()};
        impl.flow_layout = wgpuDeviceCreateBindGroupLayout(device, &flow_layout);
        const WGPUShaderSourceWGSL flow_source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = name(detail::shader_code("world/weather_flow"))};
        const WGPUShaderModuleDescriptor flow_module_descriptor{.nextInChain = &flow_source.chain};
        const auto flow_module = detail::create_own_shader_module(device, &flow_module_descriptor);
        const WGPUPipelineLayoutDescriptor flow_pipeline_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.flow_layout};
        const auto flow_pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &flow_pipeline_layout_descriptor);
        const auto flow_pipeline = [&](const char* entry) {
            const WGPUComputePipelineDescriptor d{.layout = flow_pipeline_layout, .compute = {.module = flow_module, .entryPoint = name(entry)}};
            return wgpuDeviceCreateComputePipeline(device, &d);
        };
        impl.flow_pipeline = flow_pipeline("cs_main");
        impl.drift_pipeline = flow_pipeline("cs_drift");
        impl.powder_pipeline = flow_pipeline("cs_powder");
        wgpuPipelineLayoutRelease(flow_pipeline_layout);
        wgpuShaderModuleRelease(flow_module);

        const WGPUTextureDescriptor texture{
            .label = name("snow-eddies"),
            .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst,
            .dimension = WGPUTextureDimension_3D,
            .size = {.width = eddy_size, .height = eddy_size, .depthOrArrayLayers = eddy_size},
            .format = WGPUTextureFormat_RGBA8Snorm,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        impl.noise = wgpuDeviceCreateTexture(device, &texture);
        if (impl.noise) {
            const auto field = eddy_noise(eddy_size);
            std::vector<std::int8_t> bytes(field.size() * 4);
            for (std::size_t i = 0; i < field.size(); ++i) {
                for (int k = 0; k < 3; ++k) bytes[i * 4 + static_cast<std::size_t>(k)] = snorm8(field[i][k] / eddy_scale);
                bytes[i * 4 + 3] = snorm8(field[i].w);
            }
            const auto queue = wgpuDeviceGetQueue(device);
            const WGPUTexelCopyTextureInfo target{.texture = impl.noise, .mipLevel = 0, .origin = {}, .aspect = WGPUTextureAspect_All};
            const WGPUTexelCopyBufferLayout layout{.offset = 0, .bytesPerRow = eddy_size * 4u, .rowsPerImage = eddy_size};
            const WGPUExtent3D extent{.width = eddy_size, .height = eddy_size, .depthOrArrayLayers = eddy_size};
            wgpuQueueWriteTexture(queue, &target, bytes.data(), bytes.size(), &layout, &extent);
            wgpuQueueRelease(queue);
            impl.noise_view = wgpuTextureCreateView(impl.noise, nullptr);
        }
        const WGPUSamplerDescriptor sampler{
            .addressModeU = WGPUAddressMode_Repeat,
            .addressModeV = WGPUAddressMode_Repeat,
            .addressModeW = WGPUAddressMode_Repeat,
            .magFilter = WGPUFilterMode_Linear,
            .minFilter = WGPUFilterMode_Linear,
            .mipmapFilter = WGPUMipmapFilterMode_Nearest,
            .lodMaxClamp = 1.0f,
            .maxAnisotropy = 1,
        };
        impl.noise_sampler = wgpuDeviceCreateSampler(device, &sampler);
        impl.bind();
    }

    // The lamps' Light (common/light_shapes) in the uniform; the lit look's
    // module with the effects' struct and its own light after it.
    const std::string code = std::string(detail::shader_code("common/light_shapes")) + detail::shader_code("world/weather_particles");
    const std::string lit_code = std::string(detail::shader_code("common/light_shapes")) + detail::shader_code("common/effects_struct") + detail::shader_code("common/mist")
                                 + detail::shader_code("world/weather_particles") + detail::shader_code("world/weather_particles_lit");
    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {code.data(), code.size()}};
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
    const auto module = detail::create_own_shader_module(device, &shader_descriptor);
    const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.layout};
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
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
    const WGPUBlendState over{
        .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
        .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_Zero, .dstFactor = WGPUBlendFactor_One},
    };
    const WGPUColorTargetState target{.format = target_format, .blend = &over, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState fragment{.module = module, .entryPoint = name("fs_main"), .targetCount = 1, .targets = &target};
    const WGPURenderPipelineDescriptor descriptor{
        .layout = pipeline_layout,
        .vertex = {.module = module, .entryPoint = name("vs_main")},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .depthStencil = &depth,
        .multisample = scene_multisample(),
        .fragment = &fragment,
    };
    impl.pipeline = wgpuDeviceCreateRenderPipeline(device, &descriptor);
    // The mask: the most a pixel's drops cover, over the camera's depth
    // pre-pass (one sample).
    const WGPUBlendState most{
        .color = {.operation = WGPUBlendOperation_Max, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_One},
        .alpha = {.operation = WGPUBlendOperation_Max, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_One},
    };
    const WGPUColorTargetState mask_target{.format = WGPUTextureFormat_R8Unorm, .blend = &most, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState mask_fragment{.module = module, .entryPoint = name("fs_mask"), .targetCount = 1, .targets = &mask_target};
    WGPURenderPipelineDescriptor mask_descriptor = descriptor;
    mask_descriptor.multisample = {.count = 1, .mask = ~0u};
    mask_descriptor.fragment = &mask_fragment;
    impl.mask_pipeline = wgpuDeviceCreateRenderPipeline(device, &mask_descriptor);
    // Over DLAA's output (one sample) against the camera's depth pre-pass.
    WGPURenderPipelineDescriptor single_descriptor = descriptor;
    single_descriptor.multisample = {.count = 1, .mask = ~0u};
    impl.single_pipeline = wgpuDeviceCreateRenderPipeline(device, &single_descriptor);

    // The lit look: SceneEffects' group as group 1 (as the light shafts
    // take it); its mask reads none of it. The experimental path's alone:
    // on OpenGL, which has none, its shaders did not translate either
    // ("`First` sampling is unsupported", six errors a start).
    if (experimental_path_possible()) impl.effects_layout = create_scene_effects_layout(device);
    if (impl.effects_layout) {
        const WGPUShaderSourceWGSL lit_source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {lit_code.data(), lit_code.size()}};
        const WGPUShaderModuleDescriptor lit_descriptor{.nextInChain = &lit_source.chain};
        const auto lit_module = detail::create_own_shader_module(device, &lit_descriptor);
        const WGPUBindGroupLayout lit_layouts[2] = {impl.layout, impl.effects_layout};
        const WGPUPipelineLayoutDescriptor lit_layout_descriptor{.bindGroupLayoutCount = 2, .bindGroupLayouts = lit_layouts};
        const auto lit_layout = wgpuDeviceCreatePipelineLayout(device, &lit_layout_descriptor);
        const WGPUFragmentState lit_fragment{.module = lit_module, .entryPoint = name("fs_lit"), .targetCount = 1, .targets = &target};
        WGPURenderPipelineDescriptor lit = descriptor;
        lit.layout = lit_layout;
        lit.vertex = {.module = lit_module, .entryPoint = name("vs_lit")};
        lit.fragment = &lit_fragment;
        impl.lit_pipeline = wgpuDeviceCreateRenderPipeline(device, &lit);
        WGPURenderPipelineDescriptor lit_single = lit;
        lit_single.multisample = {.count = 1, .mask = ~0u};
        impl.lit_single_pipeline = wgpuDeviceCreateRenderPipeline(device, &lit_single);
        const WGPUFragmentState lit_mask_fragment{.module = lit_module, .entryPoint = name("fs_mask_lit"), .targetCount = 1, .targets = &mask_target};
        WGPURenderPipelineDescriptor lit_mask = mask_descriptor;
        lit_mask.vertex = {.module = lit_module, .entryPoint = name("vs_lit_mask")};
        lit_mask.fragment = &lit_mask_fragment;
        impl.lit_mask_pipeline = wgpuDeviceCreateRenderPipeline(device, &lit_mask);
        // The falling flakes lit once each (light()): a point a flake into its
        // texel, no depth, then drawn with their texels (group 2).
        WGPUBindGroupLayoutEntry baked_entry{};
        baked_entry.binding = 0;
        baked_entry.visibility = WGPUShaderStage_Vertex;
        baked_entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        baked_entry.texture.viewDimension = WGPUTextureViewDimension_2D;
        const WGPUBindGroupLayoutDescriptor baked_layout_descriptor{.entryCount = 1, .entries = &baked_entry};
        impl.baked_layout = wgpuDeviceCreateBindGroupLayout(device, &baked_layout_descriptor);
        if (impl.baked_layout) {
            const WGPUColorTargetState light_target{.format = WGPUTextureFormat_RGBA16Float, .writeMask = WGPUColorWriteMask_All};
            const WGPUFragmentState light_fragment{.module = lit_module, .entryPoint = name("fs_light"), .targetCount = 1, .targets = &light_target};
            const WGPURenderPipelineDescriptor light{
                .layout = lit_layout,
                .vertex = {.module = lit_module, .entryPoint = name("vs_light")},
                .primitive = {.topology = WGPUPrimitiveTopology_PointList},
                .multisample = {.count = 1, .mask = ~0u},
                .fragment = &light_fragment,
            };
            impl.light_pipeline = wgpuDeviceCreateRenderPipeline(device, &light);
            const WGPUBindGroupLayout baked_layouts[3] = {impl.layout, impl.effects_layout, impl.baked_layout};
            const WGPUPipelineLayoutDescriptor baked_layout_descriptor3{.bindGroupLayoutCount = 3, .bindGroupLayouts = baked_layouts};
            const auto baked_pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &baked_layout_descriptor3);
            const WGPUFragmentState baked_fragment{.module = lit_module, .entryPoint = name("fs_baked"), .targetCount = 1, .targets = &target};
            WGPURenderPipelineDescriptor baked = lit;
            baked.layout = baked_pipeline_layout;
            baked.vertex = {.module = lit_module, .entryPoint = name("vs_baked")};
            baked.fragment = &baked_fragment;
            impl.baked_pipeline = wgpuDeviceCreateRenderPipeline(device, &baked);
            baked.multisample = {.count = 1, .mask = ~0u};
            impl.baked_single_pipeline = wgpuDeviceCreateRenderPipeline(device, &baked);
            wgpuPipelineLayoutRelease(baked_pipeline_layout);
        }
        wgpuPipelineLayoutRelease(lit_layout);
        wgpuShaderModuleRelease(lit_module);
    }
    wgpuPipelineLayoutRelease(pipeline_layout);
    wgpuShaderModuleRelease(module);
}

WeatherParticleRenderer::~WeatherParticleRenderer() = default;

void update_weather_ground(WeatherParticles& weather, const std::function<std::optional<float>(float x, float z)>& height) {
    auto& g = weather.ground;
    if (!height) {
        g.valid = false;
        return;
    }
    // Over the box of the drops drawn (rain's is wider), a step past its edge
    // each way: whole steps of the scene, so the grid stays still under the
    // flakes as the eye moves.
    constexpr int side = WeatherParticles::ground_side;
    const auto half = box_half(weather.snow || WeatherParticleRenderer::count(weather.amount, weather.snow) == 0);
    const float step = 2.0f * half.x / static_cast<float>(side - 3);
    const glm::ivec2 first{static_cast<int>(std::floor((weather.eye.x - half.x) / step)) - 1,
                           static_cast<int>(std::floor((weather.eye.z - half.x) / step)) - 1};
    const bool same = g.valid && g.step == step && g.shift == weather.origin_shift;
    if (same && g.first == first) return;
    std::array<float, side * side> heights{};
    for (int r = 0; r < side; ++r) {
        for (int c = 0; c < side; ++c) {
            // Kept from the last grid where it reaches.
            const int r0 = r + first.y - g.first.y, c0 = c + first.x - g.first.x;
            if (same && r0 >= 0 && r0 < side && c0 >= 0 && c0 < side) {
                heights[r * side + c] = g.heights[r0 * side + c0];
                continue;
            }
            const auto h = height(static_cast<float>(first.x + c) * step, static_cast<float>(first.y + r) * step);
            heights[r * side + c] = h ? *h : -1e30f;
        }
    }
    g.heights = heights;
    g.first = first;
    g.step = step;
    g.shift = weather.origin_shift;
    g.valid = true;
}

bool WeatherParticleRenderer::ready() const noexcept {
    return impl_->pipeline && impl_->group && impl_->quads;
}

bool WeatherParticleRenderer::lit_ready() const noexcept {
    return impl_->lit_pipeline && impl_->lit_single_pipeline && impl_->lit_mask_pipeline && impl_->light_pipeline && impl_->baked_pipeline
           && impl_->baked_single_pipeline;
}

float WeatherParticleRenderer::drift_strength(const WeatherParticles& weather) noexcept {
    if (!weather.volume || (weather.amount > 0.0f && !weather.snow)) return 0.0f;
    const float wind = glm::length(glm::vec2{weather.wind.x, weather.wind.z});
    return std::clamp((wind - 4.0f) / 7.0f, 0.0f, 1.0f) * std::clamp(weather.snow_cover, 0.0f, 1.0f);
}

namespace {

// The drifting snow's grains in the snow's box at the reach.
std::uint32_t drift_count() {
    const auto half = box_half(true);
    const float area = 4.0f * half.x * half.x;
    return static_cast<std::uint32_t>((std::min)(area * drift_density, static_cast<float>(drift_room_size)));
}

} // namespace

bool WeatherParticleRenderer::cover_wanted(const WeatherParticles& weather) const {
    const auto& impl = *impl_;
    if (!air_wanted(weather)) return false;
    if (!impl.air) return true;
    const glm::dvec3 eye = glm::dvec3{weather.eye} + weather.origin_shift;
    return impl.air->cover_due(eye, precipitation_reach(), weather.time);
}

float WeatherParticleRenderer::cover_range(const WeatherParticles& weather) noexcept {
    return weather.volume ? detail::SnowAir::cover_range(precipitation_reach()) : 0.0f;
}

void WeatherParticleRenderer::draw_cover(const WGPUCommandEncoder encoder, const WeatherParticles& weather, const CoverDraw& draw) {
    auto& impl = *impl_;
    if (!air_wanted(weather) || !impl.ensure_air()) return;
    const glm::dvec3 eye = glm::dvec3{weather.eye} + weather.origin_shift;
    if (!impl.air->cover_due(eye, precipitation_reach(), weather.time)) return;
    impl.air->draw_cover(encoder, eye, weather.origin_shift, precipitation_reach(), weather.time, draw);
}

bool WeatherParticleRenderer::wind_drawn(const WeatherParticles& weather) const {
    if (!weather.volume) return false;
    return drift_strength(weather) > 0.0f || !weather.dust.empty() || weather.time < impl_->powder_until;
}

bool WeatherParticleRenderer::air_wanted(const WeatherParticles& weather) const {
    return weather.volume && ((weather.snow && weather.eddies && weather.amount > 0.0f) || wind_drawn(weather));
}

void WeatherParticleRenderer::update(const WGPUCommandEncoder encoder, const WeatherParticles& weather) {
    auto& impl = *impl_;
    impl.flowing = false;
    impl.drift_drawn = 0;
    impl.powder_on = false;
    const bool kept = weather.snow && weather.eddies;
    const auto n = kept ? count(weather.amount, true) : 0u;
    const bool volume = air_wanted(weather) && impl.ensure_air();
    const float drift = volume ? drift_strength(weather) : 0.0f;
    const bool dust = volume && !weather.dust.empty();
    const bool powder = volume && (dust || weather.time < impl.powder_until);
    if ((n == 0 && drift <= 0.0f && !powder) || !impl.flow_pipeline || !impl.noise_view || !impl.noise_sampler) {
        impl.has_last = false;
        return;
    }
    if (n > impl.flake_room || (drift > 0.0f && impl.drift_room == 0)) {
        // Room for more (a blizzard, a wider reach, the drifting snow): all made again.
        const std::uint32_t flake_room = (std::max)(impl.flake_room, (n + 65535u) / 65536u * 65536u);
        const std::uint32_t drift_room = drift > 0.0f ? drift_room_size : impl.drift_room;
        const std::uint32_t capacity = flake_room + drift_room;
        const WGPUBufferDescriptor descriptor{.label = name("snow-flakes"), .usage = WGPUBufferUsage_Storage,
                                              .size = static_cast<std::uint64_t>(capacity) * 32u};
        const auto flakes = wgpuDeviceCreateBuffer(impl.device, &descriptor);
        if (!flakes) return;
        if (impl.flakes) wgpuBufferRelease(impl.flakes);
        impl.flakes = flakes;
        impl.capacity = capacity;
        impl.flake_room = flake_room;
        impl.drift_room = drift_room;
        impl.bind();
    }
    if (!impl.flow_group) return;
    // The step: the clock since the last (none the first time or after a pause).
    const float step = impl.has_last ? std::clamp(weather.time - impl.last_time, 0.0f, 0.1f) : 0.0f;
    const glm::dvec3 shift = impl.has_last ? weather.origin_shift - impl.last_origin : glm::dvec3{0.0};
    impl.last_time = weather.time;
    impl.last_origin = weather.origin_shift;
    impl.has_last = true;
    ++impl.steps;

    // The air: the wind, gusts of up to 45 % with it, eddies the stronger
    // the stronger it blows (still some in a calm), each carried by it and
    // drifting a little on its own so they change.
    const glm::dvec3 wind{weather.wind};
    const double speed = glm::length(wind);
    const auto carry = [&](glm::dvec3& carried, const glm::dvec3& own) {
        carried += (wind + own) * static_cast<double>(step);
        for (int k = 0; k < 3; ++k) carried[k] = std::fmod(carried[k], eddy_repeat);
    };
    carry(impl.large_carried, {0.13, 0.21, -0.17});
    carry(impl.small_carried, {-0.31, 0.11, 0.27});
    carry(impl.gusts_carried, {0.0, 0.0, 0.0});
    const double large_speed = 0.3 + 0.25 * speed;
    const double gusts = 0.45 * std::clamp(speed / 3.0, 0.0, 1.0);

    // The air round the eye, solved first.
    if (volume) {
        impl.air->solve(encoder, {.eye_world = glm::dvec3{weather.eye} + weather.origin_shift,
                                  .origin_shift = weather.origin_shift,
                                  .wind = weather.wind,
                                  .dt = step,
                                  .time = weather.time,
                                  .large = glm::vec4{glm::vec3{impl.large_carried}, static_cast<float>(large_speed)},
                                  .gusts = glm::vec4{glm::vec3{impl.gusts_carried}, static_cast<float>(gusts)},
                                  .cars = weather.cars});
    }

    // The snow thrown up this step: so many from each emitter, into the ring.
    std::uint32_t fresh = 0;
    std::uint32_t emitter_count = 0;
    const std::uint32_t first = impl.ring;
    if (powder) {
        const std::size_t used = (std::min)(weather.dust.size(), static_cast<std::size_t>(most_emitters));
        const std::vector<SnowDustEmitter> nearest(weather.dust.begin(), weather.dust.begin() + static_cast<std::ptrdiff_t>(used));
        const auto most = static_cast<std::uint32_t>(static_cast<float>(powder_pool) * step / snow_dust_life);
        const auto counts = impl.account.step(nearest, step, weather.dust_rate, most);
        std::array<EmitterGpu, most_emitters> gpu{};
        for (std::size_t i = 0; i < used; ++i) {
            const auto& e = nearest[i];
            fresh += counts[i];
            gpu[i] = {{e.position.x, e.position.y, e.position.z, static_cast<float>(fresh)},
                      {e.velocity.x, e.velocity.y, e.velocity.z, std::clamp(e.strength, 0.0f, 1.0f)},
                      {e.across.x, e.across.y, e.across.z, e.plough ? 1.0f : 0.0f}};
        }
        emitter_count = static_cast<std::uint32_t>(used);
        if (fresh > 0) {
            impl.ring = (impl.ring + fresh) % powder_pool;
            impl.powder_until = weather.time + snow_dust_life + 0.5f;
            const auto queue = wgpuDeviceGetQueue(impl.device);
            if (queue) {
                wgpuQueueWriteBuffer(queue, impl.emitters, 0, gpu.data(), used * sizeof(EmitterGpu));
                wgpuQueueRelease(queue);
            }
        }
    }

    const auto half = box_half(true);
    const std::uint32_t drifting = drift > 0.0f ? (std::min)(drift_count(), impl.drift_room) : 0u;
    FlowUniform u{};
    const auto put = [](float (&to)[4], const glm::dvec3& v, const double w) {
        to[0] = static_cast<float>(v.x);
        to[1] = static_cast<float>(v.y);
        to[2] = static_cast<float>(v.z);
        to[3] = static_cast<float>(w);
    };
    const auto put4 = [](float (&to)[4], const glm::vec4& v) {
        for (int k = 0; k < 4; ++k) to[k] = v[k];
    };
    put(u.eye, glm::dvec3{weather.eye}, step);
    put(u.wind, wind, weather.time);
    put(u.box, {half.x, half.y, half.x}, n);
    put(u.shift, shift, 0.0);
    put(u.large, impl.large_carried, large_speed);
    put(u.small, impl.small_carried, 0.15 + 0.1 * speed);
    put(u.gusts, impl.gusts_carried, gusts);
    put(u.origin, {std::fmod(weather.origin_shift.x, eddy_repeat), std::fmod(weather.origin_shift.y, eddy_repeat),
                   std::fmod(weather.origin_shift.z, eddy_repeat)}, 0.0);
    if (volume) {
        put4(u.volume, impl.air->volume_low(weather.origin_shift));
        put4(u.volume_lmod, impl.air->volume_lmod());
        put4(u.cover, impl.air->cover_place(weather.origin_shift));
        u.ground[0] = impl.air->cover_dy(weather.origin_shift);
    }
    u.ground[1] = drift;
    u.ground[2] = static_cast<float>(drifting);
    u.ground[3] = static_cast<float>(impl.flake_room);
    u.powder[0] = static_cast<float>(first);
    u.powder[1] = static_cast<float>(fresh);
    u.powder[2] = static_cast<float>(emitter_count);
    u.powder[3] = static_cast<float>(powder_pool);
    u.seed[0] = static_cast<float>(impl.steps & 0xFFFFFu);
    const auto queue = wgpuDeviceGetQueue(impl.device);
    if (!queue) return;
    wgpuQueueWriteBuffer(queue, impl.flow_uniform, 0, &u, sizeof(u));
    wgpuQueueRelease(queue);
    const auto timestamps = compute_pass_timestamps(GpuPass::snow_eddies);
    const WGPUComputePassDescriptor descriptor{.label = name("snow-eddies"), .timestampWrites = timestamps ? &*timestamps : nullptr};
    const auto pass = wgpuCommandEncoderBeginComputePass(encoder, &descriptor);
    wgpuComputePassEncoderSetBindGroup(pass, 0, impl.flow_group, 0, nullptr);
    if (n > 0) {
        wgpuComputePassEncoderSetPipeline(pass, impl.flow_pipeline);
        wgpuComputePassEncoderDispatchWorkgroups(pass, (n + 63u) / 64u, 1, 1);
    }
    if (drifting > 0 && impl.drift_pipeline) {
        wgpuComputePassEncoderSetPipeline(pass, impl.drift_pipeline);
        wgpuComputePassEncoderDispatchWorkgroups(pass, (drifting + 63u) / 64u, 1, 1);
    }
    if (powder && impl.powder_pipeline) {
        wgpuComputePassEncoderSetPipeline(pass, impl.powder_pipeline);
        wgpuComputePassEncoderDispatchWorkgroups(pass, powder_pool / 64u, 1, 1);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    impl.flowing = n > 0;
    impl.drift_drawn = drifting;
    impl.drift_shown = drift;
    impl.powder_on = powder && impl.powder_pipeline;
}

void WeatherParticleRenderer::render(const WGPURenderPassEncoder pass, const glm::mat4& projection, const glm::mat4& view,
                                     const WeatherParticles& weather, const bool single_sample, const WGPUBindGroup effects) {
    auto& impl = *impl_;
    const auto n = count(weather.amount, weather.snow);
    impl.draws.clear();
    impl.drawn = 0;
    impl.lit_drawn = false;
    const bool drift = weather.volume && impl.drift_drawn > 0;
    const bool powder = weather.volume && impl.powder_on;
    if (!ready() || (n == 0 && !drift && !powder) || weather.viewport_height <= 0.0f) return;
    Uniform u{};
    u.view_projection = projection * view;
    u.view = view;
    u.eye[0] = weather.eye.x;
    u.eye[1] = weather.eye.y;
    u.eye[2] = weather.eye.z;
    u.eye[3] = weather.time;
    u.flow[0] = weather.wind.x;
    u.flow[1] = weather.wind.y;
    u.flow[2] = weather.wind.z;
    u.flow[3] = weather.snow ? 1.0f : 0.0f;
    u.eye_vel[0] = weather.eye_velocity.x;
    u.eye_vel[1] = weather.eye_velocity.y;
    u.eye_vel[2] = weather.eye_velocity.z;
    u.eye_vel[3] = projection[1][1];
    for (int k = 0; k < 3; ++k) u.light[k] = std::clamp(weather.light[k], 0.0f, 1.0f);
    u.light[3] = frame_linear() ? 1.0f : 0.0f;
    // Rain's box for the drops; snow's for the flakes and the drifting snow.
    const auto half = box_half(weather.snow || n == 0);
    u.params[0] = half.x;
    u.params[1] = half.y;
    // Snow in the wind's eddies: the flakes as update() moved them.
    u.mode[0] = weather.snow && weather.eddies && impl.flowing && n <= impl.flake_room ? 1.0f : 0.0f;
    // The drifting snow: after the flakes' part of the buffer.
    if (drift) {
        u.mode[1] = 1.0f;
        u.mode[2] = static_cast<float>(impl.flake_room);
        u.mode[3] = impl.drift_shown;
    }
    // The viewport's aspect (projection's x over y scale, inverted).
    u.params[2] = projection[0][0] != 0.0f ? projection[1][1] / projection[0][0] : 1.0f;
    u.params[3] = weather.viewport_height;
    u.to_room = weather.to_room;
    {
        const double box[3] = {2.0 * u.params[0], 2.0 * u.params[1], 2.0 * u.params[0]};
        for (int k = 0; k < 3; ++k) u.origin[k] = static_cast<float>(std::fmod(weather.origin_shift[k], box[k]));
    }
    if (weather.has_room) {
        for (int k = 0; k < 3; ++k) {
            u.room_lower[k] = weather.room_lower[k];
            u.room_upper[k] = weather.room_upper[k];
        }
        u.room_lower[3] = 1.0f;
    }
    const auto lamps = (std::min)(weather.lamp_count, WeatherParticles::max_lamps);
    for (std::size_t i = 0; i < lamps; ++i) {
        const auto& l = weather.lamps[i];
        const glm::vec4 rows[3] = {{l.cone.apex, l.cone.reach}, {l.cone.axis, l.cone.tangent}, {l.colour, 1.0f}};
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 4; ++k) u.lamps[i][r][k] = rows[r][k];
    }
    u.lamp_count[0] = static_cast<float>(lamps);
    // The lit look: the experimental path's linear frame with its effects.
    const auto lit_pipeline = single_sample ? impl.lit_single_pipeline : impl.lit_pipeline;
    const bool lit = effects != nullptr && lit_pipeline != nullptr && impl.lit_mask_pipeline != nullptr && frame_linear();
    if (lit) {
        u.lit[0] = 1.0f;
        u.lit[1] = physical_light_falloff() ? 1.0f : 0.0f;
        u.lit[2] = night_ambient_scale();
        u.lit[3] = mild_weather(weather);
        u.lying[0] = std::clamp(weather.snow_cover, 0.0f, 1.0f);
        u.lying[1] = 0.8f; // snow's
        for (std::size_t i = 0; i < lamps; ++i) detail::pack_light(u.lights[i], weather.lamps[i].light);
        // light()'s texture, as it lit them this frame (it reads this
        // uniform too: written before the frame is sent).
        u.baked[0] = static_cast<float>(baked_width);
        u.baked[1] = static_cast<float>(impl.baked_rows);
    }
    const bool baked = lit && n > 0 && impl.baked_count == n && impl.baked_group != nullptr;
    const auto baked_pipeline = single_sample ? impl.baked_single_pipeline : impl.baked_pipeline;
    u.baked[2] = baked ? 1.0f : 0.0f;
    // The ground round the eye, as update_weather_ground took it.
    if (const auto& g = weather.ground; g.valid && g.shift == weather.origin_shift) {
        u.ground[0] = static_cast<float>(g.first.x) * g.step;
        u.ground[1] = static_cast<float>(g.first.y) * g.step;
        u.ground[2] = g.step;
        u.ground[3] = 1.0f;
        std::memcpy(u.ground_heights, g.heights.data(), sizeof(u.ground_heights));
    }
    // The cars whose boxes come within the box round the eye, the nearest
    // first; the one the eye is in left out when he is in its room (the
    // cab's or salon's box stands for it: the snow just before the
    // windscreen stays, the car's box reaching on to its buffers).
    {
        struct Near {
            float distance;
            const MovingCar* car;
            glm::mat4 to_local;
        };
        std::vector<Near> near;
        const float reach = std::sqrt(2.0f * half.x * half.x + half.y * half.y) + 0.5f;
        // The room he is in, the eye in it (a camera put elsewhere is not).
        bool eye_in_room = false;
        if (weather.has_room) {
            const glm::vec3 r{weather.to_room * glm::vec4{weather.eye, 1.0f}};
            eye_in_room = glm::all(glm::greaterThan(r, weather.room_lower - glm::vec3{0.05f}))
                          && glm::all(glm::lessThan(r, weather.room_upper + glm::vec3{0.05f}));
        }
        for (const auto& car : weather.cars) {
            if (!(car.high.x > car.low.x)) continue;
            const glm::mat4 to_local = glm::inverse(car.transform);
            const glm::vec3 eye{to_local * glm::vec4{weather.eye, 1.0f}};
            const float distance = glm::length(glm::max(glm::max(car.low - eye, eye - car.high), glm::vec3{0.0f}));
            if (distance > reach || (distance <= 0.0f && eye_in_room)) continue;
            near.push_back({distance, &car, to_local});
        }
        std::sort(near.begin(), near.end(), [](const Near& a, const Near& b) { return a.distance < b.distance; });
        const auto cars = (std::min)(near.size(), max_cars);
        for (std::size_t i = 0; i < cars; ++i) {
            u.cars[i].to_local = near[i].to_local;
            for (int k = 0; k < 3; ++k) {
                u.cars[i].low[k] = near[i].car->low[k];
                u.cars[i].high[k] = near[i].car->high[k];
            }
        }
        u.car_count[0] = static_cast<float>(cars);
    }
    const auto queue = wgpuDeviceGetQueue(impl.device);
    if (!queue) return;
    wgpuQueueWriteBuffer(queue, impl.uniform, 0, &u, sizeof(u));
    wgpuQueueRelease(queue);
    const auto pipeline = lit ? lit_pipeline : single_sample ? impl.single_pipeline : impl.pipeline;
    if (!pipeline) return;
    if (n > 0) impl.draws.push_back({n * 6u, 0u});
    if (drift) impl.draws.push_back({impl.drift_drawn * 6u, impl.flake_room * 6u});
    if (powder) impl.draws.push_back({powder_pool * 6u, powder_base * 6u});
    wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.group, 0, nullptr);
    if (lit) wgpuRenderPassEncoderSetBindGroup(pass, 1, effects, 0, nullptr);
    if (baked) wgpuRenderPassEncoderSetBindGroup(pass, 2, impl.baked_group, 0, nullptr);
    // The falling ones (the first draw) with light()'s light when it lit
    // them, the rest lit at their vertices.
    for (std::size_t k = 0; k < impl.draws.size(); ++k) {
        wgpuRenderPassEncoderSetPipeline(pass, baked && k == 0 ? baked_pipeline : pipeline);
        draw_quads(pass, impl.quads, impl.draws[k]);
    }
    impl.drawn = n;
    impl.lit_drawn = lit;
    impl.baked_count = 0;
}

void WeatherParticleRenderer::light(const WGPUCommandEncoder encoder, const WeatherParticles& weather, const WGPUBindGroup effects) {
    auto& impl = *impl_;
    impl.baked_count = 0;
    const auto n = count(weather.amount, weather.snow);
    if (!encoder || !effects || !ready() || !lit_ready() || !frame_linear() || n == 0) return;
    const std::uint32_t rows = (n + baked_width - 1u) / baked_width;
    if (rows > impl.baked_rows) {
        impl.release_baked();
        const std::uint32_t room = (rows + 63u) / 64u * 64u;
        const WGPUTextureDescriptor texture{
            .label = name("weather-light"),
            .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = baked_width, .height = room, .depthOrArrayLayers = 1},
            .format = WGPUTextureFormat_RGBA16Float,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        impl.baked = wgpuDeviceCreateTexture(impl.device, &texture);
        if (impl.baked) impl.baked_view = wgpuTextureCreateView(impl.baked, nullptr);
        if (impl.baked_view) {
            const WGPUBindGroupEntry entry{.binding = 0, .textureView = impl.baked_view};
            const WGPUBindGroupDescriptor descriptor{.layout = impl.baked_layout, .entryCount = 1, .entries = &entry};
            impl.baked_group = wgpuDeviceCreateBindGroup(impl.device, &descriptor);
        }
        if (!impl.baked_group) {
            impl.release_baked();
            return;
        }
        impl.baked_rows = room;
    }
    const WGPURenderPassColorAttachment colour{
        .view = impl.baked_view,
        .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
        .loadOp = WGPULoadOp_Clear,
        .storeOp = WGPUStoreOp_Store,
        .clearValue = {0.0, 0.0, 0.0, 0.0},
    };
    const auto timestamps = render_pass_timestamps(GpuPass::snow_light);
    const WGPURenderPassDescriptor descriptor{.label = name("weather-light"),
                                              .colorAttachmentCount = 1,
                                              .colorAttachments = &colour,
                                              .timestampWrites = timestamps ? &*timestamps : nullptr};
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
    wgpuRenderPassEncoderSetPipeline(pass, impl.light_pipeline);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.group, 0, nullptr);
    wgpuRenderPassEncoderSetBindGroup(pass, 1, effects, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, n, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    impl.baked_count = n;
}

bool WeatherParticleRenderer::render_mask(const WGPURenderPassEncoder pass) {
    auto& impl = *impl_;
    const auto mask = impl.lit_drawn ? impl.lit_mask_pipeline : impl.mask_pipeline;
    if (!mask || impl.draws.empty()) return false;
    wgpuRenderPassEncoderSetPipeline(pass, mask);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.group, 0, nullptr);
    for (const auto& d : impl.draws) draw_quads(pass, impl.quads, d);
    impl.draws.clear();
    impl.drawn = 0;
    return true;
}

} // namespace openrts::renderer
#endif
