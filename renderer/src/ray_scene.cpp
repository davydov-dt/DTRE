// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "openrts/renderer/ray_scene.hpp"

#include "shader_code.hpp"

#include <openrts/ui/text.hpp>
#include <openrts/renderer/webgpu_context.hpp>

#include <openrts/formats/material.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <utility>
#include <memory>
#include <vector>

namespace openrts::renderer::detail {

const char* ray_shadow_code() {
#ifdef OPENRTS_HAS_RAY_QUERY
    if (ray_queries()) return shader_code("common/ray_shadow");
#endif
    return shader_code("common/ray_shadow_off");
}

namespace {

std::uint32_t snorm16(const float v) {
    const auto q = static_cast<std::int32_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
    return static_cast<std::uint32_t>(q) & 0xFFFFu;
}

// IEEE half of a float (round to nearest; past its range its largest).
std::uint32_t half_of(float v) {
    v = std::isfinite(v) ? std::clamp(v, -65504.0f, 65504.0f) : 0.0f;
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = static_cast<int>((bits >> 23) & 0xFFu) - 127 + 15;
    std::uint32_t mantissa = bits & 0x7FFFFFu;
    if (exponent <= 0) {
        if (exponent < -10) return sign;
        mantissa |= 0x800000u;
        const auto shift = static_cast<std::uint32_t>(14 - exponent);
        std::uint32_t h = mantissa >> shift;
        if ((mantissa >> (shift - 1)) & 1u) ++h;
        return sign | h;
    }
    std::uint32_t h = (static_cast<std::uint32_t>(exponent) << 10) | (mantissa >> 13);
    if (mantissa & 0x1000u) ++h; // rounding may carry into the exponent: still right
    return sign | (h & 0x7FFFu);
}

} // namespace

std::uint32_t pack_hit_normal(const glm::vec3& normal) {
    const float sum = std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z);
    if (sum <= 1e-12f) return snorm16(0.0f) | (snorm16(0.0f) << 16);
    glm::vec3 m = normal / sum;
    float ex = m.x, ey = m.y;
    if (m.z < 0.0f) {
        ex = (1.0f - std::abs(m.y)) * (m.x >= 0.0f ? 1.0f : -1.0f);
        ey = (1.0f - std::abs(m.x)) * (m.y >= 0.0f ? 1.0f : -1.0f);
    }
    return snorm16(ex) | (snorm16(ey) << 16);
}

glm::vec3 unpack_hit_normal(const std::uint32_t packed) {
    const auto snorm = [](const std::uint32_t v) {
        return (std::max)(static_cast<float>(static_cast<std::int16_t>(static_cast<std::uint16_t>(v & 0xFFFFu))) / 32767.0f, -1.0f);
    };
    glm::vec3 n{snorm(packed), snorm(packed >> 16), 0.0f};
    n.z = 1.0f - std::abs(n.x) - std::abs(n.y);
    const float t = (std::max)(-n.z, 0.0f);
    n.x += n.x >= 0.0f ? -t : t;
    n.y += n.y >= 0.0f ? -t : t;
    const float length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    return length > 0.0f ? n / length : glm::vec3{0.0f};
}

std::array<std::uint32_t, 4> pack_hit_material(const glm::vec3& albedo, const glm::vec3& emission) {
    return {half_of(albedo.r) | (half_of(albedo.g) << 16), half_of(albedo.b) | (half_of(emission.r) << 16),
            half_of(emission.g) | (half_of(emission.b) << 16), 0u};
}

glm::vec3 linear_mean(const std::uint32_t width, const std::uint32_t height, const std::uint8_t* rgba, const std::uint8_t cutoff) {
    if (!rgba || width == 0 || height == 0) return glm::vec3{0.0f};
    static const auto table = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const float c = static_cast<float>(i) / 255.0f;
            t[static_cast<std::size_t>(i)] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    const std::uint32_t across = (std::min)(width, 256u), down = (std::min)(height, 256u);
    glm::dvec3 sum{0.0};
    std::size_t count = 0;
    for (std::uint32_t j = 0; j < down; ++j) {
        const auto y = static_cast<std::size_t>((static_cast<std::uint64_t>(j) * 2 + 1) * height / (2 * down));
        for (std::uint32_t i = 0; i < across; ++i) {
            const auto x = static_cast<std::size_t>((static_cast<std::uint64_t>(i) * 2 + 1) * width / (2 * across));
            const auto* t = rgba + (y * width + x) * 4;
            if (cutoff > 0 && !formats::alpha_passes(t[3], cutoff)) continue;
            sum += glm::dvec3{table[t[0]], table[t[1]], table[t[2]]};
            ++count;
        }
    }
    return count > 0 ? glm::vec3{sum / static_cast<double>(count)} : glm::vec3{0.0f};
}

RangeList::RangeList(const std::uint32_t capacity) {
    if (capacity > 0) free_.emplace(0u, capacity);
}

std::optional<std::uint32_t> RangeList::take(const std::uint32_t count) {
    if (count == 0) return std::nullopt;
    for (auto it = free_.begin(); it != free_.end(); ++it) {
        if (it->second < count) continue;
        const auto first = it->first;
        const auto left = it->second - count;
        free_.erase(it);
        if (left > 0) free_.emplace(first + count, left);
        used_ += count;
        return first;
    }
    return std::nullopt;
}

void RangeList::give_back(const std::uint32_t first, const std::uint32_t count) {
    if (count == 0) return;
    auto [it, added] = free_.emplace(first, count);
    if (!added) return;
    used_ -= (std::min)(used_, count);
    if (const auto next = std::next(it); next != free_.end() && it->first + it->second == next->first) {
        it->second += next->second;
        free_.erase(next);
    }
    if (it != free_.begin()) {
        if (const auto previous = std::prev(it); previous->first + previous->second == it->first) {
            previous->second += it->second;
            free_.erase(it);
        }
    }
}

#ifdef OPENRTS_HAS_RAY_QUERY
RayScene& RayScene::get() {
    static RayScene scene;
    return scene;
}

WGPUTlas RayScene::tlas(const WGPUDevice device) {
    if (!tlas_ && device && ray_queries()) {
        const WGPUTlasDescriptor descriptor{
            .label = {.data = "ray scene", .length = WGPU_STRLEN},
            .maxInstances = max_instances,
            .flags = WGPUAccelerationStructureFlag_PreferFastTrace,
            .updateMode = WGPUAccelerationStructureUpdateMode_Build,
        };
        tlas_ = wgpuDeviceCreateTlas(device, &descriptor);
        built_empty_ = false;
        instances_ = new WGPUTlasInstance[max_instances];
        owners_.assign(max_instances, 0u);
        const WGPUBufferDescriptor owners{.label = {.data = "ray instance owners", .length = WGPU_STRLEN},
                                          .usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                          .size = static_cast<std::uint64_t>(max_instances) * 4};
        owner_buffer_ = wgpuDeviceCreateBuffer(device, &owners);
    }
    if (tlas_) ensure_cut_outs(device);
    return tlas_;
}

void RayScene::ensure_cut_outs(const WGPUDevice device) {
    const std::lock_guard lock(mutex_);
    if (mask_texture_ || !device) return;
    const WGPUTextureDescriptor texture{
        .label = {.data = "ray cut-out masks", .length = WGPU_STRLEN},
        .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc,
        .dimension = WGPUTextureDimension_2D,
        .size = {.width = mask_size, .height = mask_size, .depthOrArrayLayers = max_masks},
        .format = WGPUTextureFormat_R8Unorm,
        .mipLevelCount = 1,
        .sampleCount = 1,
    };
    mask_texture_ = wgpuDeviceCreateTexture(device, &texture);
    const WGPUTextureViewDescriptor view{
        .format = WGPUTextureFormat_R8Unorm,
        .dimension = WGPUTextureViewDimension_2DArray,
        .baseMipLevel = 0,
        .mipLevelCount = 1,
        .baseArrayLayer = 0,
        .arrayLayerCount = max_masks,
        .aspect = WGPUTextureAspect_All,
    };
    if (mask_texture_) mask_view_ = wgpuTextureCreateView(mask_texture_, &view);
    const WGPUBufferDescriptor uvs{.label = {.data = "ray cut-out uvs", .length = WGPU_STRLEN},
                                   .usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                   .size = static_cast<std::uint64_t>(max_uvs) * 8};
    uv_buffer_ = wgpuDeviceCreateBuffer(device, &uvs);
    const WGPUBufferDescriptor table{.label = {.data = "ray cut-out table", .length = WGPU_STRLEN},
                                     .usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                     .size = static_cast<std::uint64_t>(max_entries) * entry_words * 4};
    table_buffer_ = wgpuDeviceCreateBuffer(device, &table);
    const WGPUBufferDescriptor normals{.label = {.data = "ray hit normals", .length = WGPU_STRLEN},
                                       .usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                       .size = static_cast<std::uint64_t>(max_normals) * 4};
    normal_buffer_ = wgpuDeviceCreateBuffer(device, &normals);
    const WGPUBufferDescriptor materials{.label = {.data = "ray hit materials", .length = WGPU_STRLEN},
                                         .usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                         .size = static_cast<std::uint64_t>(max_materials) * 16};
    material_buffer_ = wgpuDeviceCreateBuffer(device, &materials);
    const auto queue = wgpuDeviceGetQueue(device);
    // Whole and zero before anything is put in them: else wgpu clears what
    // was never written at the first traced frame, over what the loading
    // threads wrote while it was being sent (as a model page's buffers,
    // whole_buffer in model_renderer.cpp; tests/ray_tables_test.cpp). A
    // layer read from is cleared whole.
    const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    for (const auto buffer : {uv_buffer_, table_buffer_, normal_buffer_, material_buffer_})
        if (buffer) wgpuCommandEncoderClearBuffer(encoder, buffer, 0, WGPU_WHOLE_SIZE);
    const WGPUBufferDescriptor corner{.usage = WGPUBufferUsage_CopyDst, .size = 256ull * max_masks};
    const auto corners = wgpuDeviceCreateBuffer(device, &corner);
    if (mask_texture_ && corners) {
        const WGPUTexelCopyTextureInfo from{.texture = mask_texture_};
        const WGPUTexelCopyBufferInfo to{.layout = {.bytesPerRow = 256, .rowsPerImage = 1}, .buffer = corners};
        const WGPUExtent3D extent{.width = 1, .height = 1, .depthOrArrayLayers = max_masks};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &from, &to, &extent);
    }
    const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuCommandEncoderRelease(encoder);
    wgpuQueueSubmit(queue, 1, &commands);
    wgpuCommandBufferRelease(commands);
    if (corners) wgpuBufferRelease(corners);
    // Entry 0: opaque, its surface not known (what has no entry of its own).
    const std::uint32_t opaque[entry_words] = {0u, opaque_layer, 0u, 0u, none, none, 0u, 0u};
    if (table_buffer_) wgpuQueueWriteBuffer(queue, table_buffer_, 0, opaque, sizeof(opaque));
    wgpuQueueRelease(queue);
    (void)entry_ranges_.take(1);
}

std::vector<std::uint8_t> coverage_mask(const std::uint32_t width, const std::uint32_t height, const std::uint8_t* rgba,
                                        const std::uint8_t cutoff, const std::uint32_t size) {
    const auto count = static_cast<std::size_t>(size) * size;
    std::vector<std::uint8_t> mask(count, 0);
    if (!rgba || width == 0 || height == 0 || size == 0) return mask;
    // Each texel's footprint in the source (at least one source texel).
    const auto span = [](const std::uint32_t i, const std::uint32_t from, const std::uint32_t to) {
        auto first = static_cast<std::uint32_t>(static_cast<std::uint64_t>(i) * from / to);
        auto last = static_cast<std::uint32_t>(static_cast<std::uint64_t>(i + 1) * from / to);
        first = (std::min)(first, from - 1);
        last = (std::max)(last, first + 1);
        return std::pair{first, (std::min)(last, from)};
    };
    // The shares in 256ths, and how many texels each share has.
    std::vector<std::uint8_t> share(count);
    std::array<std::size_t, 256> histogram{};
    double solid_share = 0.0; // the source's, over the texels
    for (std::uint32_t y = 0; y < size; ++y) {
        const auto [y0, y1] = span(y, height, size);
        for (std::uint32_t x = 0; x < size; ++x) {
            const auto [x0, x1] = span(x, width, size);
            std::uint32_t solid = 0, all = 0;
            for (auto sy = y0; sy < y1; ++sy)
                for (auto sx = x0; sx < x1; ++sx) {
                    solid += rgba[(static_cast<std::size_t>(sy) * width + sx) * 4 + 3] > cutoff ? 1u : 0u;
                    ++all;
                }
            const double s = static_cast<double>(solid) / all;
            solid_share += s;
            const auto q = static_cast<std::uint8_t>((std::min)(std::lround(s * 255.0), 255L));
            share[static_cast<std::size_t>(y) * size + x] = q;
            ++histogram[q];
        }
    }
    // As many solid as the source has, the highest shares first (a share
    // 0 never: a texel with nothing solid under it stays open).
    const auto wanted = static_cast<std::size_t>(std::lround(solid_share));
    std::size_t taken = 0;
    int lowest = 256;
    while (lowest > 1 && taken < wanted) taken += histogram[static_cast<std::size_t>(--lowest)];
    for (std::size_t i = 0; i < count; ++i) mask[i] = share[i] >= lowest && share[i] > 0 ? 255 : 0;
    return mask;
}

std::optional<std::uint32_t> RayScene::mask_layer(const WGPUDevice device, const std::string& key, const std::uint8_t cutoff,
                                                  const std::uint32_t width, const std::uint32_t height, const std::uint8_t* rgba) {
    ensure_cut_outs(device);
    const auto name = key + '#' + std::to_string(cutoff);
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = mask_layers_.find(name); it != mask_layers_.end()) return it->second;
        if (!mask_texture_ || !rgba || width == 0 || height == 0 || mask_layers_.size() >= max_masks) return std::nullopt;
    }
    // Worked out without the lock: the frame takes it too, and waited there
    // for a loading thread's milliseconds.
    auto alpha = coverage_mask(width, height, rgba, cutoff, mask_size);
    const std::lock_guard lock(mutex_);
    if (const auto it = mask_layers_.find(name); it != mask_layers_.end()) return it->second;
    if (mask_layers_.size() >= max_masks) return std::nullopt;
    const auto layer = static_cast<std::uint32_t>(mask_layers_.size());
    const WGPUTexelCopyTextureInfo target{.texture = mask_texture_, .origin = {.x = 0, .y = 0, .z = layer}};
    const WGPUTexelCopyBufferLayout layout{.bytesPerRow = mask_size, .rowsPerImage = mask_size};
    const WGPUExtent3D extent{.width = mask_size, .height = mask_size, .depthOrArrayLayers = 1};
    const auto queue = wgpuDeviceGetQueue(device);
    wgpuQueueWriteTexture(queue, &target, alpha.data(), alpha.size(), &layout, &extent);
    wgpuQueueRelease(queue);
    if (mask_pixels_.size() <= layer) mask_pixels_.resize(layer + 1);
    mask_pixels_[layer] = std::move(alpha);
    mask_layers_.emplace(name, layer);
    return layer;
}

std::optional<std::uint32_t> RayScene::alpha_layer(const WGPUDevice device, const std::string& key, const std::uint32_t width,
                                                   const std::uint32_t height, const std::uint8_t* rgba) {
    ensure_cut_outs(device);
    const auto name = key + "#alpha";
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = mask_layers_.find(name); it != mask_layers_.end()) return it->second;
        if (!mask_texture_ || !rgba || width == 0 || height == 0 || mask_layers_.size() >= max_masks) return std::nullopt;
    }
    std::vector<std::uint8_t> alpha(static_cast<std::size_t>(mask_size) * mask_size); // without the lock, as mask_layer's
    for (std::uint32_t y = 0; y < mask_size; ++y) {
        const auto y0 = (std::min)(static_cast<std::uint32_t>(static_cast<std::uint64_t>(y) * height / mask_size), height - 1);
        const auto y1 = (std::max)(y0 + 1, (std::min)(static_cast<std::uint32_t>(static_cast<std::uint64_t>(y + 1) * height / mask_size), height));
        for (std::uint32_t x = 0; x < mask_size; ++x) {
            const auto x0 = (std::min)(static_cast<std::uint32_t>(static_cast<std::uint64_t>(x) * width / mask_size), width - 1);
            const auto x1 = (std::max)(x0 + 1, (std::min)(static_cast<std::uint32_t>(static_cast<std::uint64_t>(x + 1) * width / mask_size), width));
            std::uint32_t sum = 0, n = 0;
            for (auto sy = y0; sy < y1; ++sy)
                for (auto sx = x0; sx < x1; ++sx, ++n) sum += rgba[(static_cast<std::size_t>(sy) * width + sx) * 4 + 3];
            alpha[static_cast<std::size_t>(y) * mask_size + x] = static_cast<std::uint8_t>((sum + n / 2) / n);
        }
    }
    const std::lock_guard lock(mutex_);
    if (const auto it = mask_layers_.find(name); it != mask_layers_.end()) return it->second;
    if (mask_layers_.size() >= max_masks) return std::nullopt;
    const auto layer = static_cast<std::uint32_t>(mask_layers_.size());
    const WGPUTexelCopyTextureInfo target{.texture = mask_texture_, .origin = {.x = 0, .y = 0, .z = layer}};
    const WGPUTexelCopyBufferLayout layout{.bytesPerRow = mask_size, .rowsPerImage = mask_size};
    const WGPUExtent3D extent{.width = mask_size, .height = mask_size, .depthOrArrayLayers = 1};
    const auto queue = wgpuDeviceGetQueue(device);
    wgpuQueueWriteTexture(queue, &target, alpha.data(), alpha.size(), &layout, &extent);
    wgpuQueueRelease(queue);
    mask_layers_.emplace(name, layer);
    return layer;
}

std::vector<std::uint8_t> RayScene::mask_pixels(const std::uint32_t layer) {
    const std::lock_guard lock(mutex_);
    return layer < mask_pixels_.size() ? mask_pixels_[layer] : std::vector<std::uint8_t>{};
}

bool RayScene::opacity_micromaps(const WGPUDevice device) {
    if (opacity_micromaps_ < 0) {
        const char* off = std::getenv("OPENRTS_OMM");
        opacity_micromaps_ = device && !(off && off[0] == '0') && wgpuDeviceSupportsOpacityMicromaps(device) ? 1 : 0;
        // In the log (std::cout: the console takes its lines, not printf's).
        std::cout << (opacity_micromaps_ ? ui::tr("ray shadows: opacity micromaps on") : ui::tr("ray shadows: opacity micromaps off"))
                  << std::endl;
    }
    return opacity_micromaps_ == 1;
}

namespace {

// `count` items of `bytes` each into `buffer`, at a range taken from `ranges`;
// no room: `full` (a trf with the items in use) in the log, once (`told`).
std::optional<std::uint32_t> put(const WGPUDevice device, const WGPUBuffer buffer, RangeList& ranges, const void* data,
                                 const std::size_t count, const std::size_t bytes, const char* full = nullptr, bool* told = nullptr) {
    if (!buffer || count == 0 || count > 0xFFFFFFFFu) return std::nullopt;
    const auto first = ranges.take(static_cast<std::uint32_t>(count));
    if (!first) {
        if (full && told && !*told) {
            *told = true;
            std::cout << ui::trf(full, ranges.used()) << std::endl;
        }
        return std::nullopt;
    }
    const auto queue = wgpuDeviceGetQueue(device);
    wgpuQueueWriteBuffer(queue, buffer, static_cast<std::uint64_t>(*first) * bytes, data, count * bytes);
    wgpuQueueRelease(queue);
    return first;
}

} // namespace

std::optional<std::uint32_t> RayScene::add_uvs(const WGPUDevice device, const float* uv, const std::size_t count) {
    ensure_cut_outs(device);
    const std::lock_guard lock(mutex_);
    return put(device, uv_buffer_, uv_ranges_, uv, count, 8);
}

std::optional<std::uint32_t> RayScene::add_entries(const WGPUDevice device, const std::uint32_t* entries, const std::size_t count) {
    ensure_cut_outs(device);
    const std::lock_guard lock(mutex_);
    static bool told = false;
    return put(device, table_buffer_, entry_ranges_, entries, count, entry_words * 4,
               "rays: no room for more geometries' entries (%u in use); the rest opaque, their surfaces not known", &told);
}

std::optional<std::uint32_t> RayScene::add_normals(const WGPUDevice device, const std::uint32_t* normals, const std::size_t count) {
    ensure_cut_outs(device);
    const std::lock_guard lock(mutex_);
    static bool told = false;
    return put(device, normal_buffer_, normal_ranges_, normals, count, 4,
               "rays: no room for more surfaces' normals (%u in use); the rest without theirs", &told);
}

std::optional<std::uint32_t> RayScene::add_materials(const WGPUDevice device, const std::uint32_t* materials, const std::size_t count) {
    ensure_cut_outs(device);
    const std::lock_guard lock(mutex_);
    static bool told = false;
    return put(device, material_buffer_, material_ranges_, materials, count, 16,
               "rays: no room for more surfaces' materials (%u in use); the rest without theirs", &told);
}

RayScene::TableUse RayScene::table_use() const {
    const std::lock_guard lock(mutex_);
    return {uv_ranges_.used(), entry_ranges_.used(), normal_ranges_.used(), material_ranges_.used()};
}

void RayScene::release_uvs(const std::uint32_t first, const std::uint32_t count) {
    const std::lock_guard lock(mutex_);
    uv_ranges_.give_back(first, count);
}

void RayScene::release_entries(const std::uint32_t first, const std::uint32_t count) {
    // Entry 0 is everyone's (opaque, nothing known).
    if (first == 0) return;
    const std::lock_guard lock(mutex_);
    entry_ranges_.give_back(first, count);
}

void RayScene::release_normals(const std::uint32_t first, const std::uint32_t count) {
    const std::lock_guard lock(mutex_);
    normal_ranges_.give_back(first, count);
}

void RayScene::release_materials(const std::uint32_t first, const std::uint32_t count) {
    const std::lock_guard lock(mutex_);
    material_ranges_.give_back(first, count);
}

glm::vec3 RayScene::texture_mean(const std::string& key, const std::uint8_t cutoff, const std::uint32_t width, const std::uint32_t height,
                                 const std::uint8_t* rgba) {
    const auto name = key + '#' + std::to_string(cutoff);
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = texture_means_.find(name); it != texture_means_.end()) return it->second;
    }
    const auto mean = linear_mean(width, height, rgba, cutoff);
    const std::lock_guard lock(mutex_);
    texture_means_[name] = mean;
    return mean;
}

void RayScene::add(const WGPUBlas blas, const glm::mat4& m, const std::uint32_t custom, const std::uint32_t owner, const std::uint32_t mask) {
    if (!instances_ || !blas || count_ >= max_instances) return;
    if (count_ < owners_.size()) owners_[count_] = owner;
    auto& instance = instances_[count_++];
    instance.blas = blas;
    // Row-major 3x4: rows of the matrix's upper three.
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 4; ++column) instance.transform[row * 4 + column] = m[column][row];
    }
    instance.customData = custom & 0xFFFFFFu;
    instance.mask = static_cast<decltype(instance.mask)>(mask);
}

void RayScene::build(const WGPUDevice device, const WGPUBlasBuildEntry* blas, const std::size_t blas_count) {
    if (!tlas(device)) return;
    // No effect casts rays: the groups that hold it want a scene built, not
    // one built anew. Every frame it was a command buffer and a submission
    // of their own for nothing.
    if (!ray_scene_wanted() && built_empty_ && blas_count == 0 && count_ == 0) return;
    for (const auto& [_, adder] : adders_) adder(*this);
    const WGPUTlasBuildEntry entry{.tlas = tlas_, .instanceCount = count_, .instances = instances_};
    if (owner_buffer_ && count_ > 0) {
        const auto owners_queue = wgpuDeviceGetQueue(device);
        wgpuQueueWriteBuffer(owners_queue, owner_buffer_, 0, owners_.data(), static_cast<std::size_t>(count_) * 4);
        wgpuQueueRelease(owners_queue);
    }
    const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    wgpuCommandEncoderBuildAccelerationStructures(encoder, blas_count, blas, 1, &entry);
    const auto commands = finish_commands(encoder);
    const auto queue = wgpuDeviceGetQueue(device);
    if (commands) wgpuQueueSubmit(queue, 1, &commands);
    wgpuQueueRelease(queue);
    if (commands) wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
    built_empty_ = commands != nullptr && count_ == 0;
    count_ = 0;
}

void RayScene::set_adder(const void* owner, std::function<void(RayScene&)> adder) { adders_[owner] = std::move(adder); }

void RayScene::remove_adder(const void* owner) { adders_.erase(owner); }

void RayScene::build_blas(const WGPUDevice device, const WGPUBlasBuildEntry& blas) {
    if (!device) return;
    const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    wgpuCommandEncoderBuildAccelerationStructures(encoder, 1, &blas, 0, nullptr);
    const auto commands = finish_commands(encoder);
    const auto queue = wgpuDeviceGetQueue(device);
    if (commands) wgpuQueueSubmit(queue, 1, &commands);
    wgpuQueueRelease(queue);
    if (commands) wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
}
#endif

} // namespace openrts::renderer::detail
