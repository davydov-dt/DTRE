// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Ray-traced sun shadows (docs/ray-tracing.md): with openRTS's wgpu-native
// (OPENRTS_HAS_RAY_QUERY) on a GPU with ray queries, the models' opaque
// primitives in a TLAS built every frame (ModelRenderer::prepare), bound in
// the scene effects' group (binding 14) and traced towards the sun from each
// lit pixel (common/ray_shadow). Without them all of this is idle and the
// shaders take a stub.

#include <cstdint>
#include <optional>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <array>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <webgpu/webgpu.h>

#ifdef OPENRTS_HAS_RAY_QUERY
#include <webgpu/wgpu.h>
#endif

namespace openrts::renderer {

// The device has ray queries (set as it is made, before any pipeline).
inline bool& ray_queries() {
    static bool on = false;
    return on;
}

// Ray queries on a software adapter too (the CPU drawing). Off: rays are far
// too slow there, and Windows' older software Direct3D 12 divides by zero
// building a scene with nothing in it, which the first frame does even with
// the rays off (the build server, 2026-12-26; not 10.0.26100.10248's). The
// rays' own tests, whose scenes are not empty, set it before the device.
inline bool& software_ray_queries() {
    static bool on = false;
    return on;
}

// The setting this frame: shadows by rays (SceneEffectSettings::ray_shadows,
// taken by SceneEffects::begin_frame).
inline bool& ray_shadows_wanted() {
    static bool on = false;
    return on;
}

// The ray scene is built this frame: for the shadows by rays or the sky seen
// by rays (SceneEffectSettings::ray_sky), taken by SceneEffects::begin_frame.
inline bool& ray_scene_wanted() {
    static bool on = false;
    return on;
}

namespace detail {

// A cut-out's alpha at `size` a side for the rays, as 0 (light by) or 255
// (solid) against its cut-off (formats::cutoff_byte: a texel solid with its
// alpha over it). Each texel's share of its source texels solid, then as
// many texels solid as the source has (the shares highest first): a thin
// bar or twig of a large texture stays, small holes stay open, where the
// nearest texel dropped or filled them by chance.
[[nodiscard]] std::vector<std::uint8_t> coverage_mask(std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba,
                                                      std::uint8_t cutoff, std::uint32_t size);

// The shadow shader piece to add with common/effects_main: the real one with
// ray queries, else the stub.
[[nodiscard]] const char* ray_shadow_code();

// What a ray meets, its surface (2026-12-08, docs/ray-tracing.md "The
// surface a ray meets"): its triangle's normal packed (octahedral, two
// 16-bit snorms: WGSL's unpack2x16snorm, x in the low half).
[[nodiscard]] std::uint32_t pack_hit_normal(const glm::vec3& normal);
[[nodiscard]] glm::vec3 unpack_hit_normal(std::uint32_t packed);
// A surface's material as the rays read it (effects/ray_hit): its albedo
// and the light it gives of its own (linear, as the main pass draws them,
// before the exposure), f16 each: (albedo r g, albedo b emission r,
// emission g b, 0).
[[nodiscard]] std::array<std::uint32_t, 4> pack_hit_material(const glm::vec3& albedo, const glm::vec3& emission);
// An sRGB texture's mean in linear light (up to 256 x 256 texels read,
// evenly over it); with `cutoff` (an 8-bit alpha, formats::alpha_passes)
// only its texels over it, a cut-out's holes not in it. None over it: 0.
[[nodiscard]] glm::vec3 linear_mean(std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba, std::uint8_t cutoff = 0);

// Free ranges of [0, capacity), first fit (the ray scene's tables: a
// model's or a tile's, given back when it goes).
class RangeList {
public:
    explicit RangeList(std::uint32_t capacity);
    [[nodiscard]] std::optional<std::uint32_t> take(std::uint32_t count);
    void give_back(std::uint32_t first, std::uint32_t count);
    [[nodiscard]] std::uint32_t used() const noexcept { return used_; }

private:
    std::map<std::uint32_t, std::uint32_t> free_; // first -> count
    std::uint32_t used_ = 0;
};

#ifdef OPENRTS_HAS_RAY_QUERY
// The frame's TLAS, one per program (the device's first use makes it).
class RayScene {
public:
    static constexpr std::uint32_t max_instances = 1u << 16;
    [[nodiscard]] static RayScene& get();
    [[nodiscard]] WGPUTlas tlas(WGPUDevice device);
    // An instance of `blas` placed by `transform` (world from the BLAS's own),
    // in the next build.
    // `custom`: its first entry in the cut-outs' table (0: every geometry
    // opaque, the table's first entry).
    // `mask`: which rays see it (effects/ray_common): bit 0 the shadows' and
    // the sky's light's; without it the reflections' and the light thrown
    // back's alone.
    static constexpr std::uint32_t seen_by_all = 0xFF, not_by_shadows = 0xFE;
    void add(WGPUBlas blas, const glm::mat4& transform, std::uint32_t custom = 0, std::uint32_t owner = 0, std::uint32_t mask = seen_by_all);
    // Each instance's owner (ModelRenderer::set_owner, 0 none) by its index,
    // written at each build: a lamp's ray lets its own model by
    // (lamp_skips_own_model, as its shadow map draws it without).
    [[nodiscard]] WGPUBuffer owners() const noexcept { return owner_buffer_; }

    // The cut-outs (a texture's alpha read by the rays, effects/ray_shadow):
    // each cut-out texture's alpha as a layer of one array (mask_size a
    // side), each cut-out geometry's triangles' UVs in one buffer, and a
    // table of (its UVs' first, its layer | its cut-off << 16 | its kind <<
    // 24, its transmission's RGB 8 bits each, 0) by geometry (the cut-off
    // formats::cutoff_byte's: a texel casts with its alpha over it; kind 0
    // a mask, 1 transmission: the layer its alpha as it is), an instance's
    // geometries from its custom data on; opaque: layer opaque_layer.
    // 256 layers: the device's array limit (a Novokuznetsk view alone had
    // 235 cut-outs, 2026-11-29); one without a layer is out of the rays,
    // the untraced cascades (scene_effects) cast its shadow.
    static constexpr std::uint32_t mask_size = 512, max_masks = 256;
    static constexpr std::uint32_t max_uvs = 4u << 20, max_entries = 1u << 18;
    static constexpr std::uint32_t opaque_layer = 0xFFFFFFFFu;
    // The texture `key`'s layer for the cut-off `cutoff` (made from its RGBA8
    // pixels the first time, coverage_mask: one layer a texture and cut-off);
    // none when the array is full.
    [[nodiscard]] std::optional<std::uint32_t> mask_layer(WGPUDevice device, const std::string& key, std::uint8_t cutoff,
                                                          std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba);
    // The texture `key`'s alpha as it is (each mask texel its source
    // texels' mean), for a transmission's layer.
    [[nodiscard]] std::optional<std::uint32_t> alpha_layer(WGPUDevice device, const std::string& key, std::uint32_t width,
                                                           std::uint32_t height, const std::uint8_t* rgba);
    //
    // An entry's second four words, the surface a ray meets (effects/ray_hit;
    // none: not known): its triangles' normals' first in normals() (one a
    // triangle, pack_hit_normal, in the BLAS's own space), its material's
    // first in materials() (pack_hit_material), the triangles a material
    // has (0: one for all; the terrain's: a patch's), 0.
    static constexpr std::size_t entry_words = 8;
    static constexpr std::uint32_t none = 0xFFFFFFFFu;
    static constexpr std::uint32_t max_normals = 8u << 20, max_materials = 1u << 18;
    // `count` UVs (u, v pairs) in the buffer: the first's index; none when full.
    [[nodiscard]] std::optional<std::uint32_t> add_uvs(WGPUDevice device, const float* uv, std::size_t count);
    // Table entries (entry_words each) in a row: the first's index; none when full.
    [[nodiscard]] std::optional<std::uint32_t> add_entries(WGPUDevice device, const std::uint32_t* entries, std::size_t count);
    // `count` packed normals, materials (4 words each): the first's index; none when full.
    [[nodiscard]] std::optional<std::uint32_t> add_normals(WGPUDevice device, const std::uint32_t* normals, std::size_t count);
    [[nodiscard]] std::optional<std::uint32_t> add_materials(WGPUDevice device, const std::uint32_t* materials, std::size_t count);
    // Given back when what holds them goes (after the GPU is done with it:
    // ModelRenderer's retired models; a queue write to a range taken again
    // comes after the frames already submitted).
    void release_uvs(std::uint32_t first, std::uint32_t count);
    void release_entries(std::uint32_t first, std::uint32_t count);
    void release_normals(std::uint32_t first, std::uint32_t count);
    void release_materials(std::uint32_t first, std::uint32_t count);
    // How much of the tables is taken (a capture's report: the room left).
    struct TableUse {
        std::uint32_t uvs = 0, entries = 0, normals = 0, materials = 0;
    };
    [[nodiscard]] TableUse table_use() const;
    // A texture's linear_mean, kept by its key and cut-off (models share them).
    [[nodiscard]] glm::vec3 texture_mean(const std::string& key, std::uint8_t cutoff, std::uint32_t width, std::uint32_t height,
                                         const std::uint8_t* rgba);
    // A mask layer's pixels (mask_size a side, 0 or 255; coverage_mask), for
    // its opacity micromaps (opacity_micromap.hpp); empty for a transmission's.
    [[nodiscard]] std::vector<std::uint8_t> mask_pixels(std::uint32_t layer);
    // Whether the device makes opacity micromaps (the fork of wgpu-native;
    // OPENRTS_OMM=0: not used).
    [[nodiscard]] bool opacity_micromaps(WGPUDevice device);
    [[nodiscard]] WGPUTextureView masks() const noexcept { return mask_view_; }
    [[nodiscard]] WGPUBuffer uvs() const noexcept { return uv_buffer_; }
    [[nodiscard]] WGPUBuffer table() const noexcept { return table_buffer_; }
    [[nodiscard]] WGPUBuffer normals() const noexcept { return normal_buffer_; }
    [[nodiscard]] WGPUBuffer materials() const noexcept { return material_buffer_; }
    // Builds the BLAS given (pending first-builds) and the TLAS of the
    // instances added since the last build, on its own command buffer. While
    // no effect casts rays (ray_scene_wanted) it is built empty once.
    void build(WGPUDevice device, const WGPUBlasBuildEntry* blas, std::size_t blas_count);
    // A BLAS built now, alone (the terrain's tiles as they come).
    void build_blas(WGPUDevice device, const WGPUBlasBuildEntry& blas);
    // Called at each build, before the TLAS: what stays in the scene between
    // frames adds itself as it is then (the terrain's tiles: one unloaded
    // since a frame's add would leave a dropped BLAS in the build).
    void set_adder(const void* owner, std::function<void(RayScene&)> adder);
    void remove_adder(const void* owner);
    [[nodiscard]] std::uint32_t instance_count() const noexcept { return count_; }

private:
    WGPUTlas tlas_ = nullptr;
    WGPUTlasInstance* instances_ = nullptr;
    std::uint32_t count_ = 0;
    bool built_empty_ = false; // the last build, with nothing in it
    std::map<const void*, std::function<void(RayScene&)>> adders_;
    void ensure_cut_outs(WGPUDevice device);
    mutable std::mutex mutex_; // the cut-outs: models load on several threads
    WGPUTexture mask_texture_ = nullptr;
    WGPUTextureView mask_view_ = nullptr;
    WGPUBuffer uv_buffer_ = nullptr, table_buffer_ = nullptr, owner_buffer_ = nullptr;
    WGPUBuffer normal_buffer_ = nullptr, material_buffer_ = nullptr;
    std::vector<std::uint32_t> owners_;
    std::unordered_map<std::string, std::uint32_t> mask_layers_;
    std::unordered_map<std::string, glm::vec3> texture_means_;
    std::vector<std::vector<std::uint8_t>> mask_pixels_;
    int opacity_micromaps_ = -1; // -1 not asked yet
    RangeList uv_ranges_{max_uvs}, entry_ranges_{max_entries}, normal_ranges_{max_normals}, material_ranges_{max_materials};
};
#endif

} // namespace detail
} // namespace openrts::renderer
