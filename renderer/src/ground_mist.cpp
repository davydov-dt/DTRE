// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/ground_mist.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>

#include <glm/gtc/packing.hpp>

namespace openrts::renderer {
namespace {

constexpr double picture_side = 240.0; // m the patches' picture covers (ground_mist.wgsl)
constexpr double wisps_times = 3.0;    // so many times finer the wisps' one (whole: it wraps)
constexpr double day = 86400.0;
// The map's heights: the terrain's own points (8 m apart), with a rim round
// the map for the means over them.
constexpr double step = 8.0;
constexpr int rim = 7, points = static_cast<int>(GroundMistMap::side / step) + 2 + 2 * rim;
constexpr auto none = std::numeric_limits<float>::quiet_NaN();

[[nodiscard]] float smooth(const float from, const float to, const float at) noexcept {
    const float t = std::clamp((at - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// A number 0..1 for a point of a lattice (an integer hash: the same everywhere).
[[nodiscard]] float lattice(const std::uint32_t x, const std::uint32_t y, const std::uint32_t octave) noexcept {
    std::uint32_t h = x * 0x8DA6B343u ^ y * 0xD8163841u ^ octave * 0xCB1AB31Fu;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xFFFFu) / 65535.0f;
}

// Some places hold more of it than others for no reason the map knows: a
// smooth field over the route, 170 and 60 m from one to the next, 0 .. 1.
// Without it a flat meadow's mist ends in a level white line far off.
[[nodiscard]] float place_share(const double x, const double z) noexcept {
    const auto field = [&](const double size, const std::uint32_t octave) {
        const double u = x / size, v = z / size, fu = std::floor(u), fv = std::floor(v);
        const auto i = static_cast<std::uint32_t>(static_cast<std::int64_t>(fu)), j = static_cast<std::uint32_t>(static_cast<std::int64_t>(fv));
        const float a = smooth(0.0f, 1.0f, static_cast<float>(u - fu)), b = smooth(0.0f, 1.0f, static_cast<float>(v - fv));
        return (lattice(i, j, octave) * (1.0f - a) + lattice(i + 1, j, octave) * a) * (1.0f - b)
            + (lattice(i, j + 1, octave) * (1.0f - a) + lattice(i + 1, j + 1, octave) * a) * b;
    };
    return smooth(0.2f, 0.8f, 0.6f * field(170.0, 101) + 0.4f * field(60.0, 102));
}

} // namespace

bool GroundMistMap::covers(const double x, const double z) const noexcept {
    const double middle = 0.5 * side;
    return !texels.empty() && std::abs(x - west - middle) <= snap && std::abs(z - south - middle) <= snap;
}

bool GroundMistSurvey::whole() const noexcept { return heights.size() == static_cast<std::size_t>(points) * points; }

void GroundMistSurvey::read(const std::function<std::optional<float>(double, double)>& ground, const std::size_t most) {
    for (std::size_t k = 0; k < most && !whole(); ++k) {
        const int i = static_cast<int>(heights.size() % points), j = static_cast<int>(heights.size() / points);
        heights.push_back(ground(west + (i - rim) * step, south + (j - rim) * step).value_or(none));
    }
}

GroundMistSurvey survey_ground_mist(const double x, const double z, const std::span<const GroundMistBed> beds) {
    GroundMistSurvey survey;
    survey.west = std::floor(x / GroundMistMap::snap + 0.5) * GroundMistMap::snap - 0.5 * GroundMistMap::side;
    survey.south = std::floor(z / GroundMistMap::snap + 0.5) * GroundMistMap::snap - 0.5 * GroundMistMap::side;
    survey.beds.assign(beds.begin(), beds.end());
    survey.heights.reserve(static_cast<std::size_t>(points) * points);
    return survey;
}

GroundMistMap make_ground_mist_map(const double x, const double z, const std::function<std::optional<float>(double, double)>& ground,
                                   const std::span<const GroundMistBed> beds) {
    auto survey = survey_ground_mist(x, z, beds);
    survey.read(ground, static_cast<std::size_t>(points) * points);
    return make_ground_mist_map(survey);
}

GroundMistMap make_ground_mist_map(const GroundMistSurvey& survey) {
    static std::atomic<std::uint64_t> made = 0;
    GroundMistMap map;
    map.number = ++made;
    map.west = survey.west;
    map.south = survey.south;
    auto heights = survey.heights;
    heights.resize(static_cast<std::size_t>(points) * points, none);
    double sum = 0.0;
    std::size_t known = 0;
    for (const float h : heights) {
        if (std::isnan(h)) continue;
        sum += h;
        ++known;
    }
    map.base = known > 0 ? sum / static_cast<double>(known) : 0.0;
    for (auto& h : heights) h = static_cast<float>(h - map.base);
    // The mean height some 40 m round each point: two box means one after
    // the other, along x and along z.
    auto mean = heights;
    std::vector<float> line(points);
    const auto spread = [&](const int stride, const int across) {
        constexpr int half = 3;
        for (int l = 0; l < points; ++l) {
            for (int k = 0; k < points; ++k) line[k] = mean[static_cast<std::size_t>(l) * across + static_cast<std::size_t>(k) * stride];
            for (int k = 0; k < points; ++k) {
                float total = 0.0f;
                int count = 0;
                for (int m = (std::max)(k - half, 0); m <= (std::min)(k + half, points - 1); ++m) {
                    if (std::isnan(line[m])) continue;
                    total += line[m];
                    ++count;
                }
                mean[static_cast<std::size_t>(l) * across + static_cast<std::size_t>(k) * stride] = count > 0 ? total / static_cast<float>(count) : none;
            }
        }
    };
    for (int pass = 0; pass < 2; ++pass) {
        spread(1, points);
        spread(points, 1);
    }
    // How far a cell is from the nearest bed's edge, near them only.
    constexpr int cells = GroundMistMap::cells;
    std::vector<float> bed(static_cast<std::size_t>(cells) * cells, 0.0f);
    // The nearest one's height over the base, a cell and a half past its edge too.
    std::vector<float> track(bed.size(), none), nearest(bed.size(), std::numeric_limits<float>::max());
    constexpr double soft = 3.0; // m: from the bed's edge to the full mist
    constexpr double past = soft + 1.5 * GroundMistMap::cell;
    for (const auto& b : survey.beds) {
        const double reach_x = std::abs(b.ax) * b.half_a + std::abs(b.az) * b.half_b + past, reach_z = std::abs(b.az) * b.half_a + std::abs(b.ax) * b.half_b + past;
        const int from_i = (std::max)(static_cast<int>(std::floor((b.x - reach_x - map.west) / GroundMistMap::cell)), 0);
        const int to_i = (std::min)(static_cast<int>(std::ceil((b.x + reach_x - map.west) / GroundMistMap::cell)), cells - 1);
        const int from_j = (std::max)(static_cast<int>(std::floor((b.z - reach_z - map.south) / GroundMistMap::cell)), 0);
        const int to_j = (std::min)(static_cast<int>(std::ceil((b.z + reach_z - map.south) / GroundMistMap::cell)), cells - 1);
        for (int j = from_j; j <= to_j; ++j) {
            for (int i = from_i; i <= to_i; ++i) {
                const double dx = map.west + (i + 0.5) * GroundMistMap::cell - b.x, dz = map.south + (j + 0.5) * GroundMistMap::cell - b.z;
                const double along = dx * b.ax + dz * b.az, across = dz * b.ax - dx * b.az;
                const double off_a = (std::max)(std::abs(along) - b.half_a, 0.0);
                const double off_b = (std::max)(std::abs(across) - b.half_b, 0.0);
                const auto off = static_cast<float>(std::hypot(off_a, off_b));
                const auto cell = static_cast<std::size_t>(j) * cells + i;
                bed[cell] = (std::max)(bed[cell], 1.0f - smooth(0.0f, static_cast<float>(soft), off));
                if (off < nearest[cell] && off < past) {
                    nearest[cell] = off;
                    track[cell] = static_cast<float>(b.y + std::clamp(along, -b.half_a, b.half_a) * b.rise_a + std::clamp(across, -b.half_b, b.half_b) * b.rise_b - map.base);
                }
            }
        }
    }
    map.texels.resize(static_cast<std::size_t>(cells) * cells * 4);
    map.wet_halves.resize(map.texels.size());
    for (int j = 0; j < cells; ++j) {
        for (int i = 0; i < cells; ++i) {
            const double u = (i + 0.5) * GroundMistMap::cell / step + rim, v = (j + 0.5) * GroundMistMap::cell / step + rim;
            const int at_i = static_cast<int>(u), at_j = static_cast<int>(v);
            const float fu = static_cast<float>(u - at_i), fv = static_cast<float>(v - at_j);
            const auto between = [&](const std::vector<float>& of) {
                const auto* p = &of[static_cast<std::size_t>(at_j) * points + at_i];
                return (p[0] * (1.0f - fu) + p[1] * fu) * (1.0f - fv) + (p[points] * (1.0f - fu) + p[points + 1] * fu) * fv;
            };
            const float h = between(heights), hollow = between(mean) - h;
            auto* out = &map.texels[(static_cast<std::size_t>(j) * cells + i) * 4];
            out[2] = bed[static_cast<std::size_t>(j) * cells + i];
            out[3] = 0.0f;
            const auto cell = static_cast<std::size_t>(j) * cells + i;
            const float ground = std::isnan(h) ? 0.0f : h;
            auto* damp = &map.wet_halves[cell * 4];
            damp[0] = glm::packHalf1x16(ground);
            damp[1] = glm::packHalf1x16(std::isnan(track[cell]) ? ground : track[cell]);
            damp[2] = glm::packHalf1x16(bed[cell]);
            damp[3] = glm::packHalf1x16(std::isnan(hollow) ? 0.0f : std::clamp(hollow, -4.0f, 4.0f));
            if (std::isnan(h) || std::isnan(hollow)) {
                out[0] = out[1] = 0.0f;
                continue;
            }
            out[0] = h;
            const float share = place_share(map.west + (i + 0.5) * GroundMistMap::cell, map.south + (j + 0.5) * GroundMistMap::cell);
            out[1] = std::clamp(0.8f + 0.6f * hollow, 0.15f, 2.0f) * (0.4f + 1.2f * share) * (1.0f - 0.65f * bed[static_cast<std::size_t>(j) * cells + i]);
        }
    }
    map.halves.resize(map.texels.size());
    for (std::size_t i = 0; i < map.halves.size(); ++i) map.halves[i] = glm::packHalf1x16(map.texels[i]);
    return map;
}

std::vector<std::uint8_t> ground_mist_patches(const int size) {
    std::vector<std::uint8_t> picture(static_cast<std::size_t>(size) * size);
    // Four octaves of a lattice's numbers joined by smooth curves, the
    // coarsest 6 a side (40 m).
    constexpr std::array<std::pair<std::uint32_t, float>, 4> octaves{{{6, 0.5f}, {13, 0.28f}, {27, 0.14f}, {55, 0.08f}}};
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
            picture[static_cast<std::size_t>(j) * size + i] = static_cast<std::uint8_t>(std::lround(255.0f * smooth(0.4f, 0.72f, value)));
        }
    }
    return picture;
}

glm::vec2 ground_mist_drift(const int which, const double x, const double z, const double time_of_day) noexcept {
    // Whole turns a day: the patches some 0.3 m/s, the wisps in them slower,
    // another way, so they change as they go.
    const double side = which == 0 ? picture_side : picture_side / wisps_times;
    const double turns_x = which == 0 ? -100.0 : 110.0, turns_z = which == 0 ? 45.0 : 160.0;
    const auto place = [](const double turns) { return static_cast<float>(turns - std::floor(turns)); };
    return {place(x / side + turns_x * time_of_day / day), place(z / side + turns_z * time_of_day / day)};
}

} // namespace openrts::renderer

#ifdef OPENRTS_HAS_WGPU
#include <cstring>
#include <string>

#include <glm/matrix.hpp>

#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/renderer.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include "shader_code.hpp"
#include "shader_loops.hpp"

namespace openrts::renderer {
namespace {

[[nodiscard]] WGPUStringView wgsl_name(const char* name) { return {.data = name, .length = WGPU_STRLEN}; }

struct MistUniform {
    glm::mat4 inv_view_projection{1.0f};
    glm::mat4 to_room{1.0f};
    glm::vec4 eye{0.0f};
    glm::vec4 room_lower{0.0f};
    glm::vec4 room_upper{0.0f};
    glm::vec4 sizes{0.0f};
    glm::vec4 map{0.0f};
    glm::vec4 drift{0.0f};
    glm::vec4 air{0.0f};
    glm::vec4 glow{0.0f};
};

constexpr WGPUTextureFormat half_format = WGPUTextureFormat_RGBA16Float;
constexpr int patches_size = 256;
// The pixels the auto exposure itself takes of the whole frame.
[[nodiscard]] std::uint32_t exposure_step(const std::uint32_t width) noexcept { return (std::max)(1u, width / 640u); }

} // namespace

struct GroundMistRenderer::Impl {
    WGPUDevice device = nullptr;
    WGPUBindGroupLayout layout = nullptr, effects_layout = nullptr;
    WGPURenderPipeline march = nullptr, over = nullptr, unveil = nullptr, dew = nullptr;
    WGPUBuffer uniform = nullptr;
    WGPUSampler sampler = nullptr;
    WGPUTexture patches = nullptr, ground = nullptr, half = nullptr, none = nullptr, small = nullptr;
    WGPUTextureView patches_view = nullptr, ground_view = nullptr, half_view = nullptr, none_view = nullptr, small_view = nullptr;
    std::uint32_t half_width = 0, half_height = 0, small_width = 0, small_height = 0;
    std::uint64_t map_number = 0;

    static void release(WGPUTexture& texture, WGPUTextureView& view) {
        if (view) wgpuTextureViewRelease(view);
        if (texture) wgpuTextureRelease(texture);
        view = nullptr;
        texture = nullptr;
    }
    ~Impl() {
        release(patches, patches_view);
        release(ground, ground_view);
        release(half, half_view);
        release(none, none_view);
        release(small, small_view);
        if (sampler) wgpuSamplerRelease(sampler);
        if (uniform) wgpuBufferRelease(uniform);
        for (auto* p : {march, over, unveil, dew})
            if (p) wgpuRenderPipelineRelease(p);
        for (auto* l : {layout, effects_layout})
            if (l) wgpuBindGroupLayoutRelease(l);
    }

    void make_texture(WGPUTexture& texture, WGPUTextureView& view, const char* label, const std::uint32_t width, const std::uint32_t height,
                      const WGPUTextureFormat format, const WGPUTextureUsage usage, const std::uint32_t mips = 1) const {
        release(texture, view);
        const WGPUTextureDescriptor descriptor{.label = wgsl_name(label),
                                               .usage = usage,
                                               .dimension = WGPUTextureDimension_2D,
                                               .size = {.width = width, .height = height, .depthOrArrayLayers = 1},
                                               .format = format,
                                               .mipLevelCount = mips,
                                               .sampleCount = 1};
        texture = wgpuDeviceCreateTexture(device, &descriptor);
        if (texture) view = wgpuTextureCreateView(texture, nullptr);
    }

    void write(const WGPUTexture texture, const std::uint32_t mip, const void* data, const std::size_t bytes, const std::uint32_t row,
               const std::uint32_t width, const std::uint32_t height) const {
        const auto queue = wgpuDeviceGetQueue(device);
        if (!queue) return;
        const WGPUTexelCopyTextureInfo to{.texture = texture, .mipLevel = mip, .aspect = WGPUTextureAspect_All};
        const WGPUTexelCopyBufferLayout rows{.offset = 0, .bytesPerRow = row, .rowsPerImage = height};
        const WGPUExtent3D size{.width = width, .height = height, .depthOrArrayLayers = 1};
        wgpuQueueWriteTexture(queue, &to, data, bytes, &rows, &size);
        wgpuQueueRelease(queue);
    }

    void make_patches() {
        std::uint32_t mips = 1;
        while ((patches_size >> mips) > 0) ++mips;
        make_texture(patches, patches_view, "ground mist's patches", patches_size, patches_size, WGPUTextureFormat_R8Unorm,
                     WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, mips);
        if (!patches) return;
        auto level = ground_mist_patches(patches_size);
        for (std::uint32_t mip = 0, size = patches_size; mip < mips; ++mip, size /= 2) {
            if (mip > 0) {
                std::vector<std::uint8_t> next(static_cast<std::size_t>(size) * size);
                for (std::size_t j = 0; j < size; ++j)
                    for (std::size_t i = 0; i < size; ++i) {
                        const auto* p = &level[(j * 2) * size * 2 + i * 2];
                        next[j * size + i] = static_cast<std::uint8_t>((p[0] + p[1] + p[size * 2] + p[size * 2 + 1] + 2) / 4);
                    }
                level = std::move(next);
            }
            write(patches, mip, level.data(), level.size(), size, size, size);
        }
    }

    enum class Blend { none, over, share }; // what it draws alone; its light and what it lets through; a share of what is there
    [[nodiscard]] WGPURenderPipeline pipeline(const WGPUShaderModule shader, const char* entry, const WGPUTextureFormat format, const Blend blending) const {
        const WGPUBindGroupLayout layouts[] = {layout, effects_layout};
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = 2, .bindGroupLayouts = layouts};
        const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        // The mist's light and what it lets through (alpha); the frame's alpha kept.
        const WGPUBlendState blend{
            .color = {.operation = WGPUBlendOperation_Add, .srcFactor = blending == Blend::share ? WGPUBlendFactor_Dst : WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_SrcAlpha},
            .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_Zero, .dstFactor = WGPUBlendFactor_One}};
        const WGPUColorTargetState target{.format = format, .blend = blending == Blend::none ? nullptr : &blend, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name(entry), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{.label = wgsl_name("ground mist"),
                                                      .layout = pipeline_layout,
                                                      .vertex = {.module = shader, .entryPoint = wgsl_name("vs_main")},
                                                      .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
                                                      .multisample = {.count = 1, .mask = ~0u},
                                                      .fragment = &fragment};
        const auto made = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        wgpuPipelineLayoutRelease(pipeline_layout);
        return made;
    }

    // What the passes read of a frame: the same whichever of them asks, one
    // buffer serves them all.
    void upload(const GroundMistFrame& frame, const std::uint32_t half_w, const std::uint32_t half_h) const {
        MistUniform u;
        u.inv_view_projection = glm::inverse(frame.projection * frame.view);
        u.eye = glm::vec4{frame.eye, frame.room ? 1.0f : 0.0f};
        if (frame.room) {
            u.to_room = frame.room->to_room;
            u.room_lower = glm::vec4{frame.room->lower, 0.0f};
            u.room_upper = glm::vec4{frame.room->upper, 0.0f};
        }
        u.sizes = glm::vec4{static_cast<float>(half_w), static_cast<float>(half_h), static_cast<float>(frame.width), static_cast<float>(frame.height)};
        if (frame.map)
            u.map = glm::vec4{static_cast<float>(frame.map->west - frame.eye_x), static_cast<float>(frame.map->south - frame.eye_z), static_cast<float>(1.0 / GroundMistMap::side),
                          static_cast<float>(frame.map->base - frame.origin_y)};
        const auto patches = ground_mist_drift(0, frame.eye_x, frame.eye_z, frame.time_of_day), wisps = ground_mist_drift(1, frame.eye_x, frame.eye_z, frame.time_of_day);
        u.drift = glm::vec4{patches, wisps};
        u.air = glm::vec4{frame.thickness, ground_mist_reach, (std::max)(frame.most, 0.05f), static_cast<float>(wisps_times)};
        u.glow = glm::vec4{(std::max)(frame.glow, 0.0f), static_cast<float>(exposure_step(frame.width)), std::clamp(frame.dew, 0.0f, 1.0f), 0.0f};
        if (const auto queue = wgpuDeviceGetQueue(device)) {
            wgpuQueueWriteBuffer(queue, uniform, 0, &u, sizeof(u));
            wgpuQueueRelease(queue);
        }
    }

    [[nodiscard]] WGPUBindGroup group(const WGPUTextureView depth, const WGPUTextureView image) const {
        std::array<WGPUBindGroupEntry, 6> entries{};
        for (std::uint32_t i = 0; i < entries.size(); ++i) entries[i].binding = i;
        entries[0].buffer = uniform;
        entries[0].size = sizeof(MistUniform);
        entries[1].textureView = depth;
        entries[2].textureView = image;
        entries[3].textureView = ground_view;
        entries[4].textureView = patches_view;
        entries[5].sampler = sampler;
        const WGPUBindGroupDescriptor descriptor{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        return wgpuDeviceCreateBindGroup(device, &descriptor);
    }
};

GroundMistRenderer::GroundMistRenderer(const WGPUDevice device) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    std::array<WGPUBindGroupLayoutEntry, 6> entries{};
    for (std::uint32_t i = 0; i < entries.size(); ++i) {
        entries[i].binding = i;
        entries[i].visibility = WGPUShaderStage_Fragment;
    }
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[0].buffer.minBindingSize = sizeof(MistUniform);
    entries[1].texture = {.sampleType = WGPUTextureSampleType_Depth, .viewDimension = WGPUTextureViewDimension_2D};
    entries[2].texture = {.sampleType = WGPUTextureSampleType_UnfilterableFloat, .viewDimension = WGPUTextureViewDimension_2D};
    entries[3].texture = {.sampleType = WGPUTextureSampleType_Float, .viewDimension = WGPUTextureViewDimension_2D};
    entries[4].texture = {.sampleType = WGPUTextureSampleType_Float, .viewDimension = WGPUTextureViewDimension_2D};
    entries[5].sampler.type = WGPUSamplerBindingType_Filtering;
    const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
    impl.layout = wgpuDeviceCreateBindGroupLayout(device, &layout_descriptor);
    impl.effects_layout = create_scene_effects_layout(device);
    const WGPUBufferDescriptor buffer{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(MistUniform)};
    impl.uniform = wgpuDeviceCreateBuffer(device, &buffer);
    const WGPUSamplerDescriptor sampler{.addressModeU = WGPUAddressMode_Repeat,
                                        .addressModeV = WGPUAddressMode_Repeat,
                                        .addressModeW = WGPUAddressMode_Repeat,
                                        .magFilter = WGPUFilterMode_Linear,
                                        .minFilter = WGPUFilterMode_Linear,
                                        .mipmapFilter = WGPUMipmapFilterMode_Linear,
                                        .lodMinClamp = 0.0f,
                                        .lodMaxClamp = 32.0f,
                                        .maxAnisotropy = 1};
    impl.sampler = wgpuDeviceCreateSampler(device, &sampler);
    impl.make_patches();
    impl.make_texture(impl.ground, impl.ground_view, "ground mist's map", GroundMistMap::cells, GroundMistMap::cells, WGPUTextureFormat_RGBA16Float,
                      WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
    impl.make_texture(impl.none, impl.none_view, "ground mist: no image", 1, 1, half_format, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
    if (!impl.layout || !impl.effects_layout || !impl.uniform || !impl.sampler || !impl.patches_view || !impl.ground_view || !impl.none_view) return;
    const std::string code = std::string(detail::shader_code("common/effects_struct")) + detail::shader_code("common/mist") + detail::shader_code("effects/sun_in_air")
        + detail::shader_code("effects/ground_mist");
    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {.data = code.c_str(), .length = code.size()}};
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain, .label = wgsl_name("ground mist")};
    const auto shader = detail::create_own_shader_module(device, &shader_descriptor);
    if (!shader) return;
    impl.march = impl.pipeline(shader, "fs_march", half_format, Impl::Blend::none);
    impl.over = impl.pipeline(shader, "fs_over", hdr_format, Impl::Blend::over);
    impl.unveil = impl.pipeline(shader, "fs_bare", half_format, Impl::Blend::none);
    impl.dew = impl.pipeline(shader, "fs_dew", hdr_format, Impl::Blend::share);
    wgpuShaderModuleRelease(shader);
}

GroundMistRenderer::~GroundMistRenderer() = default;

bool GroundMistRenderer::ready() const noexcept { return impl_->march && impl_->over && impl_->dew; }

bool GroundMistRenderer::render(const WGPUCommandEncoder encoder, const WGPUTextureView target, const WGPUBindGroup effects, const WGPUTextureView depth,
                                const GroundMistFrame& frame) {
    auto& impl = *impl_;
    if (!ready() || !target || !effects || !depth || !frame.map || frame.map->texels.empty() || (frame.thickness <= 0.0f && frame.dew <= 0.0f) || frame.width == 0 || frame.height == 0)
        return false;
    const std::uint32_t half_w = (std::max)((frame.width + 1) / 2, 1u), half_h = (std::max)((frame.height + 1) / 2, 1u);
    if (!impl.half || impl.half_width != half_w || impl.half_height != half_h) {
        impl.make_texture(impl.half, impl.half_view, "ground mist", half_w, half_h, half_format,
                          WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding);
        impl.half_width = half_w;
        impl.half_height = half_h;
        if (!impl.half_view) return false;
    }
    const auto& map = *frame.map;
    if (impl.map_number != map.number) {
        impl.map_number = map.number;
        impl.write(impl.ground, 0, map.halves.data(), map.halves.size() * sizeof(std::uint16_t), GroundMistMap::cells * 8, GroundMistMap::cells, GroundMistMap::cells);
    }
    impl.upload(frame, half_w, half_h);
    const auto draw = [&](const WGPUTextureView into, const WGPURenderPipeline pipeline, const WGPUTextureView image, const bool over) {
        const auto own = impl.group(depth, image);
        const WGPURenderPassColorAttachment colour{.view = into,
                                                   .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                                   .loadOp = over ? WGPULoadOp_Load : WGPULoadOp_Clear,
                                                   .storeOp = WGPUStoreOp_Store,
                                                   .clearValue = {0.0, 0.0, 0.0, 1.0}};
        const auto timestamps = render_pass_timestamps(over ? GpuPass::ground_mist_over : GpuPass::ground_mist);
        const WGPURenderPassDescriptor descriptor{
            .colorAttachmentCount = 1, .colorAttachments = &colour, .timestampWrites = timestamps ? &*timestamps : nullptr};
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, own, 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(pass, 1, effects, 0, nullptr);
        if (over && frame.dew > 0.0f) {
            wgpuRenderPassEncoderSetPipeline(pass, impl.dew);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        }
        if (!over || frame.thickness > 0.0f) {
            wgpuRenderPassEncoderSetPipeline(pass, pipeline);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        }
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        if (own) wgpuBindGroupRelease(own);
    };
    if (frame.thickness > 0.0f) draw(impl.half_view, impl.march, impl.none_view, false);
    draw(target, impl.over, impl.half_view, true);
    return true;
}

GroundMistRenderer::Bare GroundMistRenderer::bare(const WGPUCommandEncoder encoder, const WGPUTextureView scene, const WGPUBindGroup effects,
                                                  const WGPUTextureView depth, const GroundMistFrame& frame) {
    auto& impl = *impl_;
    if (!impl.unveil || !scene || !effects || !depth || frame.width == 0 || frame.height == 0) return {};
    const std::uint32_t step = exposure_step(frame.width);
    const std::uint32_t w = (frame.width + step - 1) / step, h = (frame.height + step - 1) / step;
    if (!impl.small || impl.small_width != w || impl.small_height != h) {
        impl.make_texture(impl.small, impl.small_view, "frame without the mist", w, h, half_format,
                          WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding);
        impl.small_width = w;
        impl.small_height = h;
        if (!impl.small_view) return {};
    }
    impl.upload(frame, (std::max)((frame.width + 1) / 2, 1u), (std::max)((frame.height + 1) / 2, 1u));
    const auto own = impl.group(depth, scene);
    const WGPURenderPassColorAttachment colour{.view = impl.small_view,
                                               .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                               .loadOp = WGPULoadOp_Clear,
                                               .storeOp = WGPUStoreOp_Store,
                                               .clearValue = {0.0, 0.0, 0.0, 1.0}};
    const auto timestamps = render_pass_timestamps(GpuPass::mist_bare);
    const WGPURenderPassDescriptor descriptor{
        .colorAttachmentCount = 1, .colorAttachments = &colour, .timestampWrites = timestamps ? &*timestamps : nullptr};
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
    wgpuRenderPassEncoderSetPipeline(pass, impl.unveil);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, own, 0, nullptr);
    wgpuRenderPassEncoderSetBindGroup(pass, 1, effects, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    if (own) wgpuBindGroupRelease(own);
    return {.view = impl.small_view, .width = w, .height = h};
}

} // namespace openrts::renderer
#endif
