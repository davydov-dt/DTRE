// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <mutex>
#include <openrts/assets/texture.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <openrts/renderer/renderer_capabilities.hpp>
#include <openrts/renderer/gpu_work.hpp>
#include <openrts/renderer/benchmark_overrides.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/bc7.hpp>
#include <openrts/renderer/video_memory.hpp>
#include <chrono>

#include <openrts/core/load_budget.hpp>
#include <openrts/core/profile.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/pbr.hpp>
#include <openrts/ui/text.hpp>
#include <algorithm>
#include <atomic>
#include <array>
#include <bit>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <functional>
#include <set>
#include <span>
#include <sstream>
#include <unordered_map>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/shape_animation.hpp>
#include <openrts/renderer/gpu_retire_queue.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/rts_material.hpp>
#include <openrts/renderer/webgpu_texture.hpp>
#include <openrts/renderer/opacity_micromap.hpp>
#include <openrts/anim/pose.hpp>
#include <openrts/renderer/thin_wires.hpp>

#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include <openrts/renderer/ray_scene.hpp>
#include <openrts/renderer/task_pool.hpp>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/packing.hpp>
#include <glm/vector_relational.hpp>

#include <openrts/renderer/still_runs.hpp>
#include "catenary_shape.hpp"
#include "draw_groups.hpp"
#include "rts_light_shapes.hpp"
#include <webgpu/wgpu.h>
#include "shader_code.hpp"
#include "shader_loops.hpp"

namespace openrts::renderer {
namespace {

// Matches the RTS vertex attributes position, normal, uv, colour1, colour2.
// Colours keep the raw 0xAARRGGBB value; RTS feeds those four little-endian
// bytes as an unnormalised ubyte4 and divides by 255 in the shader.
struct GpuVertex {
    float position[3];
    float normal[3];
    float uv[2];
    std::uint32_t colour1;
    std::uint32_t colour2;
};
// A normal-mapped model's or one with a second UV set's own (the
// experimental path's second vertex buffer): the MikkTSpace tangent (xyz, w
// the bitangent's sign; snorm16) and the second UV set (the first's again
// without one).
struct GpuExtra {
    std::int16_t tangent[4]{};
    float uv2[2]{};
};
static_assert(sizeof(GpuExtra) == 16);

// Constants of one shape primitive, fixed for the model generation: its
// shape matrix (rest pose) and material. One 336-byte slot per primitive in
// the model's material buffer.
// The light material of a draw RTS draws unlit at night (its shape has the
// night bit, rts1.exe 0x4B042C): unlit in both paths (it is not an MSTS
// index).
constexpr std::int32_t night_texture_material = -16;

struct MaterialUniform {
    glm::mat4 local;
    glm::mat4 local_normal; // transpose(inverse(local))
    std::int32_t light_material;
    std::int32_t named_shader;
    std::int32_t matrix_index; // into an animated instance's locals, -1: none
    float lod_bias;
    // What the surface is for the light (SurfaceMaterial, renderer/pbr.hpp):
    // roughness, metallic, a dielectric's F0, its specular factor.
    float surface[4];
    // openRTS's material (PBR stage 4, formats/material.hpp): the base
    // colour's factor (linear), the emission (rgb: factor times strength,
    // linear; w 1: an emissive map, 2: the night's picture, x how dark its
    // walls are, night_glow.hpp), the maps (x the occlusion map's
    // strength, y the normal map's, z 1: an ORM map, w 1: a normal map with
    // tangents).
    float base_color[4];
    float emissive[4];
    float maps[4];
    // The height map's relief (parallax): x its depth (m), y 1: a height
    // map, z the map's level the model's surface lies at (0..1); w the
    // axes its UVs keep inside the image (1 U, 2 V: keep_inside).
    float height[4];
    // x the primitive's second largest extent (m, its box in the model), z 1: a label laid over a surface (mark_labels: no raindrops):
    // a window's glass is large, a gauge's and its needle small.
    float extent[4];
    // A cut-out's (alpha test): x 1 it takes the scene's light as an opaque
    // surface does (the sky seen by rays, the light thrown back; its texture
    // keeps formats::cut_out_lit_as_solid of its triangles or more), 0 not
    // (foliage); y the share kept (formats::kept_inside). 1, 1 for the rest.
    float cut_out[2];
    // Its alpha's factor in mipmap levels 1 to 8 (formats::mip_cut_factors),
    // a byte each from the lowest: 255 not lowered (the far raise,
    // model/interface.wgsl mip_alpha).
    std::uint32_t mip_cut[2];
    // The material's mask layers (formats::MaskLayer, pbr-materials.md):
    // each one's colour (rgb, linear) and strength (w).
    float layers[4][4];
    // x the layers' roughness, y their metallic (a byte a layer, the first
    // lowest), z their flags (a byte a layer: bits 0-1 the mask's channel, 2
    // a colour, 3 a roughness, 4 a metallic, 5 the colour multiplied), w the
    // layers' count (bits 0-3, 0: no mask) and the maps' UV sets (bit 8 the
    // ORM's second, 9 the normal map's, 10 the emission's, 11 the height's,
    // 12 the snow's, 13 the mask's).
    std::uint32_t layer_data[4];
};
// The model's draws one after another in a storage buffer (WGSL array<Draw>,
// stride 336): a binding serves every draw of the model with its texture.
constexpr std::uint64_t material_stride = sizeof(MaterialUniform);
static_assert(sizeof(MaterialUniform) == 336);

// One instance of one draw call: the instance and the primitive it draws (its
// slot in the model's draws). A multi-draw call covers several primitives of
// a model, so each id names its own.
struct IdEntry {
    std::uint32_t instance;
    std::uint32_t draw;
};

// DrawIndexedIndirect arguments (the indirect buffer, one per primitive drawn).
struct IndirectDraw {
    std::uint32_t index_count;
    std::uint32_t instance_count;
    std::uint32_t first_index;
    std::int32_t base_vertex;
    std::uint32_t first_instance;
};
static_assert(sizeof(IndirectDraw) == 20);

// One drawn model instance per frame. The normal matrix is
// transpose(inverse(transform)), as the RTS shader computes it; the shader
// combines both with the primitive's local matrices.
struct GpuInstance {
    glm::mat4 transform;
    glm::mat4 normal;
    std::int32_t locals; // first animated local of this instance, -1: rest pose
    std::int32_t ring;   // its ring of further lights (LightRings::ring_for)
    // Bits: 1 a decal on the ground (a transfer), drawn a hair nearer
    // (vs_main); 2 a train's (set_train: its alpha test at its cut when the
    // trains keep it, set_stochastic_alpha).
    std::int32_t flags;
    // Through a portal (ModelRenderer::set_portal): +k only through portal
    // k - 1, -k all but through it, 0 none.
    std::int32_t portal;
};
static_assert(sizeof(GpuInstance) == 144);

// Animated shape matrix of an instance (node world matrix within the shape).
struct GpuLocal {
    glm::mat4 matrix;
    glm::mat4 normal;
};

using detail::GpuLight;

// The further lights: LightRings, nine a ring (RTS Shader.NumLights 10, the sun first).
constexpr std::size_t ring_lights = LightRings::count * LightRings::capacity;
static_assert(max_interior_lights == 64, "the shaders' Frame.interior holds 64 (shaders/model/interface.wgsl, the loops)");

struct FrameUniform {
    GpuLight lights[1]; // the sun
    GpuLight rings[ring_lights];
    std::int32_t ring_counts[12]; // lights in each ring
    GpuLight interior[max_interior_lights];
    float fog_colour[4];
    float fog_distance[4]; // x: start, y: end (<= 0 disables), z: interior lamps
    glm::mat4 view_projection;
    float eye[4]; // camera position (experimental path: view vector)
    float shading[4]; // x: night_ambient_scale(), y: unused, z: 1 the frame is linear (frame_encoding()), w: 1 PBR (frame_pbr())
    float fog_sun[4];            // xy: the sun's way along the ground (0: no ring), zw: the eye's x, z
    float fog_ring[FogRing::count][4]; // the horizon's colour at each fog_ring_angle (display)
    // ModelPortal: centre, (across, half), (up, half), (eye) as columns.
    glm::mat4 portals[max_portals];
    glm::vec4 portal_doors[max_portals]; // far_door, near_door, door_half_across, door_half_up
    // ModelRoom: world -> the room, its box (lower.w 1: there is one).
    glm::mat4 room;
    float room_lower[4];
    float room_upper[4];
    // ModelRainGlass: x amount, y time, z speed, w since; the grid's x0 y0
    // x1 y1; x the front's sign, y 1 a grid; each cell's wipe, four a vec4.
    float rain[4];
    float rain_grid[4];
    float rain_front[4];
    float rain_side[4]; // xy the side drops' run (m), zw their way now
    float frost[4];     // x the ice on the cab's glass (0..1)
    float snow_cover[4]; // x how much of the snow maps' snow lies (0..1); y the snow's run up the front glass, zw along the side windows (m)
    // x 1: an alpha test's edge by noise (set_stochastic_alpha), 2: not the
    // trains' (except_trains); y the frame's number for the noise; z the
    // textures' LOD bias; w the thin wires' half width per metre (set_thin_wires).
    float temporal[4];
    float rain_wiped[rain_grid_columns * rain_grid_rows];
    // view_projection from the eye (placement() in model/interface.wgsl:
    // the vertices taken from the eye in float32).
    glm::mat4 view_projection_eye;
    // A script mod's colours of an instance (set_material; the instance's
    // flags bits 8-15 its slot + 1): the tint's r g, b and the emission's
    // r, g b as half floats.
    std::uint32_t mod_materials[mod_material_slots][4];
};
// WebGPU's least maxUniformBufferBindingSize.
static_assert(sizeof(FrameUniform) <= 65536);

[[nodiscard]] glm::vec3 to_vec3(const float (&values)[3]) {
    return {values[0], values[1], values[2]};
}

// MSTS stores a 3x3 rotation followed by a translation for row vectors
// (v' = v * M): each stored row is the image of one basis axis, which is a
// column of the equivalent column-vector matrix.
[[nodiscard]] glm::mat4 shape_matrix(const formats::ShapeMatrix& shape) {
    const auto& v = shape.values;
    glm::mat4 result{1.0f};
    result[0] = glm::vec4{v[0], v[1], v[2], 0.0f};
    result[1] = glm::vec4{v[3], v[4], v[5], 0.0f};
    result[2] = glm::vec4{v[6], v[7], v[8], 0.0f};
    result[3] = glm::vec4{v[9], v[10], v[11], 1.0f};
    return result;
}

// Accumulates the matrix chain from `index` up to the hierarchy root. The visit
// counter guards against cyclic hierarchies in malformed shapes.
[[nodiscard]] glm::mat4 world_matrix(const assets::Model& model, std::int32_t index) {
    glm::mat4 result{1.0f};
    std::size_t visited = 0;
    while (index >= 0 && static_cast<std::size_t>(index) < model.nodes.size()
           && visited++ <= model.nodes.size()) {
        result = shape_matrix(model.nodes[index]) * result;
        index = model.parents[index];
    }
    return result;
}

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

void copy_vec4(float (&target)[4], const glm::vec4& value) {
    target[0] = value.x;
    target[1] = value.y;
    target[2] = value.z;
    target[3] = value.w;
}

// FogRing into a frame uniform's fog_sun and fog_ring (shaders/common/fog_ring.wgsl).
template <class Uniform>
void fill_fog_ring(Uniform& uniform, const FogRing& ring, const glm::vec3& eye) {
    uniform.fog_sun[0] = ring.on ? ring.sun.x : 0.0f;
    uniform.fog_sun[1] = ring.on ? ring.sun.y : 0.0f;
    uniform.fog_sun[2] = eye.x;
    uniform.fog_sun[3] = eye.z;
    for (std::size_t i = 0; i < FogRing::count; ++i) {
        uniform.fog_ring[i][0] = ring.colours[i].x;
        uniform.fog_ring[i][1] = ring.colours[i].y;
        uniform.fog_ring[i][2] = ring.colours[i].z;
        uniform.fog_ring[i][3] = 1.0f;
    }
}

// A view-projection applied to positions taken from `reference` (in
// double: its translation is where the large numbers cancel).
[[nodiscard]] glm::mat4 from_reference(const glm::mat4& view_projection, const glm::vec3& reference) {
    glm::dmat4 m{view_projection};
    m[3] += m[0] * static_cast<double>(reference.x) + m[1] * static_cast<double>(reference.y) + m[2] * static_cast<double>(reference.z);
    return glm::mat4{m};
}

[[nodiscard]] FrameUniform frame_uniform(const ModelLighting& lighting, const glm::mat4& view_projection,
                                         const glm::vec3& eye) {
    FrameUniform result{};
    result.view_projection = view_projection;
    result.view_projection_eye = from_reference(view_projection, eye);
    result.eye[0] = eye.x;
    result.eye[1] = eye.y;
    result.eye[2] = eye.z;
    result.eye[3] = 1.0f;
    auto& sun = result.lights[0];
    copy_vec4(sun.diffuse, lighting.sun_diffuse);
    copy_vec4(sun.ambient, lighting.sun_ambient + lighting.flash);
    sun.direction[0] = lighting.sun_direction.x;
    sun.direction[1] = lighting.sun_direction.y;
    sun.direction[2] = lighting.sun_direction.z;
    for (std::size_t k = 0; k < LightRings::count; ++k) {
        const auto& ring = lighting.light_rings.lights[k];
        const auto n = (std::min)(ring.size(), LightRings::capacity);
        result.ring_counts[k] = static_cast<std::int32_t>(n);
        for (std::size_t i = 0; i < n; ++i) detail::pack_light(result.rings[k * LightRings::capacity + i], ring[i]);
    }
    sun.type[0] = static_cast<float>(result.ring_counts[0]);
    const auto interior = (std::min)(lighting.interior_lights.size(), max_interior_lights);
    result.fog_distance[2] = static_cast<float>(interior);
    for (std::size_t i = 0; i < interior; ++i) detail::pack_light(result.interior[i], lighting.interior_lights[i]);
    copy_vec4(result.fog_colour, lighting.fog_colour);
    result.fog_distance[0] = lighting.fog_start;
    result.fog_distance[1] = lighting.fog_end;
    result.fog_distance[3] = physical_light_falloff() ? 1.0f : 0.0f;
    result.shading[0] = night_ambient_scale();
    result.shading[2] = frame_linear() ? 1.0f : 0.0f;
    result.shading[3] = frame_pbr() ? 1.0f : 0.0f;
    fill_fog_ring(result, lighting.fog_ring, eye);
    for (std::size_t i = 0; i < (std::min)(lighting.portals.size(), max_portals); ++i) {
        const auto& p = lighting.portals[i];
        result.portals[i] = glm::mat4{glm::vec4{p.centre, p.far_cut}, glm::vec4{p.across, p.half_across}, glm::vec4{p.up, p.half_up},
                                      glm::vec4{eye, p.near_cut}};
        result.portal_doors[i] = glm::vec4{p.far_door, p.near_door, p.door_half_across, p.door_half_up};
    }
    result.room = lighting.room ? lighting.room->to_room : glm::mat4{1.0f};
    if (lighting.room) {
        for (int i = 0; i < 3; ++i) {
            result.room_lower[i] = lighting.room->lower[i];
            result.room_upper[i] = lighting.room->upper[i];
        }
        result.room_lower[3] = 1.0f;
    }
    if (lighting.room && lighting.rain && lighting.rain->amount > 0.0f) {
        const auto& r = *lighting.rain;
        result.rain[0] = r.amount;
        result.rain[1] = r.time;
        result.rain[2] = r.speed;
        result.rain[3] = r.since;
        result.rain_grid[0] = r.x0;
        result.rain_grid[1] = r.y0;
        result.rain_grid[2] = r.x1;
        result.rain_grid[3] = r.y1;
        result.rain_front[0] = r.front;
        result.rain_front[1] = r.wiped_glass ? 1.0f : 0.0f;
        result.rain_front[2] = r.snow ? 1.0f : 0.0f;
        result.rain_front[3] = r.flow;
        result.rain_side[0] = r.side_x;
        result.rain_side[1] = r.side_y;
        result.rain_side[2] = r.side_dir_x;
        result.rain_side[3] = r.side_dir_y;
        result.frost[0] = std::clamp(r.frost, 0.0f, 1.0f);
        for (std::size_t i = 0; i < r.wiped.size(); ++i) result.rain_wiped[i] = r.wiped[i];
    }
    result.snow_cover[0] = std::clamp(lighting.snow_cover, 0.0f, 1.0f);
    if (lighting.rain) {
        result.snow_cover[1] = lighting.rain->snow_flow;
        result.snow_cover[2] = lighting.rain->snow_side_x;
        result.snow_cover[3] = lighting.rain->snow_side_y;
    }
    return result;
}

[[nodiscard]] WGPUBindGroupLayout create_material_layout(const WGPUDevice device) {
    std::array<WGPUBindGroupLayoutEntry, 9> entries{};
    // openRTS's material maps (ORM, normal, emissive, height, snow, mask).
    for (std::uint32_t i = 3; i < 9; ++i) {
        entries[i].binding = i;
        entries[i].visibility = WGPUShaderStage_Fragment;
        entries[i].texture.sampleType = WGPUTextureSampleType_Float;
        entries[i].texture.viewDimension = WGPUTextureViewDimension_2D;
    }
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Fragment;
    entries[0].texture.sampleType = WGPUTextureSampleType_Float;
    entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Fragment;
    entries[1].sampler.type = WGPUSamplerBindingType_Filtering;
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[2].buffer.minBindingSize = sizeof(MaterialUniform);

    const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
    return wgpuDeviceCreateBindGroupLayout(device, &descriptor);
}

[[nodiscard]] WGPUBindGroupLayout create_frame_layout(const WGPUDevice device) {
    std::array<WGPUBindGroupLayoutEntry, 4> entries{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[0].buffer.minBindingSize = sizeof(FrameUniform);
    const std::array<std::uint64_t, 3> storage_sizes{sizeof(GpuInstance), sizeof(IdEntry), sizeof(GpuLocal)};
    for (std::uint32_t i = 0; i < storage_sizes.size(); ++i) {
        entries[i + 1].binding = i + 1;
        entries[i + 1].visibility = WGPUShaderStage_Vertex;
        entries[i + 1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        entries[i + 1].buffer.minBindingSize = storage_sizes[i];
    }

    const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
    return wgpuDeviceCreateBindGroupLayout(device, &descriptor);
}

[[nodiscard]] WGPUSampler create_sampler(const WGPUDevice device, const rts::TextureFilter filter) {
    using rts::TextureFilter;
    // RTS sets GL_TEXTURE_MIN_FILTER and _MAG_FILTER to the same value; GL rejects
    // mipmapped values for magnification, which then stays linear.
    // GL_LINEAR and GL_NEAREST do not mipmap: only the base level is read.
    auto mag = WGPUFilterMode_Linear;
    auto min = WGPUFilterMode_Linear;
    auto mip = WGPUMipmapFilterMode_Linear;
    float lod_max = 32.0f;
    switch (filter) {
    case TextureFilter::nearest:
        mag = min = WGPUFilterMode_Nearest;
        mip = WGPUMipmapFilterMode_Nearest;
        lod_max = 0.0f;
        break;
    case TextureFilter::linear:
        mip = WGPUMipmapFilterMode_Nearest;
        lod_max = 0.0f;
        break;
    case TextureFilter::nearest_mip_nearest:
        min = WGPUFilterMode_Nearest;
        mip = WGPUMipmapFilterMode_Nearest;
        break;
    case TextureFilter::linear_mip_nearest:
        mip = WGPUMipmapFilterMode_Nearest;
        break;
    case TextureFilter::nearest_mip_linear:
        min = WGPUFilterMode_Nearest;
        break;
    case TextureFilter::linear_mip_linear:
    case TextureFilter::unspecified:
        break;
    }

    const WGPUSamplerDescriptor descriptor{
        .addressModeU = WGPUAddressMode_Repeat,
        .addressModeV = WGPUAddressMode_Repeat,
        .addressModeW = WGPUAddressMode_Repeat,
        .magFilter = mag,
        .minFilter = min,
        .mipmapFilter = mip,
        .lodMaxClamp = lod_max,
        .maxAnisotropy = static_cast<std::uint16_t>(
            mag == WGPUFilterMode_Linear && min == WGPUFilterMode_Linear && mip == WGPUMipmapFilterMode_Linear ? max_anisotropy : 1),
    };
    return wgpuDeviceCreateSampler(device, &descriptor);
}

[[nodiscard]] WGPUShaderModule create_shader_module(const WGPUDevice device, const char* body, const bool effects = false,
                                                  const bool tangents = false) {
    auto code = std::string(detail::shader_code("common/light_shapes")) + detail::shader_code("model/interface") + detail::shader_code("common/fog_ring");
    if (effects) code += std::string(detail::shader_code("common/effects_struct")) + detail::shader_code("common/mist") + detail::shader_code("common/effects_main") + detail::wet_code() + detail::ray_shadow_code() + detail::shader_code("common/pbr");
    code += body;
    // A model with a normal map (PBR stage 4): its tangents as a second
    // vertex buffer, in the world with the bitangent's sign (a mirroring
    // placement flips it).
    const auto put = [&](const std::string_view marker, const std::string_view text) {
        if (const auto at = code.find(marker); at != std::string::npos) code.replace(at, marker.size(), text);
    };
    // With it the second UV set (GpuExtra); without, the first again.
    put("/*TANGENT_IN*/", tangents ? "@location(5) tangent: vec4<f32>, @location(6) uv2: vec2<f32>," : "");
    put("/*TANGENT_OUT*/",
        tangents ? "let basis = mat3x3<f32>(place.model[0].xyz, place.model[1].xyz, place.model[2].xyz);\n"
                   "    out.tangent = vec4<f32>(basis * input.tangent.xyz, input.tangent.w * select(1.0, -1.0, determinant(basis) < 0.0));\n"
                   "    out.uv2 = input.uv2;"
                 : "out.uv2 = input.uv;");
    const WGPUShaderSourceWGSL source{
        .chain = {.sType = WGPUSType_ShaderSourceWGSL},
        .code = {.data = code.data(), .length = code.size()},
    };
    const WGPUShaderModuleDescriptor descriptor{.nextInChain = &source.chain};
    return detail::create_own_shader_module(device, &descriptor);
}

// The depth passes' uniform: the view-projection and the portals (DepthFrame).
constexpr std::uint64_t depth_frame_size = sizeof(glm::mat4) * (1 + max_portals) + sizeof(glm::vec4) * (max_portals + 1);

[[nodiscard]] WGPURenderPipeline create_depth_pipeline(const WGPUDevice device, const WGPUPipelineLayout layout, const WGPUShaderModule shader,
                                                       const bool shadow, const bool cutout, const bool cull, const bool portal = false,
                                                       const bool pick = false, const bool surfaces = false) {
    // The surfaces' (the camera's pass with the reflections by rays): the
    // normal too (vs_surfaces). The colours: a thin wire's axis
    // (renderer/thin_wires.hpp), widened in the camera's passes.
    const std::array<WGPUVertexAttribute, 5> attributes{{
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(GpuVertex, position), .shaderLocation = 0},
        {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(GpuVertex, uv), .shaderLocation = 2},
        {.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(GpuVertex, colour1), .shaderLocation = 3},
        {.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(GpuVertex, colour2), .shaderLocation = 4},
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(GpuVertex, normal), .shaderLocation = 1},
    }};
    const WGPUVertexBufferLayout vertex_layout{
        .stepMode = WGPUVertexStepMode_Vertex,
        .arrayStride = sizeof(GpuVertex),
        .attributeCount = surfaces ? 5u : 4u,
        .attributes = attributes.data(),
    };
    constexpr WGPUStencilFaceState keep{
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = WGPUStencilOperation_Keep,
    };
    // Shadows: ordinary depth (0 near), biased by the slope; both faces cast
    // (MSTS models are often one-sided). The camera's: reversed Z as the main pass.
    const WGPUDepthStencilState depth{
        .format = depth_format,
        .depthWriteEnabled = WGPUOptionalBool_True,
        .depthCompare = shadow ? WGPUCompareFunction_LessEqual : depth_nearer_or_equal,
        .stencilFront = keep,
        .stencilBack = keep,
        .stencilReadMask = ~0u,
        .stencilWriteMask = ~0u,
        .depthBias = shadow ? 2 : 0,
        .depthBiasSlopeScale = shadow ? 2.0f : 0.0f,
        .depthBiasClamp = 0.0f,
    };
    const char* entry = pick       ? (cutout ? "fs_pick_cutout" : "fs_pick")
                        : surfaces ? (portal ? (cutout ? "fs_surfaces_cutout_portal" : "fs_surfaces_portal") : cutout ? "fs_surfaces_cutout" : "fs_surfaces")
                        : portal   ? (cutout ? "fs_cutout_portal" : "fs_portal")
                                   : "fs_cutout";
    // The pick's id target (DepthPassKind::pick); the surfaces' (camera_surfaces).
    const WGPUColorTargetState id_target{.format = pick ? pick_format : surfaces_format, .writeMask = WGPUColorWriteMask_All};
    const bool coloured = pick || surfaces;
    const WGPUFragmentState fragment{
        .module = shader, .entryPoint = wgsl_name(entry), .targetCount = coloured ? 1u : 0u, .targets = coloured ? &id_target : nullptr};
    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name(surfaces ? "vs_surfaces" : "vs_depth"), .bufferCount = 1, .buffers = &vertex_layout},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList,
                      .frontFace = WGPUFrontFace_CW,
                      .cullMode = cull ? WGPUCullMode_Back : WGPUCullMode_None},
        .depthStencil = &depth,
        .multisample = {.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false},
        .fragment = cutout || portal || coloured ? &fragment : nullptr,
    };
    return wgpuDeviceCreateRenderPipeline(device, &descriptor);
}

// The benchmark's study of the cut-outs (benchmark_overrides.hpp): a
// pipeline as the key's with the alpha test early (`early`), the cut-out's
// depth alone with its test (`prepass`: fs_prepass, no colour written), its
// shading after that (`equal`: the depth test EQUAL, no depth written).
enum class StudyPipeline { none, early, prepass, equal };
// A main-pass batch the cab's depth first takes (render_cab_depth): the cab's
// (RTS's last pass) opaque or alpha-tested primitives that write depth, not
// the blended ones (glass: what is behind them shows) or those without depth.
template <class Batch>
[[nodiscard]] bool cab_depth_takes(const Batch& b) {
    return b.last && !b.pipeline.blend && !b.pipeline.thin_wire && b.pipeline.depth_write;
}
// The cut-outs made since the start, and of them the never cut (the study).
std::atomic<std::uint64_t>& cutouts_made() {
    static std::atomic<std::uint64_t> count{0};
    return count;
}
std::atomic<std::uint64_t>& never_cut_made() {
    static std::atomic<std::uint64_t> count{0};
    return count;
}

// The motion of what bones hold (ModelRenderer::render_motion), over the
// camera's depth: the surfaces in front there, a hair nearer than they lie
// (two shaders' depths may round apart).
[[nodiscard]] WGPURenderPipeline create_motion_pipeline(const WGPUDevice device, const WGPUPipelineLayout layout, const WGPUShaderModule shader,
                                                        const bool cutout, const bool cull) {
    const std::array<WGPUVertexAttribute, 4> attributes{{
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(GpuVertex, position), .shaderLocation = 0},
        {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(GpuVertex, uv), .shaderLocation = 2},
        {.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(GpuVertex, colour1), .shaderLocation = 3},
        {.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(GpuVertex, colour2), .shaderLocation = 4},
    }};
    const WGPUVertexBufferLayout vertex_layout{
        .stepMode = WGPUVertexStepMode_Vertex, .arrayStride = sizeof(GpuVertex), .attributeCount = attributes.size(), .attributes = attributes.data()};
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
        .stencilWriteMask = 0u,
        .depthBias = 4,
        .depthBiasSlopeScale = 1.0f,
        .depthBiasClamp = 0.0f,
    };
    const WGPUColorTargetState target{.format = WGPUTextureFormat_RGBA16Float, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState fragment{
        .module = shader, .entryPoint = wgsl_name(cutout ? "fs_motion_cutout" : "fs_motion"), .targetCount = 1, .targets = &target};
    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_motion"), .bufferCount = 1, .buffers = &vertex_layout},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList,
                      .frontFace = WGPUFrontFace_CW,
                      .cullMode = cull ? WGPUCullMode_Back : WGPUCullMode_None},
        .depthStencil = &depth,
        .multisample = {.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false},
        .fragment = &fragment,
    };
    return wgpuDeviceCreateRenderPipeline(device, &descriptor);
}

// Pipeline variants correspond to the fixed-function state RTS toggles per
// primitive: GL_BLEND and glDepthMask. Alpha test is a shader uniform.
struct PipelineKey {
    bool blend = false;
    bool depth_write = true;
    bool alpha_test = false;
    // Thin wires widened to a pixel (renderer/thin_wires.hpp), blended by
    // their real width's share of it: the experimental path's own
    // pipelines (wire_pipelines), not in the arrays of the others.
    bool thin_wire = false;
    // An ordinary primitive in an ordinary frame (Impl::plain_for): the
    // experimental path's short shader (`plain` in model/interface.wgsl),
    // its pipelines apart too (plain_pipelines).
    bool plain = false;

    [[nodiscard]] std::size_t index() const noexcept { return (plain ? 16u : 0u) + (thin_wire ? 8u : 0u) + state(); }
    // The fixed-function state alone: its place in the arrays.
    [[nodiscard]] std::size_t state() const noexcept { return (alpha_test ? 4u : 0u) + (blend ? 2u : 0u) + (depth_write ? 1u : 0u); }
};
constexpr std::size_t pipeline_variant_count = 8;

// Bit 17 of a draw's layer_data w: RTS cuts it out, its material's alpha_mode
// draws it another way. The RTS path cuts it at RTS's 0.3 (model/rts.wgsl), the
// uniform's cut-off (extent.w) being the alpha_mode's.
constexpr std::uint32_t rts_cutout_draw_bit = 1u << 17;
// Bits 18 and 19: its material's `wet` (formats::Material::wet): never wet,
// or wet as any surface is though it reflects nothing (model/experimental.wgsl).
constexpr std::uint32_t never_wet_draw_bit = 1u << 18;
constexpr std::uint32_t always_wet_draw_bit = 1u << 19;
// Bit 20: held by bones (posed_draw in model/interface.wgsl).
constexpr std::uint32_t posed_draw_bit = 1u << 20;
constexpr std::size_t shading_path_count = 2;

[[nodiscard]] std::size_t path_index(const ShadingPath path) noexcept {
    return path == ShadingPath::rts_compatible ? 0 : 1;
}

// Faces: RTS enables GL_CULL_FACE once (create_game_window, 0x40564D) with
// OpenGL's defaults (counter-clockwise front, back faces culled) and turns it
// off only for its shadow map (0x47BEB0) and shader effects (0x4BEDA0,
// 0x4BF3F8, 0x4BF878), never for shapes; glFrontFace is never called.
// In openRTS the faces RTS shows come out clockwise on screen (seen in the
// viewer: with a counter-clockwise front the visible faces were culled), so
// the front is clockwise here. Why the winding differs from RTS's (RTS
// reordering indices on load, or wgpu's convention against OpenGL's) is not
// traced — UNKNOWN. Without culling, the coplanar front and back faces of a
// two-sided part (a signal's back plate) fight in depth.
[[nodiscard]] WGPURenderPipeline create_pipeline(const WGPUDevice device,
                                                 const WGPUPipelineLayout layout,
                                                 const WGPUShaderModule shader,
                                                 const WGPUTextureFormat target_format,
                                                 const PipelineKey key,
                                                 const bool cull_back_faces,
                                                 const bool tangents = false,
                                                 const StudyPipeline study = StudyPipeline::none) {
    const std::array<WGPUVertexAttribute, 5> attributes{{
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(GpuVertex, position), .shaderLocation = 0},
        {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(GpuVertex, normal), .shaderLocation = 1},
        {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(GpuVertex, uv), .shaderLocation = 2},
        {.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(GpuVertex, colour1), .shaderLocation = 3},
        {.format = WGPUVertexFormat_Unorm8x4, .offset = offsetof(GpuVertex, colour2), .shaderLocation = 4},
    }};
    // A normal-mapped model's tangents (PBR stage 4) and a second UV set: a
    // buffer of their own (GpuExtra), so other models' vertices stay as
    // they are.
    const std::array<WGPUVertexAttribute, 2> extra_attributes{{
        {.format = WGPUVertexFormat_Snorm16x4, .offset = offsetof(GpuExtra, tangent), .shaderLocation = 5},
        {.format = WGPUVertexFormat_Float32x2, .offset = offsetof(GpuExtra, uv2), .shaderLocation = 6},
    }};
    const std::array<WGPUVertexBufferLayout, 2> vertex_layouts{{
        {
            .stepMode = WGPUVertexStepMode_Vertex,
            .arrayStride = sizeof(GpuVertex),
            .attributeCount = attributes.size(),
            .attributes = attributes.data(),
        },
        {
            .stepMode = WGPUVertexStepMode_Vertex,
            .arrayStride = sizeof(GpuExtra),
            .attributeCount = extra_attributes.size(),
            .attributes = extra_attributes.data(),
        },
    }};

    constexpr WGPUStencilFaceState keep_stencil{
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = WGPUStencilOperation_Keep,
    };
    // RTS leaves glDepthFunc at GL_LEQUAL from terrain drawing.
    const WGPUDepthStencilState depth{
        .format = depth_format,
        .depthWriteEnabled = key.depth_write && study != StudyPipeline::equal ? WGPUOptionalBool_True : WGPUOptionalBool_False,
        .depthCompare = study == StudyPipeline::equal ? WGPUCompareFunction_Equal : depth_nearer_or_equal,
        .stencilFront = keep_stencil,
        .stencilBack = keep_stencil,
        .stencilReadMask = ~0u,
        .stencilWriteMask = ~0u,
    };

    // glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA) applies to colour and alpha.
    constexpr WGPUBlendComponent alpha_blend_component{
        .operation = WGPUBlendOperation_Add,
        .srcFactor = WGPUBlendFactor_SrcAlpha,
        .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha,
    };
    constexpr WGPUBlendState alpha_blend{.color = alpha_blend_component, .alpha = alpha_blend_component};
    const WGPUColorTargetState target{
        .format = target_format,
        .blend = key.blend ? &alpha_blend : nullptr,
        .writeMask = study == StudyPipeline::prepass ? WGPUColorWriteMask_None : WGPUColorWriteMask_All,
    };
    const std::array<WGPUConstantEntry, 6> constants{{
        {.key = wgsl_name("alpha_test"), .value = key.alpha_test ? 1.0 : 0.0},
        {.key = wgsl_name("alpha_to_coverage"), .value = key.alpha_test && render_sample_count() > 1 ? 1.0 : 0.0},
        {.key = wgsl_name("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
        {.key = wgsl_name("blended"), .value = key.blend ? 1.0 : 0.0},
        {.key = wgsl_name("plain"), .value = key.plain ? 1.0 : 0.0},
        {.key = wgsl_name("early_alpha_test"), .value = 1.0}, // the study's `early` alone
    }};
    // The thin wires' (key.thin_wire): widened in the vertex stage, their
    // share of the pixel the fragment's alpha, blended without alpha to
    // coverage (it would round the share to the samples again) and shaded
    // as opaque (they are in the depth pre-pass, widened).
    const std::array<WGPUConstantEntry, 6> wire_constants{{
        {.key = wgsl_name("alpha_test"), .value = 0.0},
        {.key = wgsl_name("alpha_to_coverage"), .value = 0.0},
        {.key = wgsl_name("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
        {.key = wgsl_name("blended"), .value = 0.0},
        {.key = wgsl_name("thin_wire_pipeline"), .value = 1.0},
        {.key = wgsl_name("plain"), .value = key.plain ? 1.0 : 0.0},
    }};
    const WGPUConstantEntry wire_vertex_constant{.key = wgsl_name("thin_wire_pipeline"), .value = 1.0};
    // The cut-outs' shading after their depth (`equal`): a cut-out's in the
    // shader (alpha_test, its coverage as the alpha) that cuts nothing
    // (cut_before); the pipeline's key has no alpha test (no alpha to
    // coverage: the depth drawn first holds the samples).
    const std::array<WGPUConstantEntry, 6> equal_constants{{
        {.key = wgsl_name("alpha_test"), .value = 1.0},
        {.key = wgsl_name("alpha_to_coverage"), .value = render_sample_count() > 1 ? 1.0 : 0.0},
        {.key = wgsl_name("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
        {.key = wgsl_name("blended"), .value = 0.0},
        {.key = wgsl_name("cut_before"), .value = 1.0},
        {.key = wgsl_name("plain"), .value = key.plain ? 1.0 : 0.0},
    }};
    const bool equal = study == StudyPipeline::equal;
    const WGPUFragmentState fragment{
        .module = shader,
        .entryPoint = wgsl_name(study == StudyPipeline::prepass ? "fs_prepass" : "fs_main"),
        .constantCount = key.thin_wire ? wire_constants.size()
                         : equal       ? equal_constants.size()
                         : study == StudyPipeline::early ? constants.size()
                                                         : constants.size() - 1,
        .constants = key.thin_wire ? wire_constants.data() : equal ? equal_constants.data() : constants.data(),
        .targetCount = 1,
        .targets = &target,
    };

    const WGPURenderPipelineDescriptor descriptor{
        .layout = layout,
        .vertex = {
            .module = shader,
            .entryPoint = wgsl_name("vs_main"),
            .constantCount = key.thin_wire ? 1u : 0u,
            .constants = key.thin_wire ? &wire_vertex_constant : nullptr,
            .bufferCount = tangents ? 2u : 1u,
            .buffers = vertex_layouts.data(),
        },
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList,
                      .frontFace = WGPUFrontFace_CW,
                      .cullMode = cull_back_faces ? WGPUCullMode_Back : WGPUCullMode_None},
        .depthStencil = &depth,
        // RTS with "+Alpha" enables GL_SAMPLE_ALPHA_TO_COVERAGE for every
        // BlendATex / BlendATexDiff primitive, blended ones too (0x4B0E6A): a
        // texel's alpha is also its coverage, so nearly transparent texels
        // write neither colour nor depth (the shadow quads over the ED9M's
        // gauges do not cut holes in the backlight drawn after them).
        .multisample = scene_multisample((key.alpha_test || key.blend) && !key.thin_wire),
        .fragment = &fragment,
    };
    return wgpuDeviceCreateRenderPipeline(device, &descriptor);
}

[[nodiscard]] WGPUBuffer create_buffer(const WGPUDevice device,
                                       const WGPUBufferUsage usage,
                                       const std::uint64_t size,
                                       const void* data = nullptr) {
    const WGPUBufferDescriptor descriptor{.usage = usage | WGPUBufferUsage_CopyDst, .size = size};
    const auto buffer = wgpuDeviceCreateBuffer(device, &descriptor);
    if (!buffer || !data) return buffer;

    if (const auto queue = wgpuDeviceGetQueue(device)) {
        wgpuQueueWriteBuffer(queue, buffer, 0, data, size);
        wgpuQueueRelease(queue);
    }
    return buffer;
}

// The nearest level's drawn triangles in the shape's space, at rest: what
// a ray is tested against to choose an object by its mesh, not its box
// (RenderModel::ray_hit). Equal points are shared: a shape repeats a point
// for each normal and UV it has there.
struct PickMeshBuilder {
    struct Key {
        std::uint32_t x{}, y{}, z{};
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept {
            std::uint64_t h = k.x * 0x9E3779B97F4A7C15ull;
            h ^= (h >> 29) + k.y * 0xBF58476D1CE4E5B9ull;
            h ^= (h >> 31) + k.z * 0x94D049BB133111EBull;
            return static_cast<std::size_t>(h ^ (h >> 32));
        }
    };
    std::vector<glm::vec3> points;
    std::vector<std::uint32_t> triangles;
    std::unordered_map<Key, std::uint32_t, KeyHash> known;

    std::uint32_t point(const glm::vec3& p) {
        const Key key{std::bit_cast<std::uint32_t>(p.x + 0.0f), std::bit_cast<std::uint32_t>(p.y + 0.0f), std::bit_cast<std::uint32_t>(p.z + 0.0f)};
        const auto [at, fresh] = known.try_emplace(key, static_cast<std::uint32_t>(points.size()));
        if (fresh) points.push_back(p);
        return at->second;
    }

    void add(const assets::Model& model, const assets::Draw& range, const glm::mat4& world) {
        const auto end = (std::min)(range.first_index + range.index_count, static_cast<std::uint32_t>(model.indices.size()));
        for (auto index = range.first_index; index + 3 <= end; index += 3) {
            std::uint32_t corner[3];
            bool ok = true;
            for (int k = 0; k < 3; ++k) {
                const auto vertex = model.indices[index + static_cast<std::uint32_t>(k)];
                if (vertex >= model.vertices.size()) {
                    ok = false;
                    break;
                }
                corner[k] = point(glm::vec3{world * glm::vec4{to_vec3(model.vertices[vertex].position), 1.0f}});
            }
            if (!ok || corner[0] == corner[1] || corner[1] == corner[2] || corner[0] == corner[2]) continue;
            triangles.insert(triangles.end(), std::begin(corner), std::end(corner));
        }
    }
};

// A car's glass (RenderModel::panes): a blended primitive's triangles, but
// those all but opaque where they are drawn (a whole painted wall may be a
// blended primitive): what stands behind such a one is hidden, as it is in RTS.
void add_panes(std::vector<glm::vec3>& panes, const assets::Model& model, const assets::Draw& range, const glm::mat4& world,
               const formats::AceRgbaImage* image) {
    constexpr unsigned opaque_alpha = 240; // the mean of the texels looked at
    const bool texels = image && image->width > 0 && image->height > 0 &&
                        image->pixels.size() >= std::size_t{image->width} * image->height * 4;
    const auto alpha_at = [&](const float u, const float v) {
        const auto texel = [](const float t, const std::uint32_t size) {
            return (std::min)(static_cast<std::uint32_t>((t - std::floor(t)) * static_cast<float>(size)), size - 1);
        };
        return unsigned{image->pixels[(std::size_t{texel(v, image->height)} * image->width + texel(u, image->width)) * 4 + 3]};
    };
    const auto end = (std::min)(range.first_index + range.index_count, static_cast<std::uint32_t>(model.indices.size()));
    for (auto index = range.first_index; index + 3 <= end; index += 3) {
        const auto a = model.indices[index], b = model.indices[index + 1], c = model.indices[index + 2];
        if (a >= model.vertices.size() || b >= model.vertices.size() || c >= model.vertices.size()) continue;
        const std::array<const assets::Vertex*, 3> corners{&model.vertices[a], &model.vertices[b], &model.vertices[c]};
        if (texels) {
            // Its middle and three points half way from there to its corners.
            unsigned sum = 0;
            for (int k = -1; k < 3; ++k) {
                float u = 0.0f, v = 0.0f;
                for (int i = 0; i < 3; ++i) {
                    const float share = k < 0 ? 1.0f / 3.0f : i == k ? 2.0f / 3.0f : 1.0f / 6.0f;
                    u += corners[static_cast<std::size_t>(i)]->uv[0] * share;
                    v += corners[static_cast<std::size_t>(i)]->uv[1] * share;
                }
                if (std::isfinite(u) && std::isfinite(v)) sum += alpha_at(u, v);
            }
            if (sum >= opaque_alpha * 4) continue;
        }
        for (const auto* corner : corners) panes.push_back(glm::vec3{world * glm::vec4{to_vec3(corner->position), 1.0f}});
    }
}

struct BoundsAccumulator {
    glm::vec3 min{};
    glm::vec3 max{};
    bool empty = true;

    void add(const glm::vec3& point) {
        if (empty) {
            min = max = point;
            empty = false;
            return;
        }
        min = (glm::min)(min, point);
        max = (glm::max)(max, point);
    }

    [[nodiscard]] ModelBounds sphere() const {
        if (empty) return {};
        const auto center = (min + max) * 0.5f;
        return {.center = center, .radius = glm::length(max - center), .min = min, .max = max};
    }
};

// How the texture of an image index is to be drawn.
enum class TextureAvailability {
    uploaded,
    missing,     // file not found: RTS draws with an unbound (black) texture
    unsupported, // openRTS could not decode it: the primitive is not drawn
};

// Group ids by a key of two pointers and a small tag, for batching: open
// addressing over a table kept between frames, emptied by a new generation
// at no cost and grown when half full. A frame that saw no more groups than
// the frames before allocates nothing.
class GroupTable {
public:
    // Empty, ready for about `keys` keys.
    void reset(const std::size_t keys) {
        used_ = 0;
        if (++generation_ == 0 || slots_.size() < 2 * keys) resize(keys);
    }
    // The key's group: the one stored for it, else `fresh`, stored then.
    [[nodiscard]] std::uint32_t find_or_add(const void* a, const void* b, const std::uint32_t tag, const std::uint32_t fresh) {
        if (2 * (used_ + 1) > slots_.size()) resize(2 * (used_ + 1));
        for (auto i = home(a, b, tag);; i = (i + 1) & mask_) {
            auto& slot = slots_[i];
            if (slot.generation != generation_) {
                slot = {a, b, tag, fresh, generation_};
                ++used_;
                return fresh;
            }
            if (slot.a == a && slot.b == b && slot.tag == tag) return slot.value;
        }
    }

private:
    struct Slot {
        const void* a = nullptr;
        const void* b = nullptr;
        std::uint32_t tag = 0;
        std::uint32_t value = 0;
        std::uint32_t generation = 0; // stored in this generation, else empty
    };
    // Fibonacci hashing: the product's high bits.
    [[nodiscard]] std::size_t home(const void* a, const void* b, const std::uint32_t tag) const noexcept {
        auto key = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(a));
        key ^= static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(b)) * 0xC2B2AE3D27D4EB4Full;
        key ^= std::uint64_t{tag} * 0x165667B19E3779F9ull;
        return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> shift_);
    }
    // A table for `keys` keys at most half full; this generation's keys move in.
    void resize(const std::size_t keys) {
        std::size_t size = 64;
        unsigned bits = 6;
        while (size < 2 * keys) {
            size *= 2;
            ++bits;
        }
        std::vector<Slot> old(size);
        old.swap(slots_);
        const auto live = generation_;
        mask_ = size - 1;
        shift_ = 64 - bits;
        generation_ = 1;
        used_ = 0;
        if (live == 0) return;
        for (const auto& slot : old) {
            if (slot.generation != live) continue;
            for (auto i = home(slot.a, slot.b, slot.tag);; i = (i + 1) & mask_) {
                if (slots_[i].generation == generation_) continue;
                slots_[i] = {slot.a, slot.b, slot.tag, slot.value, generation_};
                ++used_;
                break;
            }
        }
    }

    std::vector<Slot> slots_;
    std::size_t mask_ = 0;
    unsigned shift_ = 64;
    std::size_t used_ = 0;
    std::uint32_t generation_ = 0;
};

} // namespace

// The model generations' vertex and index buffers alive (ModelRendererStats).
std::atomic<std::uint64_t> live_geometry_bytes{0};
std::atomic<std::uint64_t> live_train_geometry_bytes{0};
// The models' meshes kept for picking (RenderModel::ray_hit), in memory.
std::atomic<std::uint64_t> live_pick_bytes{0};

// openRTS (2026-11-20): the models' vertices, indices and materials in
// shared pages, so draws of different models with the same textures share
// their buffers and their binding, and one multi-draw call takes them all.
// Each model had its own (a binding per model and texture): a station's
// 585 draws were 541 commands, each some 1.2 us of the CPU in wgpu, the
// most of the frame there (Kuban, testers).

// Free ranges of [0, capacity) units, first fit.
class RangeAllocator {
public:
    explicit RangeAllocator(const std::uint64_t capacity) {
        if (capacity > 0) free_.emplace(0, capacity);
    }
    [[nodiscard]] std::optional<std::uint64_t> allocate(const std::uint64_t size) {
        if (size == 0) return std::nullopt;
        for (auto it = free_.begin(); it != free_.end(); ++it) {
            if (it->second < size) continue;
            const auto offset = it->first;
            const auto left = it->second - size;
            free_.erase(it);
            if (left > 0) free_.emplace(offset + size, left);
            return offset;
        }
        return std::nullopt;
    }
    void release(const std::uint64_t offset, const std::uint64_t size) {
        if (size == 0) return;
        auto [it, added] = free_.emplace(offset, size);
        if (!added) return;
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

private:
    std::map<std::uint64_t, std::uint64_t> free_; // offset -> size
};

// A shared vertex and index buffer: models' ranges in it.
// The usage a BLAS's vertices and indices need (ray_scene.hpp), with ray queries.
WGPUBufferUsage ray_input() {
#ifdef OPENRTS_HAS_RAY_QUERY
    if (ray_queries()) return WGPUBufferUsage_BlasInput;
#endif
    return WGPUBufferUsage_None;
}

// A shared page's buffer, whole and zero from the start. wgpu clears a
// buffer's untouched ranges when it is first drawn from, in that frame's
// commands, and what a loading thread writes to the page while the frame is
// being sent runs before them: the clear wiped it, and those models stayed
// unseen for good (an editor's picture of a consist without its tank wagons,
// 2026-12-26; tests/model_pages_test.cpp). A buffer mapped when it is made has
// no untouched ranges.
WGPUBuffer whole_buffer(const WGPUDevice device, WGPUBufferDescriptor descriptor) {
    descriptor.mappedAtCreation = true;
    const auto buffer = wgpuDeviceCreateBuffer(device, &descriptor);
    if (buffer) wgpuBufferUnmap(buffer);
    return buffer;
}

struct GeometryPage {
    static constexpr std::uint64_t vertex_capacity = 1u << 20; // vertices (40 MB of GpuVertex)
    static constexpr std::uint64_t index_capacity = 1u << 22;  // indices (16 MB)
    WGPUBuffer vertices = nullptr;
    WGPUBuffer indices = nullptr;
    RangeAllocator vertex_ranges{vertex_capacity};
    RangeAllocator index_ranges{index_capacity};
    ~GeometryPage() {
        if (indices) wgpuBufferRelease(indices);
        if (vertices) wgpuBufferRelease(vertices);
    }
};

// A shared storage buffer of MaterialUniforms (draws[] in the shaders):
// models' slot ranges in it.
struct MaterialPage {
    std::uint64_t slots = 0;
    WGPUBuffer buffer = nullptr;
    RangeAllocator ranges{0};
    explicit MaterialPage(const std::uint64_t capacity) : slots(capacity), ranges(capacity) {}
    ~MaterialPage() {
        if (buffer) wgpuBufferRelease(buffer);
    }
};

// A bind group the draws share: a material page and its textures. Alive
// while a model holds it (the models hold the textures it samples).
struct SharedBinding {
    WGPUBindGroup group = nullptr;
    SharedBinding() = default;
    SharedBinding(const SharedBinding&) = delete;
    SharedBinding& operator=(const SharedBinding&) = delete;
    ~SharedBinding() {
        if (group) wgpuBindGroupRelease(group);
    }
};
using BindingKey = std::tuple<const MaterialPage*, WGPUTextureView, WGPUTextureView, WGPUTextureView, WGPUTextureView, WGPUTextureView, WGPUTextureView,
                              WGPUTextureView, int>;

// The pages and the bindings, shared by the renderer and its models (a
// model may outlive the renderer in its library).
struct ModelPools {
    static constexpr std::uint64_t material_slots = 1u << 16; // a page's (22 MB of 336-byte MaterialUniforms)
    WGPUDevice device = nullptr;
    // Off (OPENRTS_SHARED_MODEL_BUFFERS=0): every model its own buffers, as
    // before 2026-11-20 (a check, or a driver that does not take them).
    bool enabled = true;
    std::mutex mutex;
    std::vector<std::unique_ptr<GeometryPage>> geometry_pages;
    std::vector<std::unique_ptr<MaterialPage>> material_pages;
    std::map<BindingKey, std::weak_ptr<SharedBinding>> bindings;

    struct GeometryRange {
        GeometryPage* page = nullptr;
        std::uint64_t vertex_base = 0, vertex_count = 0, index_base = 0, index_count = 0;
    };
    // `vertex_count` vertices of `stride` bytes and `index_count` indices put
    // in a page (written now); none when they do not fit a page.
    [[nodiscard]] std::optional<GeometryRange> place_geometry(const void* vertices, const std::uint64_t vertex_count,
                                                             const std::uint64_t stride, const std::uint32_t* indices,
                                                             const std::uint64_t index_count) {
        if (!enabled || vertex_count == 0 || index_count == 0 || vertex_count > GeometryPage::vertex_capacity
            || index_count > GeometryPage::index_capacity) {
            return std::nullopt;
        }
        std::unique_lock lock(mutex);
        const auto fit = [&](GeometryPage& page) -> std::optional<GeometryRange> {
            const auto v = page.vertex_ranges.allocate(vertex_count);
            if (!v) return std::nullopt;
            const auto i = page.index_ranges.allocate(index_count);
            if (!i) {
                page.vertex_ranges.release(*v, vertex_count);
                return std::nullopt;
            }
            return GeometryRange{&page, *v, vertex_count, *i, index_count};
        };
        const auto fit_any = [&]() -> std::optional<GeometryRange> {
            for (auto& page : geometry_pages)
                if (auto range = fit(*page)) return range;
            return std::nullopt;
        };
        auto range = fit_any();
        if (!range) {
            // Made with the pages let go: the frame does not wait for it.
            lock.unlock();
            auto page = std::make_unique<GeometryPage>();
            WGPUBufferDescriptor vertex_descriptor{.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst | ray_input(),
                                                   .size = GeometryPage::vertex_capacity * stride};
            vertex_descriptor.label = {.data = "model vertices (shared)", .length = WGPU_STRLEN};
            page->vertices = whole_buffer(device, vertex_descriptor);
            WGPUBufferDescriptor index_descriptor{.usage = WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst | ray_input(),
                                                  .size = GeometryPage::index_capacity * sizeof(std::uint32_t)};
            index_descriptor.label = {.data = "model indices (shared)", .length = WGPU_STRLEN};
            page->indices = whole_buffer(device, index_descriptor);
            if (!page->vertices || !page->indices) return std::nullopt;
            lock.lock();
            // Another thread's page may have come meanwhile.
            if (!(range = fit_any())) {
                geometry_pages.push_back(std::move(page));
                range = fit(*geometry_pages.back());
            }
            if (!range) return std::nullopt;
        }
        if (const auto queue = wgpuDeviceGetQueue(device)) {
            wgpuQueueWriteBuffer(queue, range->page->vertices, range->vertex_base * stride, vertices, vertex_count * stride);
            wgpuQueueWriteBuffer(queue, range->page->indices, range->index_base * sizeof(std::uint32_t), indices,
                                 index_count * sizeof(std::uint32_t));
            wgpuQueueRelease(queue);
        }
        return range;
    }
    // Queue writes run after the frames submitted before them, so a range
    // freed and placed again is not overwritten under a frame in flight.
    void free_geometry(const GeometryRange& range) {
        const std::lock_guard lock(mutex);
        range.page->vertex_ranges.release(range.vertex_base, range.vertex_count);
        range.page->index_ranges.release(range.index_base, range.index_count);
    }

    struct MaterialRange {
        MaterialPage* page = nullptr;
        std::uint32_t base = 0, count = 0;
    };
    // `count` MaterialUniforms (`bytes`) in a page, written now.
    [[nodiscard]] std::optional<MaterialRange> place_materials(const void* bytes, const std::uint32_t count, const std::uint64_t stride) {
        if (!enabled || count == 0 || count > material_slots) return std::nullopt;
        std::unique_lock lock(mutex);
        const auto fit_any = [&]() -> std::optional<MaterialRange> {
            for (auto& page : material_pages)
                if (const auto at = page->ranges.allocate(count)) return MaterialRange{page.get(), static_cast<std::uint32_t>(*at), count};
            return std::nullopt;
        };
        auto range = fit_any();
        if (!range) {
            lock.unlock(); // as a geometry page
            auto page = std::make_unique<MaterialPage>(material_slots);
            WGPUBufferDescriptor descriptor{.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, .size = material_slots * stride};
            descriptor.label = {.data = "model materials (shared)", .length = WGPU_STRLEN};
            page->buffer = whole_buffer(device, descriptor);
            if (!page->buffer) return std::nullopt;
            lock.lock();
            if (!(range = fit_any())) {
                material_pages.push_back(std::move(page));
                range = fit_any();
            }
            if (!range) return std::nullopt;
        }
        if (const auto queue = wgpuDeviceGetQueue(device)) {
            wgpuQueueWriteBuffer(queue, range->page->buffer, std::uint64_t{range->base} * stride, bytes, std::uint64_t{count} * stride);
            wgpuQueueRelease(queue);
        }
        return range;
    }
    void free_materials(const MaterialRange& range) {
        if (!range.page) return;
        const std::lock_guard lock(mutex);
        range.page->ranges.release(range.base, range.count);
    }

    // The binding for `key`, made by `make` when none is alive.
    template <typename Make>
    [[nodiscard]] std::shared_ptr<SharedBinding> binding(const BindingKey& key, Make&& make) {
        const std::lock_guard lock(mutex);
        auto& slot = bindings[key];
        if (auto alive = slot.lock()) return alive;
        auto made = std::make_shared<SharedBinding>();
        made->group = make();
        if (!made->group) return nullptr;
        slot = made;
        // The dead ones out now and then.
        if (bindings.size() > 64 && (bindings.size() & 255u) == 0) std::erase_if(bindings, [](const auto& b) { return b.second.expired(); });
        return made;
    }
};

// Vertex and index buffers of one model generation: a range of a shared
// page (ModelPools), or its own (a normal-mapped model's with its tangents,
// one too big for a page).
struct GpuGeometry {
    WGPUBuffer vertices = nullptr;
    WGPUBuffer indices = nullptr;
    WGPUBuffer tangents = nullptr; // GpuExtra: a normal-mapped model's tangents, a second UV set; else none
    std::uint64_t bytes{};
    std::uint64_t vertex_count{}; // the model's vertices (a BLAS's reach)
    bool train = false; // a TRAINS/ shape's
    // In a page: its buffers are the page's, its draws offset by these.
    std::shared_ptr<ModelPools> pools;
    ModelPools::GeometryRange range;
    [[nodiscard]] std::uint32_t first_index() const noexcept { return static_cast<std::uint32_t>(range.index_base); }
    [[nodiscard]] std::int32_t base_vertex() const noexcept { return static_cast<std::int32_t>(range.vertex_base); }
    // Draws with the same key share the vertex and index buffers.
    [[nodiscard]] const void* buffers() const noexcept { return range.page ? static_cast<const void*>(range.page) : this; }

    GpuGeometry() = default;
    GpuGeometry(const GpuGeometry&) = delete;
    GpuGeometry& operator=(const GpuGeometry&) = delete;
    ~GpuGeometry() {
        live_geometry_bytes -= bytes;
        if (train) live_train_geometry_bytes -= bytes;
        if (tangents) wgpuBufferRelease(tangents);
        if (range.page) {
            if (pools) pools->free_geometry(range);
            return;
        }
        if (indices) wgpuBufferRelease(indices);
        if (vertices) wgpuBufferRelease(vertices);
    }
};

// One uploaded texture generation, shared by every model that uses the file.
struct GpuTexture {
    WgpuTextureUploadResult texture;
    WGPUTextureView view = nullptr;
    std::uint64_t bytes{}; // its levels on the GPU
    bool train = false;    // a TRAINS/ texture
    bool rgba8 = false;    // uncompressed

    GpuTexture() = default;
    GpuTexture(const GpuTexture&) = delete;
    GpuTexture& operator=(const GpuTexture&) = delete;
    ~GpuTexture() {
        if (view) wgpuTextureViewRelease(view);
    }
};

// An immutable model generation: geometry, textures and per-draw bindings.
// Hot reload builds a new generation and swaps it in; the old one is retired
// and released once the GPU no longer uses it.
struct RenderModel::Impl {
    struct Draw {
        assets::Draw range;
        rts::PrimitiveMaterial material;
        WGPUBindGroup binding = nullptr;
        WGPUTextureView view = nullptr; // the texture `binding` samples
        glm::mat4 world{1.0f};
        glm::vec3 center{};
        glm::vec3 local_center{};
        glm::vec3 local_half{-1.0f};
        // Held by bones: the first bone's matrix among an instance's locals
        // (RenderModel::Impl::rest_locals); -1: by its node.
        std::int32_t bones_from = -1;
        std::uint32_t image = UINT32_MAX; // the shape image it samples
        std::uint32_t slot{};             // its MaterialUniform slot (draws[] in the shaders)
        bool night_unlit = false;         // drawn unlit as a night texture is (night_texture_material)
        // openRTS's material (PBR stage 4): with one, its surface, factors and
        // maps (stand-ins without); without one, RTS's by the light material.
        bool has_material = false;
        SurfaceMaterial surface;
        glm::vec4 base_color{1.0f};
        glm::vec4 emissive{0.0f};
        glm::vec4 maps{1.0f, 1.0f, 0.0f, 0.0f};
        glm::vec4 height{0.0f};
        float extent{};
        bool label = false; // a label laid over an opaque surface (mark_labels): no raindrops on it
        // Its triangles whose texture is opaque at their middle (alpha over
        // RTS's alpha-test reference), a share: a cut-out as good as solid
        // (a car's body, a wheel's disc) is in the ray scene as one.
        float opaque_share = 1.0f;
        // Its texture opaque all over its triangles (not only at their
        // middles): a cut-out the rays take as solid.
        bool opaque_all_over = false;
        // A cut-out whose texture never goes below its cut-off at any mip
        // (the benchmark's study of the cut-outs, benchmark_cutout_study).
        bool never_cut = false;
        // A cut-out's share of its triangles its texture keeps
        // (formats::kept_inside) and whether that makes it take the scene's
        // light as an opaque surface (MaterialUniform::cut_out).
        float kept_inside = 1.0f;
        bool lit_as_solid = true;
        // A cut-out's alpha's factors in its far mipmap levels
        // (formats::mip_cut_factors; MaterialUniform::mip_cut).
        std::array<std::uint8_t, 8> mip_cut = {255, 255, 255, 255, 255, 255, 255, 255};
        // A cut-out's own (the ray scene reads its texture's alpha): its
        // triangles' UVs (u, v of each corner) and its texture's mask layer.
        std::vector<float> ray_uvs;
        std::int64_t ray_mask = -1;
        // The surface a ray meets (effects/ray_hit): each triangle's normal
        // in the mesh's own space (detail::pack_hit_normal); its texture's
        // mean in linear light times its base colour, and its glow (its
        // material's emission); known: a texture was there to take it from.
        std::vector<std::uint32_t> ray_normals;
        glm::vec3 hit_colour{0.0f};
        glm::vec3 hit_glow{0.0f};
        bool hit_known = false;
        // How it casts the shadows by rays (formats::shadow_caster) and a
        // cut-out's alpha a texel passes over (cutoff_byte); the drawing's
        // and the depth passes' cut-off (0: not cut out).
        formats::ShadowCaster::Kind ray_kind = formats::ShadowCaster::Kind::solid;
        std::uint8_t ray_cutoff = 229;
        std::uint32_t ray_tint = 0xFFFFFFu; // a transmission's RGB, 8 bits each
        float alpha_cutoff = 0.0f;
        // How the experimental path and the depth passes draw its alpha: as
        // RTS's data has it, or its material's alpha_mode.
        formats::DrawnAlpha alpha;
        WGPUTextureView orm_view = nullptr;
        WGPUTextureView normal_view = nullptr;
        WGPUTextureView emissive_view = nullptr;
        WGPUTextureView height_view = nullptr;
        WGPUTextureView snow_view = nullptr;
        WGPUTextureView mask_view = nullptr;
        // The mask layers and the maps' UV sets (MaterialUniform::layers,
        // layer_data).
        std::array<glm::vec4, 4> layers{};
        std::array<std::uint32_t, 4> layer_data{};
    };
    // The bindings its draws take, one per material page, texture and
    // sampler filter (the draws' own, a TextureOverride's, an unlit node's),
    // made when first asked for, shared with every model with the same
    // (ModelPools) and held while it lives; each Draw::binding is one of
    // them. The textures of the overrides stay alive with the generation.
    mutable std::map<BindingKey, std::shared_ptr<SharedBinding>> bindings;
    // The material maps' textures (PBR stage 4), alive with the generation.
    std::vector<std::shared_ptr<const GpuTexture>> material_textures;
    mutable std::vector<std::shared_ptr<const GpuTexture>> variant_textures;
    // The draws' MaterialUniforms with the unlit light material, made for the
    // first unlit node: a range as material_range (a draw's there at its
    // slot's place in it).
    mutable ModelPools::MaterialRange unlit_range;
    mutable std::unique_ptr<MaterialPage> unlit_own; // when no shared page had room

    // What an instance draws in the main pass, by its distance level and its
    // pass (ModelRenderer::prepare), worked out when it is first drawn so:
    // the materials do not change under a generation. The groups' numbers
    // are the renderer's (detail::DrawGroups), given back at the end.
    struct DrawLists {
        struct Entry {
            const Draw* draw = nullptr;
            std::uint32_t group = detail::DrawGroups::none; // none: drawn in the order it comes, not grouped
            PipelineKey pipeline;
            std::uint8_t phase = 0;
        };
        struct Grouped {
            std::uint32_t group;
            std::uint32_t slot;
        };
        struct List {
            std::uint32_t key = 0;
            std::uint32_t plain = 0;             // its entries with the short pipelines
            std::vector<Entry> entries;          // every primitive drawn, phase by phase
            std::vector<Grouped> grouped;        // the grouped ones as an instance without changes of its own draws them
            std::vector<std::uint32_t> ordered;  // the others, by their place in `entries`
        };
        struct GroupOf {
            const Draw* draw;
            const void* binding;
            std::uint32_t tag; // the phase, the kind, the pipeline
            bool operator==(const GroupOf&) const = default;
        };
        struct GroupOfHash {
            [[nodiscard]] std::size_t operator()(const GroupOf& g) const noexcept {
                auto h = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(g.draw));
                h ^= static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(g.binding)) * 0xC2B2AE3D27D4EB4Full;
                h ^= std::uint64_t{g.tag} * 0x165667B19E3779F9ull;
                h *= 0x9E3779B97F4A7C15ull;
                return static_cast<std::size_t>(h ^ (h >> 32));
            }
        };
        std::shared_ptr<detail::DrawGroups> groups; // whose numbers these are
        std::uint64_t epoch = 0;
        std::uint64_t made = 0; // when they were begun, no other model's nor time's: a list kept elsewhere is of it
        std::vector<std::unique_ptr<List>> lists;
        std::unordered_map<GroupOf, std::uint32_t, GroupOfHash> known; // its groups, an override's bindings' too

        DrawLists() = default;
        DrawLists(const DrawLists&) = delete;
        DrawLists& operator=(const DrawLists&) = delete;
        ~DrawLists() { forget(); }
        void forget() {
            if (groups && !known.empty()) {
                std::vector<std::uint32_t> ids;
                ids.reserve(known.size());
                for (const auto& [_, id] : known) ids.push_back(id);
                groups->let_go(epoch, ids);
            }
            groups = nullptr;
            lists.clear();
            known.clear();
        }
    };
    mutable DrawLists draw_lists;
    // The frame that holds it already (ModelRenderer::Impl::hold).
    mutable std::uint64_t held_in = 0;
    // Its number among the models made in this run: another's never, as its
    // address may be.
    const std::uint64_t number = [] {
        static std::atomic<std::uint64_t> made{0};
        return made.fetch_add(1, std::memory_order_relaxed) + 1;
    }();

    core::VirtualPath source;
    // Made with the experimental path's own data (its materials' maps beside
    // the base colour, the rays' masks and surfaces): not while only the RTS
    // path has been drawn (ModelRenderer::experimental_resources).
    bool experimental = false;
    // Made with the meshes the inspector and the editor choose by
    // (pick_points; ModelRenderer::editor_resources).
    bool editor = false;
    std::vector<std::string> dependencies;
    std::uint32_t alternative_texture{};
    std::vector<std::string> texture_folders;
    std::vector<std::string> texture_key;
    // At night a shape with the night bit (ESD_Alternative_Texture 0x100) is
    // drawn unlit, all of it (rts1.exe 0x4B042C).
    bool night_unlit = false;
    // The NIGHT pictures laid over the day's, or drawn instead (TextureVariant::
    // night_over_day), by image: those a draw needs.
    std::vector<std::shared_ptr<const GpuTexture>> night_textures;
    std::vector<formats::ShapeLight> lights;
    std::optional<formats::PickupDescription> pickup;
    std::vector<ModelPrimitive> primitives;
    std::vector<std::string> material_messages; // what was wrong with its material files
    // Matrices, hierarchy and animations, kept when the shape is animated so
    // instances can be drawn at their own frame.
    std::shared_ptr<const assets::Model> rig;
    // Held by bones: the locals of an instance at rest: its nodes' (when a
    // draw of it hangs on one), then what each bone does (docs/animation.md).
    std::vector<GpuLocal> rest_locals;
    std::size_t bones_from = 0, bone_count = 0;
    // RenderModel::wheel: per node (formats::shape_wheels).
    std::vector<formats::ShapeWheel> wheels;
    assets::TailDiscPlaces tail_discs;
    std::vector<assets::MirrorFace> mirrors;
    std::shared_ptr<const GpuGeometry> geometry;
    // By the model's draw: 1 its vertices' colours carry thin wires (renderer/thin_wires.hpp;
    // its MaterialUniform's layer_data w bit 16). Empty without any.
    std::vector<std::uint8_t> thin_wire_draws;
    // openRTS's own contact line (catenary_shape.hpp): its wires are widened
    // in the RTS path too, which draws a shape's own as RTS does.
    bool own_wires = false;
    std::vector<std::shared_ptr<const GpuTexture>> textures; // by shape image index
    std::vector<TextureAvailability> availability;
    std::vector<Draw> draws;
    // The draws of each distance level, by index into `draws`: a frame walks
    // an instance's level only (a car has three or four levels; walking all
    // of them for some 1500 instances, three times a frame, was most of
    // prepare()).
    std::vector<std::vector<std::uint32_t>> level_draws;
    [[nodiscard]] std::span<const std::uint32_t> draws_at(const std::size_t level) const noexcept {
        if (level >= level_draws.size()) return {};
        return level_draws[level];
    }
    // The draws' MaterialUniforms: slots [base, base + slot_count) of a
    // shared page (ModelPools), or of a page of its own (material_own); each
    // Draw::slot is its own there. A draw keeps its slot when one before it
    // is dropped.
    std::shared_ptr<ModelPools> pools;
    ModelPools::MaterialRange material_range;
    std::unique_ptr<MaterialPage> material_own;
    std::uint32_t slot_count = 0;
    std::uint16_t model_flags = 0;
    ModelBounds bounds{};
    // The nearest level's triangles in the shape's space, at rest
    // (PickMeshBuilder): RenderModel::ray_hit.
    std::vector<glm::vec3> pick_points;
    std::vector<std::uint32_t> pick_triangles;
    std::uint64_t pick_bytes = 0;
    // A car's glass (RenderModel::panes).
    std::vector<glm::vec3> panes;
    // Distance levels (ShapeModel::level_distances); empty: one level.
    std::vector<float> level_distances;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

#ifdef OPENRTS_HAS_RAY_QUERY
    // Each draw's BLAS (ray_scene.hpp), made the first frame it is seen;
    // state 0 not tried, 1 made, 2 none (blended, cut out, no geometry).
    std::vector<WGPUBlas> blas;
    std::vector<std::uint8_t> blas_state;
    // Each distance level's opaque primitives in one BLAS (their rest-pose
    // matrices in `level_transforms`): an instance placed whole by its
    // transform, one TLAS instance a model; state as blas_state's.
    std::vector<WGPUBlas> level_blas;
    std::vector<std::uint8_t> level_state;
    std::vector<WGPUBuffer> level_transforms;
    std::uint32_t level_custom = 0;            // its table entries' first (the level BLAS)
    std::vector<std::uint32_t> blas_custom;    // each primitive BLAS's entry
    std::vector<std::int64_t> ray_uv_first;    // each cut-out draw's UVs' first (-1 not yet, -2 none)
    std::uint32_t level_entries = 0;           // the level BLAS's entries (from level_custom)
    // The surfaces rays meet: each draw's normals in the BLAS's own space,
    // as the level BLAS has them (its rest pose) and as its own BLAS (the
    // mesh's) has them (-1 not yet, -2 none); its draws' materials, one
    // each in a row (-1 not yet, -2 none).
    std::vector<std::int64_t> hit_normals_level, hit_normals_own;
    std::int64_t hit_material_first = -1;
    // Each cut-out draw's opacity micromap (opacity_micromap.hpp; none: not
    // made, or not a mask), and whether it was tried.
    std::vector<WGPUOpacityMicromap> ray_omm;
    std::vector<std::uint8_t> ray_omm_tried;
    std::vector<std::shared_ptr<MicromapJob>> ray_omm_job; // its bake while on the worker
#endif

    ~Impl() {
#ifdef OPENRTS_HAS_RAY_QUERY
        for (const auto b : blas) {
            if (b) wgpuBlasRelease(b);
        }
        for (const auto b : level_blas) {
            if (b) wgpuBlasRelease(b);
        }
        for (const auto b : level_transforms) {
            if (b) wgpuBufferRelease(b);
        }
        for (const auto o : ray_omm) {
            if (o) wgpuOpacityMicromapRelease(o);
        }
        // Its ranges of the ray scene's tables back (after the GPU is done:
        // a retired model goes once its frames are).
        auto& scene = detail::RayScene::get();
        for (std::size_t i = 0; i < draws.size(); ++i) {
            const auto triangles = static_cast<std::uint32_t>(draws[i].ray_normals.size());
            if (i < ray_uv_first.size() && ray_uv_first[i] >= 0)
                scene.release_uvs(static_cast<std::uint32_t>(ray_uv_first[i]), static_cast<std::uint32_t>(draws[i].ray_uvs.size() / 2));
            if (i < hit_normals_level.size() && hit_normals_level[i] >= 0) scene.release_normals(static_cast<std::uint32_t>(hit_normals_level[i]), triangles);
            if (i < hit_normals_own.size() && hit_normals_own[i] >= 0) scene.release_normals(static_cast<std::uint32_t>(hit_normals_own[i]), triangles);
            if (i < blas_custom.size() && blas_custom[i] != 0) scene.release_entries(blas_custom[i], 1);
        }
        if (level_custom != 0) scene.release_entries(level_custom, level_entries);
        if (hit_material_first >= 0) scene.release_materials(static_cast<std::uint32_t>(hit_material_first), static_cast<std::uint32_t>(draws.size()));
#endif
        // Its slots back to the pages (a queue write after the frames using them).
        if (pools) {
            if (!material_own) pools->free_materials(material_range);
            if (!unlit_own) pools->free_materials(unlit_range);
        }
        live_pick_bytes -= pick_bytes;
    }
};

RenderModel::RenderModel() = default;
RenderModel::~RenderModel() = default;
RenderModel::RenderModel(RenderModel&&) noexcept = default;
RenderModel& RenderModel::operator=(RenderModel&&) noexcept = default;

RenderModel::operator bool() const noexcept {
    return static_cast<bool>(impl_);
}

ModelBounds RenderModel::bounds() const noexcept {
    return impl_ ? impl_->bounds : ModelBounds{};
}

const core::VirtualPath& RenderModel::source() const noexcept {
    static const core::VirtualPath none;
    return impl_ ? impl_->source : none;
}

bool RenderModel::made_for_experimental() const noexcept {
    return impl_ && impl_->experimental;
}

bool RenderModel::made_for_editor() const noexcept {
    return impl_ && impl_->editor;
}

std::vector<std::string> RenderModel::dependency_keys() const {
    return impl_ ? impl_->dependencies : std::vector<std::string>{};
}

const assets::Model* RenderModel::rig() const noexcept {
    return impl_ ? impl_->rig.get() : nullptr;
}

std::shared_ptr<const anim::Rig> RenderModel::skeleton() const noexcept {
    return impl_ && impl_->rig ? impl_->rig->rig : nullptr;
}

std::span<const assets::MirrorFace> RenderModel::mirrors() const noexcept {
    return impl_ ? std::span<const assets::MirrorFace>{impl_->mirrors} : std::span<const assets::MirrorFace>{};
}

assets::TailDiscPlaces RenderModel::tail_discs() const noexcept {
    return impl_ ? impl_->tail_discs : assets::TailDiscPlaces{};
}

bool RenderModel::has_pick_mesh() const noexcept {
    return impl_ && !impl_->pick_triangles.empty();
}

std::optional<float> RenderModel::ray_hit(const glm::vec3& origin, const glm::vec3& direction) const noexcept {
    if (!impl_) return std::nullopt;
    const auto& points = impl_->pick_points;
    const auto& triangles = impl_->pick_triangles;
    // Möller-Trumbore, both faces (a shape's single-sided parts are seen
    // from either side through the camera as often as not).
    std::optional<float> nearest;
    for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
        const auto& a = points[triangles[i]];
        const glm::vec3 ab = points[triangles[i + 1]] - a;
        const glm::vec3 ac = points[triangles[i + 2]] - a;
        const glm::vec3 p = glm::cross(direction, ac);
        const float det = glm::dot(ab, p);
        if (std::abs(det) < 1e-12f) continue;
        const float inverse = 1.0f / det;
        const glm::vec3 s = origin - a;
        const float u = glm::dot(s, p) * inverse;
        if (u < 0.0f || u > 1.0f) continue;
        const glm::vec3 q = glm::cross(s, ab);
        const float v = glm::dot(direction, q) * inverse;
        if (v < 0.0f || u + v > 1.0f) continue;
        const float t = glm::dot(ac, q) * inverse;
        if (t >= 0.0f && (!nearest || t < *nearest)) nearest = t;
    }
    return nearest;
}

std::span<const glm::vec3> RenderModel::panes() const noexcept {
    return impl_ ? std::span<const glm::vec3>{impl_->panes} : std::span<const glm::vec3>{};
}

std::optional<formats::ShapeWheel> RenderModel::wheel(const std::size_t node) const noexcept {
    if (!impl_ || node >= impl_->wheels.size() || !impl_->wheels[node].drawn()) return std::nullopt;
    return impl_->wheels[node];
}

std::uint32_t RenderModel::alternative_texture() const noexcept { return impl_ ? impl_->alternative_texture : 0u; }


const std::vector<ModelPrimitive>& RenderModel::primitives() const noexcept {
    static const std::vector<ModelPrimitive> none;
    return impl_ ? impl_->primitives : none;
}

const std::vector<float>& RenderModel::level_distances() const noexcept {
    static const std::vector<float> none;
    return impl_ ? impl_->level_distances : none;
}

const std::vector<std::string>& RenderModel::material_messages() const noexcept {
    static const std::vector<std::string> none;
    return impl_ ? impl_->material_messages : none;
}

const std::vector<std::string>& RenderModel::texture_key() const noexcept {
    static const std::vector<std::string> none;
    return impl_ ? impl_->texture_key : none;
}

const std::vector<std::string>& RenderModel::texture_folders() const noexcept {
    static const std::vector<std::string> none;
    return impl_ ? impl_->texture_folders : none;
}

const std::vector<formats::ShapeLight>& RenderModel::lights() const noexcept {
    static const std::vector<formats::ShapeLight> none;
    return impl_ ? impl_->lights : none;
}

const std::optional<formats::PickupDescription>& RenderModel::pickup() const noexcept {
    static const std::optional<formats::PickupDescription> none;
    return impl_ ? impl_->pickup : none;
}

void RenderModel::set_lights(std::vector<formats::ShapeLight> lights) {
    if (impl_) impl_->lights = std::move(lights);
}

ModelAnimationInfo RenderModel::animation() const noexcept {
    if (!impl_ || !impl_->rig || impl_->rig->animations.empty()) return {};
    const auto& animation = impl_->rig->animations.front();
    return {.frame_count = animation.frame_count, .frame_rate = animation.frame_rate};
}

struct ModelRenderer::Impl {
    struct QueuedModel {
        RenderModel::Impl* model = nullptr;
        ModelTransform transform{};
        // Distance level drawn for this instance.
        std::uint8_t level = 0;
        // Its texture overrides in `frame_overrides` (first, count).
        std::uint32_t overrides = 0, override_count = 0;
        // Its unlit and hidden nodes in `frame_unlit` / `frame_hidden` (first, count).
        std::uint32_t unlit = 0, unlit_count = 0;
        std::uint32_t hidden = 0, hidden_count = 0;
        // RTS pass 3 (the cab): drawn last, in the shape's order.
        bool last_pass = false;
        // A shadow caster out of view: drawn in the shadow passes only.
        bool shadow_only = false;
        // The world object's StaticFlags and whether it is a transfer: its
        // RTS object pass (rts::object_pass, 0x4E0BFC).
        std::uint32_t static_flags = 0;
        bool transfer = false;
        std::uint32_t owner = 0; // set_owner
        std::uint32_t material = 0; // set_material: its slot + 1, 0 none
        std::int32_t portal = 0; // set_portal
        bool moving = false;     // set_moving
        bool train = false;      // set_train
        bool forest = false;     // set_forest
        // First of this instance's animated local matrices in
        // `frame_locals`, or -1 for the model's rest pose; how many.
        std::ptrdiff_t matrices = -1;
        std::size_t matrix_count = 0;
        std::uint64_t pose = 0; // BonePose::stamp; 1: at rest, 0: by its matrices
        // Its place in the instances' buffer: the still objects first, by
        // their places in set_still()'s list, then the frame's own.
        std::uint32_t slot = 0;
        // What it draws (draw_list), as found last, and of which lists.
        std::uint8_t list_level = 0;
        const RenderModel::Impl::DrawLists::List* list = nullptr;
        std::uint64_t list_made = 0;
    };

    WGPUDevice device = nullptr;
    WGPUBindGroupLayout material_layout = nullptr;
    // The models' shared vertex, index and material pages and bindings.
    std::shared_ptr<ModelPools> pools;
    WGPUBindGroupLayout frame_layout = nullptr;
    std::array<std::array<WGPURenderPipeline, pipeline_variant_count>, shading_path_count> pipelines{};
    std::array<std::array<WGPURenderPipeline, pipeline_variant_count>, shading_path_count> pipelines_two_sided{};
    bool face_culling = true;
    ShadingPath shading = ShadingPath::rts_compatible;
    // The experimental path chosen once in this run: models are made with its
    // maps and ray data from then on (create_draws, on loading threads too).
    std::atomic<bool> experimental_resources{false};
    // The inspector or the editor opened once in this run: models are made
    // with the meshes they choose by from then on.
    std::atomic<bool> editor_resources{false};
    bool batching = true;
    std::map<rts::TextureFilter, WGPUSampler> samplers;
    // create_model() runs on loading threads too (ModelLibrary): the texture
    // cache and the samplers made on first use are shared, under this lock.
    mutable std::mutex shared_mutex;
    WgpuTextureUploadResult black_texture;
    // The material maps' stand-ins (PBR stage 4): ORM white (the numbers as
    // they are), a flat normal.
    WgpuTextureUploadResult white_texture;
    WgpuTextureUploadResult flat_normal_texture;
    WGPUTextureView white_view = nullptr;
    WGPUTextureView flat_normal_view = nullptr;
    // The experimental path's pipelines for models with tangents.
    std::array<WGPURenderPipeline, pipeline_variant_count> tangent_pipelines{};
    std::array<WGPURenderPipeline, pipeline_variant_count> tangent_pipelines_two_sided{};
    // The thin wires' (PipelineKey::thin_wire), by tangents, faces culled
    // (0) or not (1) and depth written; all made or none used.
    std::array<std::array<std::array<WGPURenderPipeline, 2>, 2>, 2> wire_pipelines{};
    bool wire_pipelines_ready = false;
    // The RTS path's, for openRTS's own contact line (RenderModel::Impl::own_wires).
    std::array<WGPURenderPipeline, 2> rts_wire_pipelines{};
    bool rts_wires_ready = false;
    // The short pipelines of ordinary primitives (PipelineKey::plain), faces
    // culled: by the state (none blended and alpha-tested both: no such
    // primitive), the cut-outs' shading after their depth, the thin wires'
    // that write depth; all made or none used. One set for the models with
    // tangents too: a primitive without a normal map reads none.
    std::array<WGPURenderPipeline, pipeline_variant_count> plain_pipelines{};
    WGPURenderPipeline plain_equal = nullptr;
    WGPURenderPipeline plain_wire = nullptr;
    bool plain_ready = false;
    // Whether this frame may use them (prepare); the glass alone takes the
    // ordinary ones in rain or snow.
    bool plain_frame = false;
    bool plain_glass = false;
    std::size_t last_plain = 0;
    // The short pipelines' shader leaves out openRTS's material maps and
    // mask layers, the portals and a script mod's colours: a primitive with
    // none of them.
    [[nodiscard]] bool plain_for(const QueuedModel& queued, const RenderModel::Impl::Draw& draw, const PipelineKey& key) const {
        if (!plain_frame || queued.portal != 0 || queued.material != 0) return false;
        if (draw.orm_view || draw.normal_view || draw.emissive_view || draw.height_view || draw.snow_view || draw.mask_view) return false;
        if (key.thin_wire) return key.depth_write;
        return !key.blend || (plain_glass && !key.alpha_test);
    }
    // The benchmark's study of the cut-outs (benchmark_cutout_study, made
    // then alone), by faces culled or not and tangents: the alpha test
    // early; the last main pass's cut-outs counted.
    bool study_ready = false;
    std::array<std::array<std::array<WGPURenderPipeline, pipeline_variant_count>, 2>, 2> study_early{};
    // The cut-outs' depth first (cutout_depth_first), by faces culled or
    // not and tangents: their depth alone with the alpha test, their
    // shading with the depth EQUAL.
    bool depth_first_ready = false;
    std::array<std::array<WGPURenderPipeline, 2>, 2> depth_first_prepass{};
    std::array<std::array<WGPURenderPipeline, 2>, 2> depth_first_equal{};
    // The cab's depth first (render_cab_depth): its opaque primitives'
    // depth, no alpha test (fs_prepass with alpha_test off), by faces
    // culled or not and tangents; its alpha-tested ones' with
    // depth_first_prepass. The pass render_cab_depth drew into this frame
    // (render() takes it: the cab's cut-outs shaded with depth_first_equal
    // there).
    bool cab_depth_ready = false;
    std::array<std::array<WGPURenderPipeline, 2>, 2> cab_depth_opaque{};
    WGPURenderPassEncoder cab_depth_pass = nullptr;
    CutoutStats cutout_frame;
    WGPUTextureView black_view = nullptr;

    // Per-frame data: lights and camera, the drawn instances, the instance
    // index runs of the draw calls and animated local matrices.
    WGPUBuffer frame_buffer = nullptr;
    WGPUBuffer instance_buffer = nullptr;
    WGPUBuffer id_buffer = nullptr;
    WGPUBuffer local_buffer = nullptr;
    std::uint64_t instance_capacity = 0;
    std::uint64_t id_capacity = 0;
    std::uint64_t local_capacity = 0;
    WGPUBindGroup frame_binding = nullptr;
    // Multi-draw indirect: the arguments of every primitive drawn (the main
    // pass's first, then a region per depth slot), and whether the device
    // takes a first instance in them (IndirectFirstInstance) and it is on.
    WGPUBuffer indirect_buffer = nullptr;
    std::uint64_t indirect_capacity = 0;
    std::size_t depth_indirect_base = 0;
    bool multi_draw_supported = false;
    bool bc_textures = false; // the device takes BC1 (DXT1 ACE as they are)
    bool multi_draw = true;
    [[nodiscard]] bool use_multi_draw() const noexcept { return multi_draw && multi_draw_supported && indirect_buffer; }
    std::size_t last_commands = 0;

    // The frame's prepared draws (prepare()).
    struct Batch {
        const RenderModel::Impl::Draw* draw;
        const RenderModel::Impl* model;
        PipelineKey pipeline;
        std::uint32_t first;
        std::uint32_t count;
        bool translucent = false; // the RTS translucent pass / the experimental blended phase, or later
        WGPUBindGroup binding = nullptr;
        bool last = false;        // the cab (RTS pass 3)
        // What it is in the main pass's split (GpuGroup: models, cutouts,
        // forests, trains; the translucent and the cab's go by their flags).
        std::uint8_t group = 0;
        const void* buffers = nullptr; // its geometry's (GpuGeometry::buffers)
    };
    struct DepthBatch {
        const RenderModel::Impl::Draw* draw = nullptr;
        const RenderModel::Impl* model = nullptr;
        WGPUBindGroup binding = nullptr;
        bool alpha_test = false;
        bool shadow_only = false; // a caster out of view: shadow passes only
        bool moving = false;      // its instances move (set_moving)
        bool train = false;       // they are trains' (set_train)
        // Its instances: depth_instances[first, first + count), culled per
        // depth pass (render_depth).
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };
    // Each queued instance's bounding sphere in world space (centre, radius).
    std::vector<glm::vec4> instance_spheres;
    std::vector<std::uint32_t> instance_owners; // set_owner, by instance
    std::vector<std::int32_t> instance_portals; // set_portal, by instance
    // Instance ids of the depth passes: after the main draws' ids, a region
    // of `depth_id_total` per slot.
    std::size_t depth_id_base = 0;
    std::size_t depth_id_total = 0;
    std::vector<Batch> batches;
    std::vector<DepthBatch> depth_batches;
    bool prepared = false;
    bool uploaded = false;
    // Whether depth passes are wanted this frame (set_depth_passes), and the
    // workers for the frame's per-instance data (set_task_pool).
    bool depth_passes = true;
    bool pick_wanted = false; // set_pick
    bool cover_wanted = false; // set_cover
    TaskPool* pool = nullptr;

    // Depth-only passes: a view-projection per slot (dynamic offset).
    static constexpr std::uint32_t depth_slots = ModelRenderer::depth_slots;
    bool submit_moving = false; // set_moving
    bool submit_train = false;  // set_train
    bool stochastic_alpha = false; // set_stochastic_alpha
    bool stochastic_except_trains = false;
    float texture_lod_bias = 0.0f;  // set_texture_lod_bias
    float thin_wires = 0.0f;        // set_thin_wires: the half width per metre of depth (0 off)
    std::uint32_t stochastic_frame = 0;
    std::uint64_t moving_signature = 0;
    std::uint64_t moving_signature_outside = 0; // without the cab (RTS pass 3)
    static constexpr std::uint64_t depth_stride = 256;
    WGPUBindGroupLayout depth_layout = nullptr;
    WGPUBuffer depth_buffer = nullptr;
    WGPUBindGroup depth_binding = nullptr;
    // Shadow opaque, shadow cut-out; camera opaque, cut-out (culled), then
    // two-sided; then the camera's four again for instances seen through a
    // portal (set_portal); then the editor's pick's four (DepthPassKind::pick).
    // 0, 1 the shadows'; 2-9 the camera's; 10-13 the pick's; 14-21 the
    // camera's with the surfaces (DepthPassKind::camera_surfaces).
    std::array<WGPURenderPipeline, 22> depth_pipelines{};
    [[nodiscard]] WGPURenderPipeline depth_pipeline(const bool shadow, const bool cutout, const bool portal = false, const bool pick = false,
                                                    const bool surfaces = false) const {
        if (shadow) return depth_pipelines[cutout ? 1 : 0];
        if (pick) return depth_pipelines[10 + (cutout ? 1 : 0) + (face_culling ? 0 : 2)];
        return depth_pipelines[(surfaces ? 14 : 2) + (cutout ? 1 : 0) + (face_culling ? 0 : 2) + (portal ? 4 : 0)];
    }

    // Group 2 of the experimental path: the viewer's SceneEffects, or a
    // built-in one with every effect off.
    WGPUBindGroupLayout effects_layout = nullptr;
    WGPUBindGroup effects_binding = nullptr;
    bool effects_ordinary = false; // set_effects
    std::unique_ptr<SceneEffects> fallback_effects;
    [[nodiscard]] WGPUBindGroup effects_group() {
        if (effects_binding) return effects_binding;
        if (!fallback_effects) fallback_effects = std::make_unique<SceneEffects>(device);
        return fallback_effects->bind_group();
    }

    ModelFrameContext frame{};
    // The frame's instances, in the order they were submitted: still objects
    // (submit_still, kept in `still`) and its own (the first own_count).
    std::vector<QueuedModel*> queue;
    std::deque<QueuedModel> own; // its entries kept between frames
    std::size_t own_count = 0;
    // The one submitted last, for what is said of it after (set_owner()):
    // none, or a still object, which has all that itself.
    [[nodiscard]] QueuedModel* last_own() {
        return queue.empty() || own_count == 0 || queue.back() != &own[own_count - 1] ? nullptr : queue.back();
    }
    // The still objects (set_still) and their part of the instances' buffer:
    // on the card but those of `still_changed`, or all of it to be sent.
    struct Still {
        RenderModel* source = nullptr;
        std::uint64_t number = 0; // RenderModel::Impl::number its data are of
        QueuedModel queued;
    };
    std::vector<Still> still;
    std::vector<GpuInstance> still_data;
    std::vector<std::uint8_t> still_rings; // GpuInstance::ring of each
    std::vector<std::uint32_t> still_drawn;   // this frame
    std::vector<std::uint32_t> still_changed;
    // Their other halves (carry_over).
    std::vector<Still> still_spare;
    std::vector<GpuInstance> still_data_spare;
    std::vector<std::uint8_t> still_rings_spare;
    std::vector<glm::vec4> instance_spheres_spare;
    bool still_whole = false;
    bool still_ringed = false; // some of them in a ring but the first
    // An instance as the shaders take it (its ring apart) and its bounding sphere.
    [[nodiscard]] static std::pair<GpuInstance, glm::vec4> data_of(const QueuedModel& queued) {
        const auto& bounds = queued.model->bounds;
        const auto centre = glm::vec3{queued.transform * glm::vec4{bounds.center, 1.0f}};
        const float scale = (std::max)({glm::length(glm::vec3{queued.transform[0]}), glm::length(glm::vec3{queued.transform[1]}),
                                        glm::length(glm::vec3{queued.transform[2]})});
        // transpose(inverse()) of the 3 x 3 part: the shaders take only
        // the normal matrix's xyz rows (with w = 1), where it is the same.
        return {{
                    .transform = queued.transform,
                    .normal = glm::mat4{glm::inverseTranspose(glm::mat3{queued.transform})},
                    .locals = static_cast<std::int32_t>(queued.matrices),
                    .ring = 0,
                    .flags = (queued.transfer ? 1 : 0) | (queued.train ? 2 : 0) | (queued.last_pass ? 4 : 0)
                             | static_cast<std::int32_t>(queued.material << 8),
                    .portal = queued.portal,
                },
                glm::vec4{centre, bounds.radius * scale}};
    }
    // The distance level an instance is drawn at (MSTS rule, PROBABLE for
    // RTS): the first level whose dlevel_selection reaches the camera
    // distance to the model's centre; beyond all of them the last level.
    [[nodiscard]] std::uint8_t level_at(const std::vector<float>& distances, const glm::vec3& centre) const {
        const float distance = glm::distance(centre, frame.camera_position);
        for (std::size_t i = 0; i < distances.size(); ++i)
            if (distance <= distances[i]) return static_cast<std::uint8_t>(i);
        return static_cast<std::uint8_t>(distances.size() - 1);
    }
    // Generations drawn this frame stay alive until the next begin_frame().
    std::vector<std::shared_ptr<const RenderModel::Impl>> frame_models;
    std::uint64_t frame_stamp = 0; // this frame's, no other renderer's nor another frame's
    void hold(const std::shared_ptr<RenderModel::Impl>& model) {
        if (model->held_in == frame_stamp) return;
        model->held_in = frame_stamp;
        frame_models.push_back(model);
    }
    std::vector<GpuLocal> frame_locals;
    std::size_t frame_posed = 0; // the instances in view that bones hold
    std::array<WGPURenderPipeline, 4> motion_pipelines{}; // render_motion: +1 cut out, +2 both faces
    // prepare()'s arrays, kept between frames for their capacity: once a
    // scene has been seen, a frame allocates nothing for them.
    //
    // The main draws: the phases of the main pass. RTS's object passes -2..2
    // (rts::transfer_pass and on), its pass 3 (the cab) in two parts, the
    // opaque and alpha-tested primitives, then the blended; the experimental
    // path's opaque, alpha-tested, widened wires and blended ones, then the cab
    // so too.
    static constexpr std::size_t main_phases = 7;
    static constexpr std::uint8_t cab_phase = 5; // the first of the cab's two
    enum ExperimentalPhase : std::uint8_t { opaque_phase = 0, masked_phase = 1, wires_phase = 2, blended_phase = 3 };
    // A primitive drawn in the order it comes (blended, or not writing
    // depth, or the cab's), not grouped.
    struct Ordered {
        const RenderModel::Impl::Draw* draw;
        const RenderModel::Impl* model;
        WGPUBindGroup binding;
        PipelineKey pipeline;
        std::uint8_t kind; // GpuGroup, when the main pass is split
        std::uint32_t instance;
        std::uint32_t slot;      // its MaterialUniform (slot_for)
        float distance2;         // the experimental path's blended ones': from the eye
    };
    std::array<std::vector<Ordered>, main_phases> frame_ordered;
    // The grouped ones: each one's group and its id entry, as they come.
    std::vector<std::uint32_t> frame_item_groups;
    std::vector<IdEntry> frame_item_ids;
    std::shared_ptr<detail::DrawGroups> draw_groups = std::make_shared<detail::DrawGroups>();
    // What a group's draw is, by its number: its first and count are the frame's.
    struct GroupDraw {
        Batch batch;
        IndirectDraw indirect;
    };
    std::vector<GroupDraw> group_draws;
    std::vector<std::uint32_t> group_cursors; // where the frame's next id of each goes
    std::uint32_t draw_mode = UINT32_MAX;     // how the lists were made (list_mode)
    // Whether the main pass is split into its groups (GpuPassTimer).
    bool split_frame = false;
    bool widen_frame = false; // thin wires widened (set_thin_wires)
    std::vector<IdEntry> frame_ids;
    std::vector<IndirectDraw> frame_indirect;
    std::vector<GpuInstance> frame_instances;
    // Batching the depth draws (on a worker, at the same time): each depth
    // primitive's instance and group, in order; per group the next one.
    struct DepthScratch {
        GroupTable table;
        std::vector<std::uint32_t> instance;
        std::vector<std::uint32_t> group;
        std::vector<std::uint32_t> cursor;
    } depth_scratch;
    // The depth batches' instances, a range per batch.
    std::vector<std::uint32_t> depth_instances;
    std::size_t last_primitives = 0;
    std::size_t last_draw_calls = 0;
    std::size_t last_instances = 0;

    // Uploaded textures by virtual path key; models hold the strong references.
    std::unordered_map<std::string, std::weak_ptr<const GpuTexture>> texture_cache;
    std::vector<TextureOverride> frame_overrides;
    std::vector<std::int32_t> frame_unlit;
    std::vector<std::int32_t> frame_hidden;
    // The script mods' colours this frame (set_material): tint, emission.
    std::vector<std::pair<glm::vec3, glm::vec3>> frame_materials;
    // Whether a queued instance leaves this draw out (a hidden node's own primitive).
    [[nodiscard]] bool hides(const QueuedModel& queued, const RenderModel::Impl::Draw& draw) const {
        for (std::uint32_t k = 0; k < queued.hidden_count; ++k) {
            if (frame_hidden[queued.hidden + k] == draw.range.node) return true;
        }
        return false;
    }
    // A draw's MaterialUniform with the given light material.
    [[nodiscard]] static MaterialUniform material_uniform(const RenderModel::Impl::Draw& draw, const std::int32_t light_material) {
        const auto surface = draw.has_material ? draw.surface : rts_surface_material(light_material);
        return {
            .local = draw.world,
            .local_normal = glm::transpose(glm::inverse(draw.world)),
            .light_material = light_material,
            .named_shader = static_cast<std::int32_t>(draw.material.shader_uniform),
            .matrix_index = draw.bones_from >= 0 ? draw.bones_from : draw.range.node,
            .lod_bias = draw.material.lod_bias,
            .surface = {surface.roughness, surface.metallic, surface.reflectance, surface.specular},
            .base_color = {draw.base_color.x, draw.base_color.y, draw.base_color.z, draw.base_color.w},
            .emissive = {draw.emissive.x, draw.emissive.y, draw.emissive.z, draw.emissive.w},
            .maps = {draw.maps.x, draw.maps.y, draw.maps.z, draw.maps.w},
            .height = {draw.height.x, draw.height.y, draw.height.z, draw.height.w},
            // w: a cut-out's alpha a texel passes over (the drawing's and the
            // depth passes': RTS's 0.3, a blended one's 0.9, a material's).
            .extent = {draw.extent, draw.snow_view ? 1.0f : 0.0f, draw.label ? 1.0f : 0.0f, draw.alpha_cutoff},
            .cut_out = {draw.lit_as_solid ? 1.0f : 0.0f, draw.kept_inside},
            .mip_cut = {static_cast<std::uint32_t>(draw.mip_cut[0]) | (static_cast<std::uint32_t>(draw.mip_cut[1]) << 8)
                            | (static_cast<std::uint32_t>(draw.mip_cut[2]) << 16) | (static_cast<std::uint32_t>(draw.mip_cut[3]) << 24),
                        static_cast<std::uint32_t>(draw.mip_cut[4]) | (static_cast<std::uint32_t>(draw.mip_cut[5]) << 8)
                            | (static_cast<std::uint32_t>(draw.mip_cut[6]) << 16) | (static_cast<std::uint32_t>(draw.mip_cut[7]) << 24)},
            .layers = {{draw.layers[0].x, draw.layers[0].y, draw.layers[0].z, draw.layers[0].w},
                       {draw.layers[1].x, draw.layers[1].y, draw.layers[1].z, draw.layers[1].w},
                       {draw.layers[2].x, draw.layers[2].y, draw.layers[2].z, draw.layers[2].w},
                       {draw.layers[3].x, draw.layers[3].y, draw.layers[3].z, draw.layers[3].w}},
            .layer_data = {draw.layer_data[0], draw.layer_data[1], draw.layer_data[2], draw.layer_data[3]},
        };
    }

    // Whether a queued instance draws this draw unlit: its node is unlit
    // (RTS node flag 0x40), or a texture override of its image says so (a
    // cab TextureChange, RTS prim_state flag 0x100, 0x4AC17C).
    [[nodiscard]] bool draws_unlit(const QueuedModel& queued, const RenderModel::Impl::Draw& draw) const {
        for (std::uint32_t k = 0; k < queued.unlit_count; ++k) {
            if (frame_unlit[queued.unlit + k] == draw.range.node) return true;
        }
        if (draw.image == UINT32_MAX) return false;
        for (std::uint32_t k = 0; k < queued.override_count; ++k) {
            const auto& o = frame_overrides[queued.overrides + k];
            if (o.image == draw.image && o.unlit) return true;
        }
        return false;
    }

    // The binding a queued instance's draw is drawn with: its texture
    // override and/or unlit node, else the draw's own.
    [[nodiscard]] WGPUBindGroup binding_for(const QueuedModel& queued, const RenderModel::Impl::Draw& draw) {
        const GpuTexture* texture = nullptr;
        std::shared_ptr<const GpuTexture> held;
        if (draw.image != UINT32_MAX) {
            for (std::uint32_t k = 0; k < queued.override_count; ++k) {
                const auto& o = frame_overrides[queued.overrides + k];
                if (o.image != draw.image || !o.texture || !o.texture->view) continue;
                texture = o.texture.get();
                held = o.texture;
                break;
            }
        }
        const bool unlit = draws_unlit(queued, draw);
        if (!texture && !unlit) return draw.binding;
        const auto& model = *queued.model;
        if (unlit && !model.unlit_range.page) {
            std::vector<std::byte> materials(std::size_t{model.slot_count} * material_stride);
            for (const auto& each : model.draws) {
                const auto uniform = material_uniform(each, night_texture_material);
                std::memcpy(materials.data() + std::size_t{each.slot - model.material_range.base} * material_stride, &uniform,
                            sizeof(uniform));
            }
            if (const auto range = pools->place_materials(materials.data(), model.slot_count, material_stride)) {
                model.unlit_range = *range;
            } else {
                model.unlit_own = std::make_unique<MaterialPage>(model.slot_count);
                model.unlit_own->buffer = create_buffer(device, WGPUBufferUsage_Storage, materials.size(), materials.data());
                model.unlit_range = {model.unlit_own.get(), 0, model.slot_count};
            }
            if (!model.unlit_range.page->buffer) {
                model.unlit_range = {};
                model.unlit_own.reset();
                return draw.binding;
            }
        }
        const auto binding = model_binding(model, texture ? texture->view : draw.view, draw, unlit);
        if (held && std::find(model.variant_textures.begin(), model.variant_textures.end(), held) == model.variant_textures.end())
            model.variant_textures.push_back(held);
        return binding ? binding : draw.binding;
    }
    // The draw's MaterialUniform slot for this instance: an unlit one's
    // (draws_unlit) in the model's unlit range (after binding_for made it).
    [[nodiscard]] std::uint32_t slot_for(const QueuedModel& queued, const RenderModel::Impl::Draw& draw) const {
        const auto& model = *queued.model;
        if (!model.unlit_range.page || !draws_unlit(queued, draw)) return draw.slot;
        return model.unlit_range.base + (draw.slot - model.material_range.base);
    }
    // The binding for a model's draw with a texture, filter and unlit (its
    // material page): every draw of every model with the same page and
    // textures shares it (ModelPools), made when first asked for.
    [[nodiscard]] WGPUBindGroup model_binding(const RenderModel::Impl& model, const WGPUTextureView view,
                                              const RenderModel::Impl::Draw& draw, const bool unlit) {
        const auto filter = draw.material.filter;
        const auto orm = draw.orm_view ? draw.orm_view : white_view;
        const auto normal = draw.normal_view ? draw.normal_view : flat_normal_view;
        const auto emissive = draw.emissive_view ? draw.emissive_view : black_view;
        const auto height = draw.height_view ? draw.height_view : white_view;
        const auto snow = draw.snow_view ? draw.snow_view : black_view;
        const auto mask = draw.mask_view ? draw.mask_view : black_view;
        const MaterialPage* page = unlit ? model.unlit_range.page : model.material_range.page;
        if (!page || !page->buffer || !view) return nullptr;
        const BindingKey key{page, view, orm, normal, emissive, height, snow, mask, static_cast<int>(filter)};
        if (const auto it = model.bindings.find(key); it != model.bindings.end()) return it->second->group;
        const auto buffer = page->buffer;
        const auto shared = pools->binding(key, [&] {
        std::array<WGPUBindGroupEntry, 9> entries{};
        entries[8].binding = 8;
        entries[8].textureView = mask;
        entries[7].binding = 7;
        entries[7].textureView = snow;
        entries[6].binding = 6;
        entries[6].textureView = height;
        entries[3].binding = 3;
        entries[3].textureView = orm;
        entries[4].binding = 4;
        entries[4].textureView = normal;
        entries[5].binding = 5;
        entries[5].textureView = emissive;
        entries[0].binding = 0;
        entries[0].textureView = view;
        entries[1].binding = 1;
        entries[1].sampler = sampler(filter);
        entries[2].binding = 2;
        entries[2].buffer = buffer;
        entries[2].offset = 0;
        entries[2].size = page->slots * material_stride;
        const WGPUBindGroupDescriptor descriptor{.layout = material_layout, .entryCount = entries.size(), .entries = entries.data()};
        // An invalid one (a resource in it not made: the video memory short)
        // is not kept: a frame with it could not be submitted.
        const GpuErrorCheck check;
        WGPUBindGroup group = wgpuDeviceCreateBindGroup(device, &descriptor);
        if (group && check.failed()) {
            wgpuBindGroupRelease(group);
            group = nullptr;
        }
        return group;
        });
        if (!shared) return nullptr;
        model.bindings.emplace(key, shared);
        return shared->group;
    }
    // What an instance is in the main pass's split (GpuGroup), 0 without it.
    [[nodiscard]] std::uint8_t kind_of(const QueuedModel& queued, const PipelineKey& pipeline) const noexcept {
        if (!split_frame) return 0;
        if (queued.train) return static_cast<std::uint8_t>(GpuGroup::trains);
        if (queued.forest) return static_cast<std::uint8_t>(GpuGroup::forests);
        return static_cast<std::uint8_t>(pipeline.alpha_test ? GpuGroup::cutouts : GpuGroup::models);
    }
    // The group of a model's primitive with a pipeline and a binding, made
    // when first asked for. The model's draw_lists are of this epoch (draw_list).
    [[nodiscard]] std::uint32_t group_for(const RenderModel::Impl& model, const RenderModel::Impl::Draw& draw, const PipelineKey pipeline,
                                          const std::uint8_t phase, const std::uint8_t kind, const WGPUBindGroup binding) {
        const auto index = static_cast<std::uint8_t>(pipeline.index());
        const auto [found, added] = model.draw_lists.known.try_emplace({&draw, binding, phase | (std::uint32_t{kind} << 8) | (std::uint32_t{index} << 16)},
                                                                       detail::DrawGroups::none);
        if (!added) return found->second;
        const auto& geometry = *model.geometry;
        const auto group = draw_groups->add({.phase = phase,
                                             .kind = kind,
                                             .pipeline = index,
                                             .buffers = geometry.buffers(),
                                             .binding = binding,
                                             .model = &model,
                                             .draw = static_cast<std::uint32_t>(&draw - model.draws.data())});
        found->second = group;
        if (group >= group_draws.size()) group_draws.resize(std::size_t{group} + 1);
        const bool translucent = phase >= (shading == ShadingPath::rts_compatible ? 4 : static_cast<int>(wires_phase));
        group_draws[group] = {.batch = {&draw, &model, pipeline, 0, 0, translucent, binding, phase >= cab_phase, kind, geometry.buffers()},
                              .indirect = {draw.range.index_count, 0, draw.range.first_index + geometry.first_index(), geometry.base_vertex(), 0}};
        return group;
    }
    // What an instance draws and in which phases (prepare()), by its distance
    // level and what decides its pass, the model's own list for each.
    [[nodiscard]] const RenderModel::Impl::DrawLists::List& draw_list(QueuedModel& queued) {
        const auto& model = *queued.model;
        auto& kept = model.draw_lists;
        if (kept.groups != draw_groups || kept.epoch != draw_groups->epoch()) {
            kept.forget();
            kept.groups = draw_groups;
            kept.epoch = draw_groups->epoch();
            static std::atomic<std::uint64_t> made{0};
            kept.made = made.fetch_add(1, std::memory_order_relaxed) + 1;
        }
        // A still object's, found in a frame before.
        if (queued.list && queued.list_made == kept.made && queued.list_level == queued.level) return *queued.list;
        const auto& list = find_draw_list(queued);
        queued.list = &list;
        queued.list_made = kept.made;
        queued.list_level = queued.level;
        return list;
    }
    [[nodiscard]] const RenderModel::Impl::DrawLists::List& find_draw_list(const QueuedModel& queued) {
        const auto& model = *queued.model;
        auto& kept = model.draw_lists;
        const bool rts_path = shading == ShadingPath::rts_compatible;
        // RTS object passes -2..3 (0x408574): transfers (-2), Terrain-flagged
        // objects (-1), Global ones' depthless primitives (0), every model in
        // pass 1 and, with translucent primitives, again in 2; the cab in pass
        // 3 after them. Each primitive sets its own blend and alpha test
        // (0x4B042C); nothing is sorted.
        const int object_pass = queued.last_pass ? rts::last_pass
                                : !rts_path      ? rts::opaque_pass
                                : queued.transfer ? rts::transfer_pass
                                                  : rts::object_pass(model.model_flags, queued.static_flags);
        const bool global = rts_path && (queued.static_flags & rts::static_flag_global) != 0; // draws_in_pass reads no other
        const std::uint32_t part = !split_frame ? 0u : queued.train ? 1u : queued.forest ? 2u : 0u;
        const std::uint32_t key = queued.level | (static_cast<std::uint32_t>(object_pass - rts::transfer_pass) << 8) | (global ? 1u << 12 : 0u) | (part << 13);
        for (const auto& list : kept.lists)
            if (list->key == key) return *list;
        auto& list = *kept.lists.emplace_back(std::make_unique<RenderModel::Impl::DrawLists::List>());
        list.key = key;
        QueuedModel ordinary; // an instance without changes of its own
        ordinary.model = queued.model;
        ordinary.train = queued.train;
        ordinary.forest = queued.forest;
        const auto add = [&](const RenderModel::Impl::Draw& draw, PipelineKey pipeline, const std::uint8_t phase) {
            pipeline.plain = plain_for(ordinary, draw, pipeline);
            // Those that write depth without blending in groups, whatever
            // their order: the depth test makes it irrelevant. The cab's keep
            // the shape's order.
            const bool in_order = (pipeline.blend && !pipeline.thin_wire) || !pipeline.depth_write || !batching || phase >= cab_phase;
            const auto group = in_order ? detail::DrawGroups::none : group_for(model, draw, pipeline, phase, kind_of(ordinary, pipeline), draw.binding);
            if (in_order) {
                list.ordered.push_back(static_cast<std::uint32_t>(list.entries.size()));
            } else {
                list.grouped.push_back({group, draw.slot});
            }
            if (pipeline.plain) ++list.plain;
            list.entries.push_back({&draw, group, pipeline, phase});
        };
        // The cab (pass 3). RTS draws it in the shape's order, and its
        // glass (BlendATexDiff, z_buf_mode 1) writes depth: what the shape
        // has after it behind a window (the ЧМЭ3эко's walkway and hood)
        // shows there only by RTS's alpha-to-coverage ("4x MSAA +Alpha":
        // the glass's alpha of about 0.3 writes few samples). openRTS
        // draws its opaque and alpha-tested primitives first, then the
        // blended ones, each in the shape's order: what lies behind the
        // glass is there without MSAA too (TAA, DLSS), the glass over it
        // (testers 2026-12-07: the walkway seen through, or gone).
        if (rts_path) {
            for (const int pass : {rts::transfer_pass, rts::terrain_pass, rts::global_pass, rts::opaque_pass, rts::translucent_pass, rts::last_pass}) {
                if (!rts::visits(pass, object_pass)) continue;
                const bool cab = pass == rts::last_pass;
                for (const auto index : model.draws_at(queued.level)) {
                    const auto& draw = model.draws[index];
                    if (!cab && !rts::draws_in_pass(pass, object_pass, model.model_flags, draw.material.flags, queued.static_flags)) continue;
                    // openRTS's own contact lines' wires, widened to a pixel
                    // and blended by their share of it (set_thin_wires): after
                    // the opaque passes, first of the translucent one's. RTS
                    // has no such objects.
                    if (widen_frame && model.own_wires && pass == rts::opaque_pass && (draw.layer_data[3] & thin_wire_draw_bit) != 0u) {
                        add(draw, {.blend = true, .depth_write = true, .alpha_test = false, .thin_wire = true},
                            static_cast<std::uint8_t>(rts::translucent_pass - rts::transfer_pass));
                        continue;
                    }
                    const auto state = rts::apply_material(draw.material);
                    add(draw, {.blend = state.blend, .depth_write = draw.material.depth_write, .alpha_test = state.alpha_test},
                        static_cast<std::uint8_t>(cab ? cab_phase + (state.blend ? 1 : 0) : pass - rts::transfer_pass));
                }
            }
            return list;
        }
        // Experimental: explicit per-material state, every primitive drawn,
        // opaque and alpha-tested first, blended geometry back to front.
        for (const auto index : model.draws_at(queued.level)) {
            const auto& draw = model.draws[index];
            // Depth is written as the material says, as RTS does in its
            // translucent pass: MSTS content counts on it, and without it
            // anything drawn later (track lines, a misordered pane) shows
            // through the glass.
            const PipelineKey own{.blend = draw.alpha.blend, .depth_write = draw.alpha.depth_write, .alpha_test = draw.alpha.alpha_test};
            if (queued.last_pass) {
                add(draw, own, static_cast<std::uint8_t>(cab_phase + (own.blend ? 1 : 0)));
            } else if (own.blend) {
                add(draw, {.blend = true, .depth_write = own.depth_write, .alpha_test = false}, blended_phase);
            } else if (own.alpha_test) {
                add(draw, own, masked_phase);
            } else if (widen_frame && (draw.layer_data[3] & thin_wire_draw_bit) != 0u) {
                // Thin wires widened (set_thin_wires): blended by their share of
                // the pixel over what is behind them, so after every opaque and
                // masked primitive, the sky and the water (before_translucent),
                // grouped and instanced as the opaque ones (thin dark lines over
                // one another show alike in any order), then the glass.
                add(draw, {.blend = true, .depth_write = own.depth_write, .alpha_test = false, .thin_wire = true}, wires_phase);
            } else {
                add(draw, own, opaque_phase);
            }
        }
        return list;
    }
    GpuRetireQueue retired;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    ~Impl() {
        // Retired generations may still be in flight: wait for the GPU.
        finish_reads(device);
        retired.drain();
        fallback_effects.reset();
        if (frame_binding) wgpuBindGroupRelease(frame_binding);
        if (frame_buffer) wgpuBufferRelease(frame_buffer);
        if (depth_binding) wgpuBindGroupRelease(depth_binding);
        if (depth_buffer) wgpuBufferRelease(depth_buffer);
        for (const auto pipeline : motion_pipelines)
            if (pipeline) wgpuRenderPipelineRelease(pipeline);
        for (const auto pipeline : depth_pipelines) {
            if (pipeline) wgpuRenderPipelineRelease(pipeline);
        }
        if (depth_layout) wgpuBindGroupLayoutRelease(depth_layout);
        if (effects_layout) wgpuBindGroupLayoutRelease(effects_layout);
        for (const auto buffer : {instance_buffer, id_buffer, local_buffer, indirect_buffer}) {
            if (buffer) wgpuBufferRelease(buffer);
        }
        if (black_view) wgpuTextureViewRelease(black_view);
        if (white_view) wgpuTextureViewRelease(white_view);
        if (flat_normal_view) wgpuTextureViewRelease(flat_normal_view);
        for (const auto pipeline : {plain_equal, plain_wire})
            if (pipeline) wgpuRenderPipelineRelease(pipeline);
        for (const auto* set : {&tangent_pipelines, &tangent_pipelines_two_sided, &plain_pipelines}) {
            for (const auto pipeline : *set) {
                if (pipeline) wgpuRenderPipelineRelease(pipeline);
            }
        }
        for (const auto pipeline : rts_wire_pipelines)
            if (pipeline) wgpuRenderPipelineRelease(pipeline);
        for (const auto& by_tangents : wire_pipelines)
            for (const auto& by_cull : by_tangents)
                for (const auto pipeline : by_cull)
                    if (pipeline) wgpuRenderPipelineRelease(pipeline);
        for (const auto& by_cull : study_early)
            for (const auto& by_tangents : by_cull)
                for (const auto pipeline : by_tangents)
                    if (pipeline) wgpuRenderPipelineRelease(pipeline);
        for (const auto* set : {&depth_first_prepass, &depth_first_equal, &cab_depth_opaque})
            for (const auto& by_cull : *set)
                for (const auto pipeline : by_cull)
                    if (pipeline) wgpuRenderPipelineRelease(pipeline);
        for (const auto& [_, sampler] : samplers) {
            if (sampler) wgpuSamplerRelease(sampler);
        }
        for (const auto* set : {&pipelines, &pipelines_two_sided}) {
            for (const auto& variants : *set) {
                for (const auto pipeline : variants) {
                    if (pipeline) wgpuRenderPipelineRelease(pipeline);
                }
            }
        }
        if (frame_layout) wgpuBindGroupLayoutRelease(frame_layout);
        if (material_layout) wgpuBindGroupLayoutRelease(material_layout);
    }

    [[nodiscard]] bool ready() const noexcept {
        return material_layout && frame_layout && frame_buffer && black_view && white_view && flat_normal_view
            && std::all_of(pipelines.begin(), pipelines.end(), [this](const auto& variants) {
                   // The experimental path's left unmade without it (experimental_path_possible).
                   if (&variants == &pipelines[path_index(ShadingPath::experimental)] && !experimental_path_possible()) return true;
                   return std::all_of(variants.begin(), variants.end(), [](auto pipeline) { return pipeline; });
               });
    }

    [[nodiscard]] WGPUSampler sampler(const rts::TextureFilter filter) {
        const std::lock_guard lock(shared_mutex);
        auto& sampler = samplers[filter];
        if (!sampler) sampler = create_sampler(device, filter);
        return sampler;
    }

    // Grows the per-frame storage buffers (and rebuilds the frame binding).
    void ensure_capacity(std::uint64_t instances, std::uint64_t ids, std::uint64_t locals, std::uint64_t indirect_draws);

    // What an uncompressed texture is for: its compression (BC7, BC5, BC4).
    enum class MapUse : std::uint8_t { colour, normal, height };
    [[nodiscard]] std::shared_ptr<const GpuTexture> upload(const core::VirtualPath& path, const formats::AceRgbaImage& image,
                                                           MapUse use = MapUse::colour) const;
    // One try at most `limit` texels a side (0: as given); `short_of_memory`
    // set when the video memory did not take it.
    [[nodiscard]] std::shared_ptr<const GpuTexture> upload_at(const core::VirtualPath& path, const formats::AceRgbaImage& image,
                                                              MapUse use, std::uint32_t limit, bool& short_of_memory) const;
    // Texture of one shape image: the cached generation, or a fresh upload.
    [[nodiscard]] TextureAvailability texture_for(const StreamedTextureAsset& asset,
                                                  std::shared_ptr<const GpuTexture>& texture);
    void create_draws(RenderModel::Impl& gpu, const StreamedModelAsset& asset);
    // A material map's texture (PBR stage 4): the cached one, or a fresh upload.
    [[nodiscard]] std::shared_ptr<const GpuTexture> material_texture(const MaterialMapAsset& map);
    // Texture a primitive samples, or nullopt when RTS-equivalent drawing skips it.
    [[nodiscard]] std::optional<WGPUTextureView> primitive_texture(const RenderModel::Impl& gpu,
                                                                   const assets::Material& state) const;
};

void ModelRenderer::Impl::ensure_capacity(const std::uint64_t instances,
                                          const std::uint64_t ids,
                                          const std::uint64_t locals,
                                          const std::uint64_t indirect_draws) {
    if (multi_draw_supported && (!indirect_buffer || indirect_draws > indirect_capacity)) {
        auto size = (std::max)(indirect_capacity, std::uint64_t{1024});
        while (size < indirect_draws) size *= 2;
        if (indirect_buffer) wgpuBufferRelease(indirect_buffer);
        indirect_buffer = create_buffer(device, WGPUBufferUsage_Indirect, size * sizeof(IndirectDraw));
        indirect_capacity = indirect_buffer ? size : 0;
    }
    bool grown = false;
    const auto grow = [&](WGPUBuffer& buffer, std::uint64_t& capacity, const std::uint64_t needed,
                          const std::uint64_t stride) {
        if (buffer && needed <= capacity) return;
        auto size = (std::max)(capacity, std::uint64_t{256});
        while (size < needed) size *= 2;
        if (buffer) wgpuBufferRelease(buffer);
        buffer = create_buffer(device, WGPUBufferUsage_Storage, size * stride);
        capacity = size;
        grown = true;
    };
    grow(instance_buffer, instance_capacity, instances, sizeof(GpuInstance));
    grow(id_buffer, id_capacity, ids, sizeof(IdEntry));
    grow(local_buffer, local_capacity, locals, sizeof(GpuLocal));
    if (!grown && frame_binding) return;

    if (frame_binding) wgpuBindGroupRelease(frame_binding);
    frame_binding = nullptr;
    if (!instance_buffer || !id_buffer || !local_buffer) return;
    std::array<WGPUBindGroupEntry, 4> entries{};
    entries[0].binding = 0;
    entries[0].buffer = frame_buffer;
    entries[0].size = sizeof(FrameUniform);
    entries[1].binding = 1;
    entries[1].buffer = instance_buffer;
    entries[1].size = instance_capacity * sizeof(GpuInstance);
    entries[2].binding = 2;
    entries[2].buffer = id_buffer;
    entries[2].size = id_capacity * sizeof(IdEntry);
    entries[3].binding = 3;
    entries[3].buffer = local_buffer;
    entries[3].size = local_capacity * sizeof(GpuLocal);
    const WGPUBindGroupDescriptor descriptor{
        .layout = frame_layout,
        .entryCount = entries.size(),
        .entries = entries.data(),
    };
    frame_binding = wgpuDeviceCreateBindGroup(device, &descriptor);

    if (depth_binding) wgpuBindGroupRelease(depth_binding);
    depth_binding = nullptr;
    if (!depth_layout || !depth_buffer) return;
    std::array<WGPUBindGroupEntry, 4> depth_entries = entries;
    depth_entries[0].buffer = depth_buffer;
    depth_entries[0].size = depth_frame_size;
    const WGPUBindGroupDescriptor depth_descriptor{.layout = depth_layout, .entryCount = depth_entries.size(), .entries = depth_entries.data()};
    depth_binding = wgpuDeviceCreateBindGroup(device, &depth_descriptor);
}

namespace {

// `image` at most `limit` texels a side (texture_size_limit): its levels
// from the first that fits, the files' blocks with them; an image without
// levels (not from an ACE) halved till it fits. Nothing when it fits.
[[nodiscard]] std::optional<formats::AceRgbaImage> limited(const formats::AceRgbaImage& image, const std::uint32_t limit) {
    if (limit == 0 || (std::max)(image.width, image.height) <= limit) return std::nullopt;
    std::size_t k = 0;
    while ((std::max)((std::max)(image.width >> k, 1u), (std::max)(image.height >> k, 1u)) > limit) ++k;
    formats::AceRgbaImage out;
    out.width = (std::max)(image.width >> k, 1u);
    out.height = (std::max)(image.height >> k, 1u);
    out.mips_from_file = image.mips_from_file;
    out.block_format = image.block_format;
    const auto texels = static_cast<std::size_t>(out.width) * out.height * 4;
    if (image.mips.size() >= k && image.mips[k - 1].size() == texels) {
        out.pixels = image.mips[k - 1];
        out.mips.assign(image.mips.begin() + static_cast<std::ptrdiff_t>(k), image.mips.end());
    } else {
        const auto built = formats::build_rgba_mipmaps(image.width, image.height, image.pixels);
        if (built.size() < k || built[k - 1].size() != texels) return std::nullopt;
        out.pixels = built[k - 1];
        out.mips.assign(built.begin() + static_cast<std::ptrdiff_t>(k), built.end());
    }
    if (image.bc1.size() > k) out.bc1.assign(image.bc1.begin() + static_cast<std::ptrdiff_t>(k), image.bc1.end());
    if (image.blocks.size() > k) out.blocks.assign(image.blocks.begin() + static_cast<std::ptrdiff_t>(k), image.blocks.end());
    return out;
}

} // namespace

std::shared_ptr<const GpuTexture> ModelRenderer::Impl::upload(const core::VirtualPath& path, const formats::AceRgbaImage& given,
                                                              const MapUse use) const {
    // The Graphics panel's limit on the textures' size; the video memory
    // short (an integrated card's share of the memory): half the size, twice
    // at most and not under 256, else none (drawn without it, not a crash).
    std::uint32_t limit = texture_size_limit();
    for (int attempt = 0;; ++attempt) {
        bool short_of_memory = false;
        auto texture = upload_at(path, given, use, limit, short_of_memory);
        if (texture || !short_of_memory) return texture;
        const auto side = limit == 0 ? (std::max)(given.width, given.height) : (std::min)(limit, (std::max)(given.width, given.height));
        // The first few, then a count (video_memory.hpp's memory_line_wanted).
        if (attempt == 2 || side <= 256) {
            if (memory_line_wanted(MemoryLine::texture_not_loaded))
                std::cout << ui::trf("texture '%s': not enough video memory, left out", path.str().c_str()) << '\n';
            return nullptr;
        }
        limit = side / 2;
        if (memory_line_wanted(MemoryLine::texture_not_loaded))
            std::cout << ui::trf("texture '%s': not enough video memory, trying %u texels a side", path.str().c_str(),
                                 static_cast<unsigned>(limit))
                      << '\n';
    }
}

std::shared_ptr<const GpuTexture> ModelRenderer::Impl::upload_at(const core::VirtualPath& path, const formats::AceRgbaImage& given,
                                                                 const MapUse use, const std::uint32_t limit, bool& short_of_memory) const {
    const auto smaller = limited(given, limit);
    const formats::AceRgbaImage& image = smaller ? *smaller : given;
    auto texture = std::make_shared<GpuTexture>();
    // Out of video memory: no larger fallback (RGBA8 is 4 to 8 times BC's).
    const auto short_now = [&](const WgpuTextureUploadResult& result) {
        if (result.out_of_memory) short_of_memory = true;
        return short_of_memory;
    };
    // An openRTS ACE of blocks (DXT3, DXT5, BC4, BC5, BC7: formats/ace_file.hpp):
    // its levels as they are.
    if (!image.blocks.empty() && bc_textures) {
        const auto format = image.block_format;
        const WGPUTextureFormat gpu = format == BlockFormat::bc1   ? WGPUTextureFormat_BC1RGBAUnorm
                                      : format == BlockFormat::bc2 ? WGPUTextureFormat_BC2RGBAUnorm
                                      : format == BlockFormat::bc3 ? WGPUTextureFormat_BC3RGBAUnorm
                                      : format == BlockFormat::bc4 ? WGPUTextureFormat_BC4RUnorm
                                      : format == BlockFormat::bc5 ? WGPUTextureFormat_BC5RGUnorm
                                                                   : WGPUTextureFormat_BC7RGBAUnorm;
        texture->texture = upload_compressed_texture(device, image.width, image.height, image.blocks, std::string(path.filename()), gpu,
                                                     formats::block_bytes(format));
        if (texture->texture.ok()) {
            for (const auto& level : image.blocks) texture->bytes += level.size();
        } else if (!short_now(texture->texture)) {
            std::cout << ui::trf("texture '%s': %s: %s; decoded", path.str().c_str(), std::string(formats::block_format_name(format)).c_str(),
                                 texture->texture.error.c_str())
                      << '\n';
        }
    }
    // A train's DXT1 without its blocks' squares, kept in BC7 (renderer/bc7.hpp;
    // the Graphics panel's choice, openRTS's own).
    const auto path_key = path.key();
    if (!texture->texture.ok() && !short_of_memory && !image.bc1.empty() && bc_textures && smooth_train_textures()
        && path_key.rfind("trains/trainset/", 0) == 0) {
        const auto started = std::chrono::steady_clock::now();
        if (const auto levels = smoothed_bc7_levels(image.width, image.height, image.pixels, image.bc1.front())) {
            static std::atomic<int> told{0};
            const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            if (told++ < 3 || ms > 1500.0)
                std::cout << ui::trf("texture '%s': smoothed BC7 in %d ms", path.str().c_str(), static_cast<int>(ms)) << '\n';
            texture->texture = upload_bc7_texture(device, image.width, image.height, *levels, std::string(path.filename()));
            if (texture->texture.ok()) {
                for (const auto& level : *levels) texture->bytes += level.size();
            } else if (!short_now(texture->texture)) {
                std::cout << ui::trf("texture '%s': as BC7: %s; as BC1", path.str().c_str(), texture->texture.error.c_str()) << '\n';
            }
        }
    }
    // A DXT1 ACE as its blocks (8x less than RGBA8, RTS's own way), else RGBA8.
    if (!texture->texture.ok() && !short_of_memory && !image.bc1.empty() && bc_textures) {
        texture->texture = upload_bc1_texture(device, image.width, image.height, image.bc1, std::string(path.filename()));
        if (texture->texture.ok()) {
            for (const auto& level : image.bc1) texture->bytes += level.size();
        } else if (!short_now(texture->texture)) {
            std::cout << ui::trf("texture '%s': as BC1: %s; as RGBA8", path.str().c_str(), texture->texture.error.c_str()) << '\n';
        }
    }
    // An uncompressed one (a raw ACE, a material's map) in BC7, a normal map
    // in BC5 (its x and y: the shader makes z), a height map in BC4: a
    // quarter (BC4 an eighth) of RGBA8's memory (renderer/bc7.hpp; the
    // Graphics panel's choice, openRTS's own).
    const auto compression = texture_compression();
    if (!texture->texture.ok() && !short_of_memory && image.bc1.empty() && image.blocks.empty() && bc_textures
        && compression != TextureCompression::off
        && image.width >= 8 && image.height >= 8 && image.width % 4 == 0 && image.height % 4 == 0) {
        const auto format = use == MapUse::normal ? BlockFormat::bc5 : use == MapUse::height ? BlockFormat::bc4 : BlockFormat::bc7;
        const auto started = std::chrono::steady_clock::now();
        if (const auto levels = compressed_levels(image.width, image.height, image.pixels, image.mips, format,
                                                  compression == TextureCompression::disk)) {
            static std::atomic<int> told{0};
            const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            if (told++ < 3 || ms > 1500.0)
                std::cout << ui::trf("texture '%s': %ux%u %s in %d ms", path.str().c_str(), static_cast<unsigned>(image.width),
                                     static_cast<unsigned>(image.height), std::string(formats::block_format_name(format)).c_str(),
                                     static_cast<int>(ms))
                          << '\n';
            const WGPUTextureFormat gpu = format == BlockFormat::bc5 ? WGPUTextureFormat_BC5RGUnorm
                                          : format == BlockFormat::bc4 ? WGPUTextureFormat_BC4RUnorm
                                                                       : WGPUTextureFormat_BC7RGBAUnorm;
            texture->texture = upload_compressed_texture(device, image.width, image.height, *levels, std::string(path.filename()), gpu,
                                                         formats::block_bytes(format));
            if (texture->texture.ok()) {
                for (const auto& level : *levels) texture->bytes += level.size();
            } else if (!short_now(texture->texture)) {
                std::cout << ui::trf("texture '%s': compressed: %s; as RGBA8", path.str().c_str(), texture->texture.error.c_str()) << '\n';
            }
        }
    }
    if (short_of_memory) return nullptr;
    if (!texture->texture.ok()) {
        texture->texture = upload_rgba8_texture(device,
                                                {.width = image.width, .height = image.height, .pixels = &image.pixels,
                                                 .mips = &image.mips},
                                                std::string(path.filename()));
        texture->bytes = static_cast<std::uint64_t>(image.pixels.size());
        for (const auto& level : image.mips) texture->bytes += level.size();
        texture->rgba8 = true;
    }
    if (!texture->texture.ok()) {
        if (short_now(texture->texture)) return nullptr;
        std::cout << ui::trf("texture '%s': upload failed (%s)", path.str().c_str(), texture->texture.error.c_str()) << '\n';
        return nullptr;
    }
    texture->view = wgpuTextureCreateView(texture->texture.texture.get(), nullptr);
    const auto key = path.key();
    texture->train = key.rfind("trains/", 0) == 0;
    return texture;
}

void ModelRenderer::prepare_textures(StreamedModelAsset& asset) const {
    auto& impl = *impl_;
    if (!impl.bc_textures) return;
    const auto compression = texture_compression();
    const auto prepare = [&](StreamedTextureAsset& texture) {
        if (!texture.source_path || !texture.image || !texture.image->blocks.empty()) return;
        const auto key = texture.source_path->key();
        {
            const std::lock_guard lock(impl.shared_mutex);
            if (const auto it = impl.texture_cache.find(key); it != impl.texture_cache.end() && !it->second.expired()) return;
        }
        // At the size upload_at would give it (its levels and the file's
        // blocks with it): this model's own, the loaded one is shared.
        auto own = limited(*texture.image, texture_size_limit());
        const auto& image = own ? *own : *texture.image;
        std::optional<std::vector<std::vector<std::uint8_t>>> levels;
        if (!image.bc1.empty()) {
            if (smooth_train_textures() && key.rfind("trains/trainset/", 0) == 0)
                levels = smoothed_bc7_levels(image.width, image.height, image.pixels, image.bc1.front());
        } else if (compression != TextureCompression::off && image.width >= 8 && image.height >= 8 && image.width % 4 == 0
                   && image.height % 4 == 0) {
            levels = compressed_levels(image.width, image.height, image.pixels, image.mips, BlockFormat::bc7,
                                       compression == TextureCompression::disk);
        }
        if (!own && !levels) return;
        if (!own) own = *texture.image;
        if (levels) {
            own->blocks = std::move(*levels);
            own->block_format = BlockFormat::bc7;
        }
        texture.image = std::make_shared<const formats::AceRgbaImage>(std::move(*own));
    };
    for (auto& texture : asset.textures) prepare(texture);
    for (auto& night : asset.night) prepare(night.texture);
}

TextureAvailability ModelRenderer::Impl::texture_for(const StreamedTextureAsset& asset,
                                                     std::shared_ptr<const GpuTexture>& texture) {
    if (!asset.source_path) return TextureAvailability::missing;
    const auto key = asset.source_path->key();
    {
        const std::lock_guard lock(shared_mutex);
        if (const auto it = texture_cache.find(key); it != texture_cache.end()) {
            if ((texture = it->second.lock())) return TextureAvailability::uploaded;
        }
    }
    if (!asset.image) {
        std::cout << ui::trf("texture '%s': %s", asset.source_path->str().c_str(), asset.error.c_str()) << '\n';
        return TextureAvailability::unsupported;
    }
    // Uploaded without the lock (a loading thread's model may take a while);
    // one another thread put in meanwhile is taken instead, this one dropped.
    auto made = upload(*asset.source_path, *asset.image);
    if (!made) return TextureAvailability::unsupported;
    const std::lock_guard lock(shared_mutex);
    if (const auto it = texture_cache.find(key); it != texture_cache.end()) {
        if ((texture = it->second.lock())) return TextureAvailability::uploaded;
    }
    texture = std::move(made);
    texture_cache[key] = texture;
    return TextureAvailability::uploaded;
}

std::optional<WGPUTextureView> ModelRenderer::Impl::primitive_texture(const RenderModel::Impl& gpu,
                                                                      const assets::Material& state) const {
    // A primitive without textures samples texture name 0, which reads black.
    const auto* drawn = state.drawn_texture();
    if (!drawn) return black_view;

    const auto image = drawn->image;
    if (image >= gpu.availability.size()) return black_view;
    switch (gpu.availability[image]) {
    case TextureAvailability::uploaded:
        return gpu.textures[image]->view;
    case TextureAvailability::missing: // HideFailedTextures = 0
        return black_view;
    case TextureAvailability::unsupported:
        return std::nullopt;
    }
    return std::nullopt;
}

// Creates one draw per shape draw range and computes the model's bounding sphere
// from the transformed vertices actually referenced by those draws.
std::shared_ptr<const GpuTexture> ModelRenderer::Impl::material_texture(const MaterialMapAsset& map) {
    if (!map.image || !map.image->ok()) return nullptr;
    {
        const std::lock_guard lock(shared_mutex);
        if (const auto it = texture_cache.find(map.key); it != texture_cache.end()) {
            if (auto texture = it->second.lock()) return texture;
        }
    }
    static const auto label = core::VirtualPath::parse("OPENRTS/MATERIALS/map").value_or(core::VirtualPath{});
    auto made = upload(label, *map.image->image,
                       map.kind == MaterialMapKind::normal   ? MapUse::normal
                       : map.kind == MaterialMapKind::height ? MapUse::height
                                                             : MapUse::colour);
    if (!made) return nullptr;
    const std::lock_guard lock(shared_mutex);
    if (const auto it = texture_cache.find(map.key); it != texture_cache.end()) {
        if (auto texture = it->second.lock()) return texture;
    }
    texture_cache[map.key] = made;
    return made;
}

// Labels laid over a desk or a wall (a translucent primitive whose
// lettering sits on an opaque surface of the same model, the VL82m's desk:
// testers): no raindrops on them, though they lie at the windscreen as
// large as a pane (lies_on_surface: a window has nothing behind it but its
// frame at its edges). `images`: each draw's drawn texture (none: not
// known), where it shows through.
template <typename Draw>
void mark_labels(const assets::Model& model, std::vector<Draw>& draws, const std::vector<const formats::AceRgbaImage*>& images) {
    struct Triangle {
        glm::vec3 a, b, c, low, high;
        std::array<float, 6> uv;
    };
    const auto triangles = [&](const Draw& draw, std::vector<Triangle>& out) {
        const auto end = (std::min)(draw.range.first_index + draw.range.index_count, static_cast<std::uint32_t>(model.indices.size()));
        for (auto i = draw.range.first_index; i + 2 < end; i += 3) {
            const auto ia = model.indices[i], ib = model.indices[i + 1], ic = model.indices[i + 2];
            if (ia >= model.vertices.size() || ib >= model.vertices.size() || ic >= model.vertices.size()) continue;
            const auto& va = model.vertices[ia];
            const auto& vb = model.vertices[ib];
            const auto& vc = model.vertices[ic];
            Triangle t{glm::vec3{draw.world * glm::vec4{to_vec3(va.position), 1.0f}},
                       glm::vec3{draw.world * glm::vec4{to_vec3(vb.position), 1.0f}},
                       glm::vec3{draw.world * glm::vec4{to_vec3(vc.position), 1.0f}},
                       {},
                       {},
                       {va.uv[0], va.uv[1], vb.uv[0], vb.uv[1], vc.uv[0], vc.uv[1]}};
            t.low = glm::min(glm::min(t.a, t.b), t.c);
            t.high = glm::max(glm::max(t.a, t.b), t.c);
            out.push_back(t);
        }
    };
    std::vector<std::size_t> candidates;
    for (std::size_t i = 0; i < draws.size(); ++i)
        if (draws[i].alpha.blend && draws[i].extent >= 0.25f) candidates.push_back(i);
    if (candidates.empty()) return;
    std::vector<Triangle> opaque;
    for (const auto& draw : draws)
        if (!draw.alpha.blend) triangles(draw, opaque);
    if (opaque.empty()) return;
    constexpr float reach = 0.03f; // lies_on_surface's segment each way
    const std::uint8_t opaque_alpha = formats::cutoff_byte(rain_glass_opaque_alpha);
    std::vector<Triangle> own;
    std::vector<glm::vec3> near;
    std::vector<LabelTriangle> voting;
    for (const auto index : candidates) {
        own.clear();
        triangles(draws[index], own);
        if (own.empty()) continue;
        glm::vec3 low{1e9f}, high{-1e9f};
        for (const auto& t : own) {
            low = glm::min(low, t.low);
            high = glm::max(high, t.high);
        }
        low -= glm::vec3{reach};
        high += glm::vec3{reach};
        near.clear();
        for (const auto& t : opaque) {
            if (!glm::all(glm::lessThanEqual(t.low, high)) || !glm::all(glm::greaterThanEqual(t.high, low))) continue;
            near.push_back(t.a);
            near.push_back(t.b);
            near.push_back(t.c);
        }
        if (near.empty()) continue;
        const auto* image = index < images.size() ? images[index] : nullptr;
        voting.clear();
        for (const auto& t : own) {
            const bool clear = !image || formats::shows_through(t.uv, image->width, image->height, image->pixels, opaque_alpha);
            voting.push_back({t.a, t.b, t.c, clear});
        }
        draws[index].label = lies_on_surface(voting, near);
    }
}

namespace {
// The making's parts on this thread (ModelRenderer::last_making_split).
thread_local ModelRenderer::MakingSplit making_split;
double ms_since(const std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}
// Drawn unlit by its own shader or light material (model/experimental.wgsl:
// shaders 1, 3 and 6, FullBright).
[[nodiscard]] bool unlit_by_itself(const rts::PrimitiveMaterial& material) {
    const auto shader = material.shader_uniform;
    return shader == rts::NamedShader::tex || shader == rts::NamedShader::blend_a_tex || shader == rts::NamedShader::add_a_tex
        || material.light_material == -8;
}
} // namespace

void ModelRenderer::Impl::create_draws(RenderModel::Impl& gpu, const StreamedModelAsset& asset) {
    const auto& model = asset.model;
    gpu.model_flags = rts::model_flags(model);
    // openRTS's materials (PBR stage 4): their maps' textures. Until the
    // experimental path is chosen only the base colour's (the texture the RTS
    // path draws too: a glTF model's own): its occlusion, roughness, normal,
    // relief, glow and snow maps and the rays' data wait for it, then the
    // models are made again (ModelLibrary::update); a 2 GB card on the RTS
    // path kept them all for nothing (2026-12-15).
    // A model loaded with the base colours' maps alone (all_material_maps)
    // is not made for it either: made again with them.
    const bool full = experimental_resources.load() && asset.all_material_maps;
    gpu.experimental = full;
    // The meshes to choose by (the inspector, the editor) and the rays'
    // data worked out of the texels (how opaque each draw is, how much of
    // a cut-out its texture keeps) only for their users: the RTS path alone
    // needs none of them (a 2-thread CPU spent its loading time on them).
    // OPENRTS_MODEL_EXTRAS=always: made for every model, as before
    // (comparisons).
    static const bool extras_always = [] {
        const char* value = std::getenv("OPENRTS_MODEL_EXTRAS");
        return value != nullptr && std::string_view{value} == "always";
    }();
    const bool editor_data = extras_always || editor_resources.load();
    const bool ray_texels = extras_always || full;
    gpu.editor = editor_data;
    std::vector<bool> base_maps(asset.material_maps.size(), false);
    for (const auto& material : asset.materials) {
        if (material.base_color >= 0 && static_cast<std::size_t>(material.base_color) < base_maps.size())
            base_maps[static_cast<std::size_t>(material.base_color)] = true;
    }
    std::vector<std::shared_ptr<const GpuTexture>> maps(asset.material_maps.size());
    const auto maps_from = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < maps.size(); ++i) {
        if (!full && !base_maps[i]) continue;
        maps[i] = material_texture(asset.material_maps[i]);
        if (maps[i]) gpu.material_textures.push_back(maps[i]);
    }
    making_split.maps_ms = ms_since(maps_from);
#ifdef OPENRTS_HAS_RAY_QUERY
    const bool ray_data = full && ray_queries();
#endif
    const auto map_view = [&](const std::int32_t index) -> WGPUTextureView {
        return index >= 0 && static_cast<std::size_t>(index) < maps.size() && maps[static_cast<std::size_t>(index)]
            ? maps[static_cast<std::size_t>(index)]->view
            : nullptr;
    };
    const bool tangents = gpu.geometry && gpu.geometry->tangents;
    gpu.level_distances = model.level_distances;

    BoundsAccumulator bounds;
    PickMeshBuilder pick;
    std::vector<WGPUTextureView> views; // per kept draw
    std::vector<const formats::AceRgbaImage*> drawn_images; // per kept draw: its texture's pixels (none: not known)
    // Mipmap levels built for a cut-out's image without them (not from an
    // ACE), by its picture: formats::mip_cut_factors; for a cab's (cab_view).
    std::unordered_map<const StreamedTextureAsset*, std::vector<std::vector<std::uint8_t>>> built_mips;
    for (const auto& range : model.draws) {
        if (range.material >= model.materials.size()) continue;
        const auto& state = model.materials[range.material];

        RenderModel::Impl::Draw draw{
            .range = range,
            .material = rts::classify_primitive(state),
            .world = world_matrix(model, range.node),
        };
        if (assets::held_by_bones(model, range)) {
            draw.bones_from = static_cast<std::int32_t>(gpu.bones_from);
            draw.world = glm::mat4{1.0f};
            draw.layer_data[3] |= posed_draw_bit;
            // Its vertices' colours are not colours.
            if (draw.material.light_material == -1 || draw.material.light_material == -11) draw.material.light_material = -5;
        }

        glm::vec3 local_sum{};
        BoundsAccumulator local_bounds;
        std::uint32_t point_count = 0;
        float u_low = 1e9f, u_high = -1e9f, v_low = 1e9f, v_high = -1e9f;
        glm::vec3 own_low{1e9f}, own_high{-1e9f};
        const auto end = (std::min)(range.first_index + range.index_count, static_cast<std::uint32_t>(model.indices.size()));
        for (auto index = range.first_index; index < end; ++index) {
            const auto vertex = model.indices[index];
            if (vertex >= model.vertices.size()) continue;
            const auto local = to_vec3(model.vertices[vertex].position);
            local_bounds.add(local);
            bounds.add(glm::vec3{draw.world * glm::vec4{local, 1.0f}});
            {
                const glm::vec3 w{draw.world * glm::vec4{local, 1.0f}};
                own_low = glm::min(own_low, w);
                own_high = glm::max(own_high, w);
            }
            local_sum += local;
            ++point_count;
            const auto& uv = model.vertices[vertex].uv;
            u_low = (std::min)(u_low, uv[0]);
            u_high = (std::max)(u_high, uv[0]);
            v_low = (std::min)(v_low, uv[1]);
            v_high = (std::max)(v_high, uv[1]);
        }
        if (point_count > 0) {
            draw.center = glm::vec3{draw.world * glm::vec4{local_sum / static_cast<float>(point_count), 1.0f}};
            draw.local_center = (local_bounds.min + local_bounds.max) * 0.5f;
            // (What bones hold goes where they do: no box of its own.)
            if (draw.bones_from < 0) draw.local_half = (local_bounds.max - local_bounds.min) * 0.5f + glm::vec3{0.01f};
            glm::vec3 size = own_high - own_low;
            if (size.x > size.y) std::swap(size.x, size.y);
            if (size.y > size.z) std::swap(size.y, size.z);
            if (size.x > size.y) std::swap(size.x, size.y);
            draw.extent = size.y; // the middle one
        }

        auto view = primitive_texture(gpu, state);
        if (!view) continue;
        if (const auto* drawn = state.drawn_texture()) draw.image = drawn->image;
        // The picture it is drawn with, its texels read below.
        const StreamedTextureAsset* picture = draw.image < asset.textures.size() ? &asset.textures[draw.image] : nullptr;
        // Its cut-off and how it casts the ray shadows (formats::shadow_caster):
        // RTS's, or openRTS's material's.
        const auto fixed = rts::apply_material(draw.material);
        const formats::Material* own_material =
            range.material < asset.materials.size() && !asset.materials[range.material].layers.empty()
            ? &asset.materials[range.material].material
            : nullptr;
        // Its material's alpha_mode, on the experimental path only. A blended
        // one: the depth passes cut it out at a nearly opaque alpha
        // (depth.wgsl).
        draw.alpha = formats::drawn_alpha(full ? own_material : nullptr,
                                          {.alpha_test = fixed.alpha_test, .blend = fixed.blend, .depth_write = draw.material.depth_write});
        const bool cuts = draw.alpha.alpha_test || draw.alpha.blend;
        // The night's laid over it (renderer/night_glow.hpp), what shines of
        // it given beside the light. A surface unlit by itself (a lamp's
        // glow), or one seen at night alone (a lamp's halo: the day's picture
        // clear all over it), has the night's instead, unlit, as RTS.
        const NightPicture* shining = nullptr;
        draw.night_unlit = gpu.night_unlit;
        if (picture && picture->image && draw.image < asset.night.size() && asset.night[draw.image].texture.image) {
            const auto& night = asset.night[draw.image];
            const auto seen = [&](const formats::AceRgbaImage& image) {
                constexpr std::uint8_t barely = 13; // 5 %
                std::vector<float> uvs;
                for (auto index = range.first_index; index < end; ++index) {
                    const auto vertex = model.indices[index];
                    if (vertex >= model.vertices.size()) return 1.0f;
                    uvs.push_back(model.vertices[vertex].uv[0]);
                    uvs.push_back(model.vertices[vertex].uv[1]);
                }
                return formats::kept_inside(uvs, image.width, image.height, image.pixels, barely);
            };
            const bool instead = unlit_by_itself(draw.material)
                || (cuts && seen(*picture->image) < 0.02f && seen(*night.texture.image) >= 0.02f);
            auto& texture = gpu.night_textures[draw.image];
            if (!texture && (instead || (full && night.glow.shines))) (void)texture_for(night.texture, texture);
            if (texture && instead) {
                view = texture->view;
                picture = &night.texture;
                draw.night_unlit = true;
            } else if (texture && night.glow.shines) {
                shining = &night;
            }
        }
        const auto texels_from = std::chrono::steady_clock::now();
        std::uint8_t max_alpha = 255;
        if (picture && picture->image && cuts) {
            const auto& pixels = picture->image->pixels;
            max_alpha = 0;
            for (std::size_t p = 3; p < pixels.size() && max_alpha < 255; p += 4) max_alpha = (std::max)(max_alpha, pixels[p]);
        }
        const auto caster = formats::shadow_caster(own_material, draw.alpha.alpha_test, draw.alpha.blend, max_alpha);
        draw.ray_kind = caster.kind;
        {
            const auto byte = [](const float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            draw.ray_tint = byte(caster.transmission[0]) | (byte(caster.transmission[1]) << 8) | (byte(caster.transmission[2]) << 16);
        }
        draw.ray_cutoff = formats::cutoff_byte(caster.cutoff);
        draw.alpha_cutoff = cuts ? caster.cutoff : 0.0f;
        // How much of it is opaque (the ray scene's cut-outs, build_ray_scene).
        if (picture && picture->image && picture->image->width > 0) {
            const auto& image = *picture->image;
            std::uint32_t triangles = 0, opaque = 0;
            // Opaque all over: every triangle at its middle and towards its
            // corners and edges' middles. Its middle alone took a tree's
            // crossed cards for solid (their middles in the leaves): its
            // shadow by rays was the cards' squares (testers 2026-12-02).
            bool all_opaque = true;
            const auto opaque_at = [&](float u, float v) {
                // Over its cut-off (a shadow drawn under a car is no caster
                // at all: shadow_caster).
                u -= std::floor(u);
                v -= std::floor(v);
                const auto x = (std::min)(static_cast<std::uint32_t>(u * static_cast<float>(image.width)), image.width - 1);
                const auto y = (std::min)(static_cast<std::uint32_t>(v * static_cast<float>(image.height)), image.height - 1);
                const auto at = (static_cast<std::size_t>(y) * image.width + x) * 4 + 3;
                return at < image.pixels.size() && formats::alpha_passes(image.pixels[at], draw.ray_cutoff);
            };
            const auto last = (std::min)(range.first_index + range.index_count, static_cast<std::uint32_t>(model.indices.size()));
            // A cut-out's corners' UVs, for how much of it its texture keeps.
            const bool cut_out = draw.alpha_cutoff > 0.0f;
            // OPENRTS_TEST_NO_MIP_CUT (automated checks): no thin cuts kept
            // open in the far levels (below), as before.
            static const bool no_mip_cut = std::getenv("OPENRTS_TEST_NO_MIP_CUT") != nullptr;
            // The RTS path's own use of the texels: a train's cut-out's thin
            // cuts (mip_cut, below); the rest is the rays' (ray_texels).
            const bool mip_cut_wanted = cut_out && asset.cab_view && !no_mip_cut;
            std::vector<float> cut_uvs;
            for (auto t = (ray_texels || mip_cut_wanted) ? range.first_index : last; t + 2 < last; t += 3) {
                glm::vec2 corner[3];
                bool ok = true;
                for (std::uint32_t k = 0; k < 3; ++k) {
                    const auto vertex = model.indices[t + k];
                    if (vertex >= model.vertices.size()) {
                        ok = false;
                        break;
                    }
                    corner[k] = {model.vertices[vertex].uv[0], model.vertices[vertex].uv[1]};
                }
                if (!ok) continue;
                if (cut_out) {
                    for (const auto& c : corner) {
                        cut_uvs.push_back(c.x);
                        cut_uvs.push_back(c.y);
                    }
                }
                if (!ray_texels) continue;
                const glm::vec2 middle = (corner[0] + corner[1] + corner[2]) / 3.0f;
                ++triangles;
                if (opaque_at(middle.x, middle.y)) ++opaque;
                else all_opaque = false;
                // A little inside them: an atlas's opaque piece's edge texel
                // next to a clear one is no hole.
                for (std::uint32_t k = 0; k < 3 && all_opaque; ++k) {
                    const glm::vec2 towards_corner = middle + 0.85f * (corner[k] - middle);
                    const glm::vec2 towards_edge = middle + 0.85f * ((corner[k] + corner[(k + 1) % 3]) * 0.5f - middle);
                    all_opaque = opaque_at(towards_corner.x, towards_corner.y) && opaque_at(towards_edge.x, towards_edge.y);
                }
            }
            if (triangles > 0) draw.opaque_share = static_cast<float>(opaque) / static_cast<float>(triangles);
            draw.opaque_all_over = triangles > 0 && all_opaque;
            if (cut_out && (ray_texels || mip_cut_wanted)) {
                draw.kept_inside = formats::kept_inside(cut_uvs, image.width, image.height, image.pixels, draw.ray_cutoff);
                draw.lit_as_solid = draw.kept_inside >= formats::cut_out_lit_as_solid;
                // Thin cuts in a train's mostly opaque one (more kept than
                // cut away: a cab's key caps over their backlight, a key's
                // cap with its symbol keeping 0.70 to 0.81) kept open in the
                // far levels, drawn so in the cab (pass 3: Instance flag 4,
                // model/interface.wgsl mip_alpha); elsewhere thin opaque
                // parts (foliage, rails' heads) keep the far raise. An image
                // not from an ACE has its levels built here, once a model.
                if (mip_cut_wanted && draw.kept_inside >= 0.5f && draw.kept_inside < 1.0f) {
                    const auto cut_from = std::chrono::steady_clock::now();
                    const std::vector<std::vector<std::uint8_t>>* levels = &image.mips;
                    if (levels->empty()) {
                        auto& built = built_mips[picture];
                        if (built.empty()) built = formats::build_rgba_mipmaps(image.width, image.height, image.pixels);
                        levels = &built;
                    }
                    draw.mip_cut = formats::mip_cut_factors(cut_uvs, image.width, image.height, image.pixels, *levels, draw.ray_cutoff);
                    making_split.mip_cut_ms += ms_since(cut_from);
                }
            }
#ifdef OPENRTS_HAS_RAY_QUERY
            // A cut-out (not all opaque): the rays read its alpha.
            if (draw.ray_kind == formats::ShadowCaster::Kind::mask && draw.opaque_all_over) draw.ray_kind = formats::ShadowCaster::Kind::solid;
            const bool transmits = draw.ray_kind == formats::ShadowCaster::Kind::transmission;
            if (ray_data && (draw.alpha.depth_write || transmits)
                && (draw.ray_kind == formats::ShadowCaster::Kind::mask || transmits) && picture->source_path) {
                const auto& key = picture->source_path->key();
                auto& rays = detail::RayScene::get();
                if (const auto layer = transmits ? rays.alpha_layer(device, key, image.width, image.height, image.pixels.data())
                                                 : rays.mask_layer(device, key, draw.ray_cutoff, image.width, image.height, image.pixels.data())) {
                    draw.ray_mask = *layer;
                    if (std::getenv("OPENRTS_RAY_CUTOUT_LOG")) {
                        std::size_t over03 = 0, over09 = 0, some = 0, partial = 0;
                        for (std::size_t p = 3; p < image.pixels.size(); p += 4) {
                            const auto a = image.pixels[p];
                            if (a > 76) ++over03;
                            if (a >= 230) ++over09;
                            if (a > 0) ++some;
                            if (a > 0 && a < 230) ++partial;
                        }
                        const double n = static_cast<double>(image.pixels.size() / 4);
                        std::printf("ray cut-out %s kind %d shader %d alpha_test %d blend %d cutoff %d share %.2f texels >0.3 %.2f >=0.9 %.2f some %.2f partial %.2f kept inside %.2f lit as solid %d\n",
                                    picture->source_path->key().c_str(), static_cast<int>(draw.ray_kind), static_cast<int>(draw.material.shader),
                                    draw.alpha.alpha_test ? 1 : 0, draw.alpha.blend ? 1 : 0, draw.ray_cutoff, draw.opaque_share, over03 / n, over09 / n,
                                    some / n, partial / n, draw.kept_inside, draw.lit_as_solid ? 1 : 0);
                    }
                    // Every corner's UV, in the index order (3 a triangle).
                    for (auto t = range.first_index; t < last; ++t) {
                        const auto vertex = model.indices[t];
                        const bool ok = vertex < model.vertices.size();
                        draw.ray_uvs.push_back(ok ? model.vertices[vertex].uv[0] : 0.0f);
                        draw.ray_uvs.push_back(ok ? model.vertices[vertex].uv[1] : 0.0f);
                    }
                }
            }
#endif
        }
        making_split.texels_ms += ms_since(texels_from);
        if (range.material < asset.materials.size() && !asset.materials[range.material].layers.empty()) {
            const auto& m = asset.materials[range.material];
            const auto& f = m.material;
            draw.has_material = true;
            draw.surface = {.roughness = f.roughness, .metallic = f.metallic, .reflectance = f.reflectance, .specular = f.specular};
            draw.base_color = {f.base_color_factor[0], f.base_color_factor[1], f.base_color_factor[2], f.base_color_factor[3]};
            draw.orm_view = map_view(m.orm);
            draw.normal_view = tangents ? map_view(m.normal) : nullptr;
            draw.emissive_view = map_view(m.emissive);
            const glm::vec3 glow{f.emissive_factor[0], f.emissive_factor[1], f.emissive_factor[2]};
            draw.emissive = {glow * f.emissive_strength, draw.emissive_view ? 1.0f : 0.0f};
            // An emissive map that failed: no glow from its factor alone.
            if (m.emissive >= 0 && !draw.emissive_view) draw.emissive = glm::vec4{0.0f};
            if (f.emissive && m.emissive < 0) draw.emissive = glm::vec4{0.0f};
            draw.maps = {f.ao_strength, f.normal_strength, draw.orm_view ? 1.0f : 0.0f, draw.normal_view ? 1.0f : 0.0f};
            // The relief needs no tangents: the shader maps a step on the
            // surface to one in the image by the screen's derivatives.
            draw.height_view = map_view(m.height);
            draw.height = {f.height_scale, draw.height_view ? 1.0f : 0.0f, f.height_reference, 0.0f};
            draw.snow_view = map_view(m.snow);
            // The mask layers (formats::MaskLayer) and the maps' UV sets.
            draw.mask_view = f.layers.empty() ? nullptr : map_view(m.mask);
            draw.layers = {};
            draw.layer_data = {0u, 0u, 0u, draw.layer_data[3] & posed_draw_bit};
            if (draw.mask_view) {
                const auto count = (std::min)(f.layers.size(), formats::max_mask_layers);
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& layer = f.layers[i];
                    const auto colour = layer.colour.value_or(std::array<float, 3>{1.0f, 1.0f, 1.0f});
                    draw.layers[i] = {colour[0], colour[1], colour[2], layer.strength};
                    const auto byte = [](const float value) { return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
                    const auto shift = static_cast<std::uint32_t>(8 * i);
                    draw.layer_data[0] |= byte(layer.roughness.value_or(0.0f)) << shift;
                    draw.layer_data[1] |= byte(layer.metallic.value_or(0.0f)) << shift;
                    const std::uint32_t flags = static_cast<std::uint32_t>(layer.channel) | (layer.colour ? 4u : 0u) | (layer.roughness ? 8u : 0u)
                        | (layer.metallic ? 16u : 0u) | (layer.blend == formats::LayerBlend::multiply ? 32u : 0u);
                    draw.layer_data[2] |= flags << shift;
                }
                draw.layer_data[3] |= static_cast<std::uint32_t>(count);
            }
            const auto second = [](const std::optional<formats::MaterialMap>& map) { return map && map->uv == 1; };
            // The packed ORM by its file's set (a single map's when alone).
            const bool orm_second = f.orm ? second(f.orm) : second(f.ao_map) || second(f.roughness_map) || second(f.metallic_map);
            draw.layer_data[3] |= (orm_second ? 1u << 8 : 0u) | (second(f.normal) ? 1u << 9 : 0u) | (second(f.emissive) ? 1u << 10 : 0u)
                | (second(f.height) ? 1u << 11 : 0u) | (second(f.snow) ? 1u << 12 : 0u) | (second(f.mask) ? 1u << 13 : 0u);
            if (f.wet) draw.layer_data[3] |= *f.wet ? always_wet_draw_bit : never_wet_draw_bit;
            if (const auto base = map_view(m.base_color)) view = base;
        }
        // What shines of the night's picture: its emission, unless its
        // material has one (the shader's night_glow, w 2).
        if (shining && !draw.emissive_view && glm::vec3{draw.emissive} == glm::vec3{0.0f}) {
            draw.emissive_view = gpu.night_textures[draw.image]->view;
            draw.emissive = {(std::max)(shining->glow.level * night_glow_margin, 1e-4f), 0.0f, 0.0f, 2.0f};
        }
        // The benchmark's study of the cut-outs (benchmark_cutout_study): a
        // cut-out whose texture never goes below its cut-off at any mip:
        // every texel at 1.25 times the cut-off or more (the alpha-to-
        // coverage's edge whole too; a mip's texels, their means, no lower),
        // without a material of its own (its maps and factors), its far
        // levels not lowered (mip_cut).
        if (benchmark_cutout_study() && draw.alpha_cutoff > 0.0f) {
            bool never = !draw.has_material && picture && picture->image &&
                         !picture->image->pixels.empty() &&
                         std::all_of(draw.mip_cut.begin(), draw.mip_cut.end(), [](const std::uint8_t f) { return f == 255; });
            if (never) {
                const int least = static_cast<int>(std::ceil(draw.alpha_cutoff * 1.25f * 255.0f));
                const auto& pixels = picture->image->pixels;
                for (std::size_t p = 3; p < pixels.size() && never; p += 4) never = pixels[p] >= least;
            }
            draw.never_cut = never;
            cutouts_made().fetch_add(1, std::memory_order_relaxed);
            if (never) never_cut_made().fetch_add(1, std::memory_order_relaxed);
        }
#ifdef OPENRTS_HAS_RAY_QUERY
        // The surface a ray meets (effects/ray_hit): its triangles' normals
        // (the mesh's own space; the level BLAS's turned by its rest pose in
        // build_ray_scene), and the drawn texture's mean in linear light (the
        // material's base colour map where it has one; a cut-out's holes
        // left out) times its base colour, as the main pass takes them
        // (model/experimental.wgsl: to_linear(texel) * base_color); its glow
        // the material's emission (times its map's mean).
        if (ray_data) {
            const auto last = (std::min)(range.first_index + range.index_count, static_cast<std::uint32_t>(model.indices.size()));
            draw.ray_normals.reserve(last > range.first_index ? (last - range.first_index) / 3 : 0);
            for (auto t = range.first_index; t + 2 < last; t += 3) {
                glm::vec3 corner[3]{};
                for (std::uint32_t k = 0; k < 3; ++k) {
                    const auto vertex = model.indices[t + k];
                    if (vertex < model.vertices.size()) corner[k] = to_vec3(model.vertices[vertex].position);
                }
                draw.ray_normals.push_back(detail::pack_hit_normal(glm::cross(corner[1] - corner[0], corner[2] - corner[0])));
            }
            const PrimitiveMaterialAsset* own =
                range.material < asset.materials.size() && !asset.materials[range.material].layers.empty() ? &asset.materials[range.material] : nullptr;
            const auto map_image = [&](const std::int32_t index) -> const MaterialMapAsset* {
                if (index < 0 || static_cast<std::size_t>(index) >= asset.material_maps.size()) return nullptr;
                const auto& map = asset.material_maps[static_cast<std::size_t>(index)];
                return map.image && map.image->image && map.image->image->width > 0 ? &map : nullptr;
            };
            auto& rays = detail::RayScene::get();
            const std::uint8_t cutoff = draw.alpha_cutoff > 0.0f ? draw.ray_cutoff : std::uint8_t{0};
            const auto mean_of = [&](const std::string& key, const formats::AceRgbaImage& image, const std::uint8_t cut) {
                return rays.texture_mean(key, cut, image.width, image.height, image.pixels.data());
            };
            if (const auto* base = own ? map_image(own->base_color) : nullptr) {
                draw.hit_colour = mean_of(base->key, *base->image->image, cutoff);
                draw.hit_known = true;
            } else if (picture && picture->image && picture->image->width > 0
                       && picture->source_path) {
                draw.hit_colour = mean_of(picture->source_path->key(), *picture->image, cutoff);
                draw.hit_known = true;
            }
            draw.hit_colour *= glm::vec3{draw.base_color};
            draw.hit_glow = glm::vec3{draw.emissive};
            if (draw.emissive.w > 1.5f) {
                draw.hit_glow = shining->glow.mean;
            } else if (draw.emissive.w > 0.5f) {
                if (const auto* glow = own ? map_image(own->emissive) : nullptr) draw.hit_glow *= mean_of(glow->key, *glow->image->image, 0);
            }
        }
#endif
        // The axes whose UVs stay within the image (keep_inside).
        if (point_count > 0) {
            constexpr float slack = 1e-3f;
            const bool u_inside = u_low >= -slack && u_high <= 1.0f + slack;
            const bool v_inside = v_low >= -slack && v_high <= 1.0f + slack;
            draw.height.w = (u_inside ? 1.0f : 0.0f) + (v_inside ? 2.0f : 0.0f);
        }
        if (editor_data && range.level == 0) pick.add(model, range, draw.world);
        if (gpu.geometry && gpu.geometry->train && range.level == 0 && draw.alpha.blend && draw.alpha.depth_write)
            add_panes(gpu.panes, model, range, draw.world, picture && picture->image ? &*picture->image : nullptr);
        // Its texture's pixels as drawn (an openRTS material's base colour
        // map instead of the shape's image): where it shows through (mark_labels).
        const formats::AceRgbaImage* drawn_image = nullptr;
        if (picture && picture->image && picture->image->width > 0)
            drawn_image = &*picture->image;
        if (range.material < asset.materials.size() && !asset.materials[range.material].layers.empty()) {
            const auto base = asset.materials[range.material].base_color;
            if (map_view(base)) {
                const auto& map = asset.material_maps[static_cast<std::size_t>(base)];
                drawn_image = map.image && map.image->image && map.image->image->width > 0 ? &*map.image->image : nullptr;
            }
        }
        if (fixed.alpha_test && !draw.alpha.alpha_test) draw.layer_data[3] |= rts_cutout_draw_bit;
        // Thin wires (renderer/thin_wires.hpp): its vertices' colours carry
        // their axes, the shaders widen them to a pixel at least.
        // Only an opaque material's (not glass, not a cut-out): the
        // experimental path draws them blended (ModelRenderer::prepare).
        if (const auto at = static_cast<std::size_t>(&range - model.draws.data()); at < gpu.thin_wire_draws.size() && gpu.thin_wire_draws[at]
            && !cuts && draw.material.shader != rts::NamedShader::blend_a_tex && draw.material.shader != rts::NamedShader::blend_a_tex_diff)
            draw.layer_data[3] |= thin_wire_draw_bit;
        gpu.draws.push_back(draw);
        views.push_back(*view);
        drawn_images.push_back(drawn_image);
    }
    if (model.rig) {
        // Wherever its clips take it (assets::reach_of).
        const auto reach = assets::reach_of(model);
        bounds.add({reach.low[0], reach.low[1], reach.low[2]});
        bounds.add({reach.high[0], reach.high[1], reach.high[2]});
    }
    gpu.bounds = bounds.sphere();
    gpu.pick_points = std::move(pick.points);
    gpu.pick_triangles = std::move(pick.triangles);
    gpu.pick_points.shrink_to_fit();
    gpu.pick_triangles.shrink_to_fit();
    gpu.panes.shrink_to_fit();
    gpu.pick_bytes = gpu.pick_points.size() * sizeof(glm::vec3) + gpu.pick_triangles.size() * sizeof(std::uint32_t);
    live_pick_bytes += gpu.pick_bytes;
    if (gpu.draws.empty()) return;
    const auto labels_from = std::chrono::steady_clock::now();
    mark_labels(model, gpu.draws, drawn_images);
    making_split.labels_ms = ms_since(labels_from);

    std::vector<std::byte> materials(gpu.draws.size() * material_stride);
    for (std::size_t i = 0; i < gpu.draws.size(); ++i) {
        const auto& draw = gpu.draws[i];
        // At night a shape with the night bit is drawn unlit (RTS 0x4B042C:
        // NamedShader 3): the Rostov backdrop's lit city, lit windows.
        const auto uniform = material_uniform(draw, draw.night_unlit ? night_texture_material : draw.material.light_material);
        std::memcpy(materials.data() + i * material_stride, &uniform, sizeof(uniform));
    }
    gpu.slot_count = static_cast<std::uint32_t>(gpu.draws.size());
    gpu.pools = pools;
    if (const auto range = pools->place_materials(materials.data(), gpu.slot_count, material_stride)) {
        gpu.material_range = *range;
    } else {
        gpu.material_own = std::make_unique<MaterialPage>(gpu.slot_count);
        gpu.material_own->buffer = create_buffer(device, WGPUBufferUsage_Storage, materials.size(), materials.data());
        gpu.material_range = {gpu.material_own.get(), 0, gpu.slot_count};
    }
    if (!gpu.material_range.page->buffer) {
        gpu.draws.clear();
        return;
    }

    // A binding per texture and filter (a draw's slot comes with each id):
    // the draws sharing them are drawn by one multi-draw call. A draw keeps
    // its slot even when one before it is dropped (the buffer is in slots).
    const auto bindings_from = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < gpu.draws.size(); ++i) {
        auto& draw = gpu.draws[i];
        draw.slot = gpu.material_range.base + static_cast<std::uint32_t>(i);
        draw.view = views[i];
        draw.binding = model_binding(gpu, views[i], draw, false);
    }
    making_split.bindings_ms = ms_since(bindings_from);
    std::erase_if(gpu.draws, [](const auto& draw) { return draw.binding == nullptr; });
    for (std::uint32_t i = 0; i < gpu.draws.size(); ++i) {
        const std::size_t level = gpu.draws[i].range.level;
        if (gpu.level_draws.size() <= level) gpu.level_draws.resize(level + 1);
        gpu.level_draws[level].push_back(i);
    }
}

ModelRenderer::ModelRenderer(const WGPUDevice device, const WGPUTextureFormat target_format)
    : impl_(std::make_unique<Impl>()) {
    // The RTS path's until set_shading_path chooses the experimental one.
    rts_path_material_maps();
    impl_->device = device;
    impl_->pools = std::make_shared<ModelPools>();
    impl_->pools->device = device;
    {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t length = 0;
        if (_dupenv_s(&value, &length, "OPENRTS_SHARED_MODEL_BUFFERS") == 0 && value && value[0] == '0') impl_->pools->enabled = false;
        std::free(value);
#else
        if (const char* value = std::getenv("OPENRTS_SHARED_MODEL_BUFFERS"); value && value[0] == '0') impl_->pools->enabled = false;
#endif
    }
    impl_->multi_draw_supported = wgpuDeviceHasFeature(device, WGPUFeatureName_IndirectFirstInstance);
    impl_->bc_textures = wgpuDeviceHasFeature(device, WGPUFeatureName_TextureCompressionBC);
    impl_->material_layout = create_material_layout(device);
    impl_->frame_layout = create_frame_layout(device);
    impl_->frame_buffer = create_buffer(device, WGPUBufferUsage_Uniform, sizeof(FrameUniform));

    static const std::vector<std::uint8_t> black_pixel{0, 0, 0, 255};
    impl_->black_texture = upload_rgba8_texture(device, {.width = 1, .height = 1, .pixels = &black_pixel}, "rts-unbound");
    if (impl_->black_texture.ok()) impl_->black_view = wgpuTextureCreateView(impl_->black_texture.texture.get(), nullptr);
    static const std::vector<std::uint8_t> white_pixel{255, 255, 255, 255};
    static const std::vector<std::uint8_t> flat_normal_pixel{128, 128, 255, 255};
    impl_->white_texture = upload_rgba8_texture(device, {.width = 1, .height = 1, .pixels = &white_pixel}, "material-orm-none");
    if (impl_->white_texture.ok()) impl_->white_view = wgpuTextureCreateView(impl_->white_texture.texture.get(), nullptr);
    impl_->flat_normal_texture = upload_rgba8_texture(device, {.width = 1, .height = 1, .pixels = &flat_normal_pixel}, "material-normal-none");
    if (impl_->flat_normal_texture.ok())
        impl_->flat_normal_view = wgpuTextureCreateView(impl_->flat_normal_texture.texture.get(), nullptr);

    impl_->effects_layout = create_scene_effects_layout(device);
    const std::array<WGPUBindGroupLayout, 3> layouts{impl_->material_layout, impl_->frame_layout, impl_->effects_layout};
    const WGPUPipelineLayoutDescriptor rts_layout_descriptor{.bindGroupLayoutCount = 2, .bindGroupLayouts = layouts.data()};
    const WGPUPipelineLayoutDescriptor experimental_layout_descriptor{.bindGroupLayoutCount = 3, .bindGroupLayouts = layouts.data()};
    const auto rts_layout = wgpuDeviceCreatePipelineLayout(device, &rts_layout_descriptor);
    const auto experimental_layout = wgpuDeviceCreatePipelineLayout(device, &experimental_layout_descriptor);

    // The pipelines, some ninety, are listed first and made together at the
    // end: the driver compiles each as it is made, 4 to 6 s one after another
    // when its cache has none of them (the first start of a version or of a
    // driver; an old processor 30). Each depends on its arguments alone.
    std::vector<std::function<void()>> makers;
    std::vector<WGPUShaderModule> shaders; // released once they are made
    const auto make = [&makers, device, target_format](WGPURenderPipeline& into, const WGPUPipelineLayout layout, const WGPUShaderModule shader,
                                                       const PipelineKey key, const bool cull, const bool tangents = false,
                                                       const StudyPipeline study = StudyPipeline::none) {
        makers.push_back([=, &into] { into = create_pipeline(device, layout, shader, target_format, key, cull, tangents, study); });
    };

    // Without the experimental path (OpenGL: experimental_path_possible)
    // its pipelines are not made: on older AMD drivers they do not link.
    const bool experimental_possible = experimental_path_possible();
    for (const auto path : {ShadingPath::rts_compatible, ShadingPath::experimental}) {
        const bool experimental = path == ShadingPath::experimental;
        if (experimental && !experimental_possible) continue;
        const auto shader = create_shader_module(device, experimental ? detail::shader_code("model/experimental") : detail::shader_code("model/rts"), experimental);
        shaders.push_back(shader);
        const auto pipeline_layout = experimental ? experimental_layout : rts_layout;
        for (const bool blend : {false, true}) {
            for (const bool depth_write : {false, true}) {
                for (const bool alpha_test : {false, true}) {
                    const PipelineKey key{.blend = blend, .depth_write = depth_write, .alpha_test = alpha_test};
                    make(impl_->pipelines[path_index(path)][key.index()], pipeline_layout, shader, key, true);
                    make(impl_->pipelines_two_sided[path_index(path)][key.index()], pipeline_layout, shader, key, false);
                }
            }
        }
        if (!experimental) {
            for (const bool cull : {true, false})
                make(impl_->rts_wire_pipelines[cull ? 0 : 1], pipeline_layout, shader,
                     {.blend = true, .depth_write = true, .alpha_test = false, .thin_wire = true}, cull);
        }
        if (experimental) {
            for (const bool depth_write : {false, true}) {
                const PipelineKey key{.blend = true, .depth_write = depth_write, .alpha_test = false, .thin_wire = true};
                for (const bool cull : {true, false})
                    make(impl_->wire_pipelines[0][cull ? 0 : 1][depth_write ? 1 : 0], pipeline_layout, shader, key, cull);
            }
            // The short ones of ordinary primitives (Impl::plain_for).
            if (plain_shaders()) {
                for (const bool blend : {false, true}) {
                    for (const bool depth_write : {false, true}) {
                        for (const bool alpha_test : {false, true}) {
                            if (blend && alpha_test) continue;
                            const PipelineKey key{.blend = blend, .depth_write = depth_write, .alpha_test = alpha_test, .plain = true};
                            make(impl_->plain_pipelines[key.state()], pipeline_layout, shader, key, true);
                        }
                    }
                }
                make(impl_->plain_equal, pipeline_layout, shader,
                     {.blend = false, .depth_write = false, .alpha_test = false, .plain = true}, true, false, StudyPipeline::equal);
                make(impl_->plain_wire, pipeline_layout, shader,
                     {.blend = true, .depth_write = true, .alpha_test = false, .thin_wire = true, .plain = true}, true);
            }
            for (const bool cull : {true, false}) {
                make(impl_->depth_first_prepass[cull ? 0 : 1][0], pipeline_layout, shader,
                     {.blend = false, .depth_write = true, .alpha_test = true}, cull, false, StudyPipeline::prepass);
                make(impl_->depth_first_equal[cull ? 0 : 1][0], pipeline_layout, shader,
                     {.blend = false, .depth_write = false, .alpha_test = false}, cull, false, StudyPipeline::equal);
                make(impl_->cab_depth_opaque[cull ? 0 : 1][0], pipeline_layout, shader,
                     {.blend = false, .depth_write = true, .alpha_test = false}, cull, false, StudyPipeline::prepass);
            }
        }
    }
    // The experimental path for models with tangents (a normal map).
    if (experimental_possible) {
        const auto shader = create_shader_module(device, detail::shader_code("model/experimental"), true, true);
        shaders.push_back(shader);
        for (const bool blend : {false, true}) {
            for (const bool depth_write : {false, true}) {
                for (const bool alpha_test : {false, true}) {
                    const PipelineKey key{.blend = blend, .depth_write = depth_write, .alpha_test = alpha_test};
                    make(impl_->tangent_pipelines[key.index()], experimental_layout, shader, key, true, true);
                    make(impl_->tangent_pipelines_two_sided[key.index()], experimental_layout, shader, key, false, true);
                }
            }
        }
        for (const bool cull : {true, false}) {
            make(impl_->depth_first_prepass[cull ? 0 : 1][1], experimental_layout, shader,
                 {.blend = false, .depth_write = true, .alpha_test = true}, cull, true, StudyPipeline::prepass);
            make(impl_->depth_first_equal[cull ? 0 : 1][1], experimental_layout, shader,
                 {.blend = false, .depth_write = false, .alpha_test = false}, cull, true, StudyPipeline::equal);
            make(impl_->cab_depth_opaque[cull ? 0 : 1][1], experimental_layout, shader,
                 {.blend = false, .depth_write = true, .alpha_test = false}, cull, true, StudyPipeline::prepass);
        }
        for (const bool depth_write : {false, true}) {
            const PipelineKey key{.blend = true, .depth_write = depth_write, .alpha_test = false, .thin_wire = true};
            for (const bool cull : {true, false})
                make(impl_->wire_pipelines[1][cull ? 0 : 1][depth_write ? 1 : 0], experimental_layout, shader, key, cull, true);
        }
    }
    // The benchmark's study of the cut-outs: its pipelines, made only when
    // it runs (benchmark_cutout_study, set before the renderer is made).
    if (experimental_possible && benchmark_cutout_study()) {
        for (const bool tangents : {false, true}) {
            const auto shader = create_shader_module(device, detail::shader_code("model/experimental"), true, tangents);
            shaders.push_back(shader);
            const std::size_t t = tangents ? 1 : 0;
            for (const bool cull : {true, false}) {
                const std::size_t c = cull ? 0 : 1;
                for (const bool blend : {false, true})
                    for (const bool depth_write : {false, true}) {
                        const PipelineKey key{.blend = blend, .depth_write = depth_write, .alpha_test = true};
                        make(impl_->study_early[c][t][key.index()], experimental_layout, shader, key, cull, tangents, StudyPipeline::early);
                    }
            }
        }
        impl_->study_ready = true;
    }

    // Depth only: group 1 is the pass's view-projection and the instances.
    {
        std::array<WGPUBindGroupLayoutEntry, 4> entries{};
        entries[0].binding = 0;
        entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
        entries[0].buffer.type = WGPUBufferBindingType_Uniform;
        entries[0].buffer.hasDynamicOffset = true;
        entries[0].buffer.minBindingSize = depth_frame_size;
        const std::array<std::uint64_t, 3> storage_sizes{sizeof(GpuInstance), sizeof(IdEntry), sizeof(GpuLocal)};
        for (std::uint32_t i = 0; i < storage_sizes.size(); ++i) {
            entries[i + 1].binding = i + 1;
            entries[i + 1].visibility = WGPUShaderStage_Vertex;
            entries[i + 1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
            entries[i + 1].buffer.minBindingSize = storage_sizes[i];
        }
        const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
        impl_->depth_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
        impl_->depth_buffer = create_buffer(device, WGPUBufferUsage_Uniform, Impl::depth_slots * Impl::depth_stride);
        const std::array<WGPUBindGroupLayout, 2> depth_layouts{impl_->material_layout, impl_->depth_layout};
        const WGPUPipelineLayoutDescriptor depth_layout_descriptor{.bindGroupLayoutCount = 2, .bindGroupLayouts = depth_layouts.data()};
        const auto depth_pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &depth_layout_descriptor);
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = wgsl_name(detail::shader_code("model/depth"))};
        const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
        const auto shader = wgpuDeviceCreateShaderModule(device, &shader_descriptor);
        shaders.push_back(shader);
        const auto depth = [&](const std::size_t at, const bool shadow, const bool cutout, const bool cull, const bool portal = false,
                               const bool pick = false, const bool surfaces = false) {
            makers.push_back([=, &into = impl_->depth_pipelines[at]] {
                into = create_depth_pipeline(device, depth_pipeline_layout, shader, shadow, cutout, cull, portal, pick, surfaces);
            });
        };
        depth(0, true, false, false);
        depth(1, true, true, false);
        depth(2, false, false, true);
        depth(3, false, true, true);
        depth(4, false, false, false);
        depth(5, false, true, false);
        depth(6, false, false, true, true);
        depth(7, false, true, true, true);
        depth(8, false, false, false, true);
        depth(9, false, true, false, true);
        depth(10, false, false, true, false, true);
        depth(11, false, true, true, false, true);
        depth(12, false, false, false, false, true);
        depth(13, false, true, false, false, true);
        for (std::size_t k = 0; k < 8; ++k) depth(14 + k, false, (k & 1) != 0, (k & 2) == 0, (k & 4) != 0, false, true);
        for (std::size_t k = 0; k < impl_->motion_pipelines.size(); ++k) {
            makers.push_back([=, &into = impl_->motion_pipelines[k]] {
                into = create_motion_pipeline(device, depth_pipeline_layout, shader, (k & 1) != 0, (k & 2) == 0);
            });
        }

        // OpenGL's one context goes from thread to thread under a lock: there
        // in turn, as before.
        if (models_made_off_thread()) {
            TaskPool pool{std::clamp<std::size_t>(core::available_processors(), 2, 8) - 1};
            pool.start(std::move(makers));
            pool.wait();
        } else {
            for (const auto& maker : makers) maker();
        }
        for (const auto each : shaders) wgpuShaderModuleRelease(each);
        wgpuPipelineLayoutRelease(rts_layout);
        wgpuPipelineLayoutRelease(experimental_layout);
        wgpuPipelineLayoutRelease(depth_pipeline_layout);
    }
    impl_->rts_wires_ready = impl_->rts_wire_pipelines[0] && impl_->rts_wire_pipelines[1];
    if (experimental_possible) {
        impl_->depth_first_ready = true;
        for (const auto* set : {&impl_->depth_first_prepass, &impl_->depth_first_equal})
            for (const auto& by_cull : *set)
                for (const auto pipeline : by_cull)
                    if (!pipeline) impl_->depth_first_ready = false;
        impl_->cab_depth_ready = impl_->depth_first_ready;
        for (const auto& by_cull : impl_->cab_depth_opaque)
            for (const auto pipeline : by_cull)
                if (!pipeline) impl_->cab_depth_ready = false;
        impl_->wire_pipelines_ready = true;
        for (const auto& by_tangents : impl_->wire_pipelines)
            for (const auto& by_cull : by_tangents)
                for (const auto pipeline : by_cull)
                    if (!pipeline) impl_->wire_pipelines_ready = false;
        if (plain_shaders()) {
            impl_->plain_ready = impl_->plain_equal && impl_->plain_wire;
            for (std::size_t state = 0; state < pipeline_variant_count; ++state) // blended and alpha-tested both: none
                if ((state & 6u) != 6u && !impl_->plain_pipelines[state]) impl_->plain_ready = false;
        }
    }
}

ModelRenderer::~ModelRenderer() = default;
ModelRenderer::ModelRenderer(ModelRenderer&&) noexcept = default;
ModelRenderer& ModelRenderer::operator=(ModelRenderer&&) noexcept = default;

bool ModelRenderer::ready() const noexcept {
    return impl_ && impl_->ready();
}

void ModelRenderer::set_shading_path(ShadingPath path) noexcept {
    if (!impl_) return;
    // Its pipelines not made (experimental_path_possible): the RTS path.
    if (path == ShadingPath::experimental && !impl_->pipelines[path_index(ShadingPath::experimental)][0]) path = ShadingPath::rts_compatible;
    impl_->shading = path;
    if (path == ShadingPath::experimental) {
        impl_->experimental_resources = true;
        all_material_maps_wanted();
    }
}

bool ModelRenderer::experimental_resources() const noexcept {
    return impl_ && impl_->experimental_resources.load();
}

void ModelRenderer::want_editor_resources() noexcept {
    if (impl_) impl_->editor_resources = true;
}

bool ModelRenderer::editor_resources() const noexcept {
    return impl_ && impl_->editor_resources.load();
}

ShadingPath ModelRenderer::shading_path() const noexcept {
    return impl_ ? impl_->shading : ShadingPath::rts_compatible;
}

void ModelRenderer::set_face_culling(const bool enabled) noexcept {
    if (impl_) impl_->face_culling = enabled;
}

bool ModelRenderer::face_culling() const noexcept {
    return impl_ ? impl_->face_culling : true;
}

void ModelRenderer::set_multi_draw(const bool enabled) noexcept {
    if (impl_) impl_->multi_draw = enabled;
}

bool ModelRenderer::multi_draw() const noexcept {
    return impl_ && impl_->multi_draw && impl_->multi_draw_supported;
}

bool ModelRenderer::multi_draw_supported() const noexcept {
    return impl_ && impl_->multi_draw_supported;
}

void ModelRenderer::set_batching(const bool enabled) noexcept {
    if (impl_) impl_->batching = enabled;
}

bool ModelRenderer::batching() const noexcept {
    return impl_ && impl_->batching;
}

ModelRenderer::MakingSplit ModelRenderer::last_making_split() noexcept {
    return making_split;
}

namespace {

// The world matrix of every node (its local times its parents', up to the
// root) and its normal matrix, appended to `out` in node order. Each node
// takes its parent's world once it is known: an animated instance's palette
// (a car: some 20 nodes, 500 cars a frame at a big station) was walked up to
// the root for every node, and its normal matrix was a full 4 x 4 inverse;
// the shaders take only the normal matrix's xyz rows (as the instance's).
void append_locals(std::vector<GpuLocal>& out, const std::vector<glm::mat4>& local, const std::vector<std::int32_t>& hierarchy) {
    const auto count = local.size();
    const auto first = out.size();
    out.resize(first + count);
    std::vector<std::uint8_t> known(count, 0);
    std::vector<std::size_t> chain;
    const auto parent = [&](const std::size_t index) -> std::int64_t {
        return index < hierarchy.size() ? hierarchy[index] : -1;
    };
    for (std::size_t start = 0; start < count; ++start) {
        if (known[start]) continue;
        // Up to a node already known, or the root (a loop stops at count).
        chain.clear();
        std::int64_t current = static_cast<std::int64_t>(start);
        while (current >= 0 && static_cast<std::size_t>(current) < count && !known[static_cast<std::size_t>(current)]
               && chain.size() <= count) {
            chain.push_back(static_cast<std::size_t>(current));
            current = parent(static_cast<std::size_t>(current));
        }
        glm::mat4 world = current >= 0 && static_cast<std::size_t>(current) < count && known[static_cast<std::size_t>(current)]
                              ? out[first + static_cast<std::size_t>(current)].matrix
                              : glm::mat4{1.0f};
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            world = world * local[*it];
            out[first + *it] = {.matrix = world, .normal = glm::mat4{glm::inverseTranspose(glm::mat3{world})}};
            known[*it] = 1;
        }
    }
}

} // namespace

RenderModel ModelRenderer::create_model(StreamedModelAsset&& asset) {
    RenderModel result;
    making_split = {};
    using split_clock = std::chrono::steady_clock;
    const auto split_ms = [](const split_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(split_clock::now() - from).count();
    };
    auto split_at = split_clock::now();
    if (!ready() || !asset.ok()) return result;
    const auto& model = asset.model;
    if (model.vertices.empty() || model.indices.empty()) return result;

    auto gpu = std::make_shared<RenderModel::Impl>();
    gpu->source = asset.source_path;
    gpu->alternative_texture = model.description.alternative_texture;
    gpu->texture_folders = asset.texture_folders;
    gpu->texture_key = asset.texture_key;
    gpu->lights = model.description.lights;
    gpu->pickup = model.description.pickup;
    gpu->dependencies = asset.dependency_keys();
    gpu->material_messages = asset.material_messages;
    gpu->primitives.reserve(model.materials.size());
    for (std::size_t i = 0; i < model.materials.size(); ++i) {
        const auto& state = model.materials[i];
        ModelPrimitive p{.index = static_cast<std::uint32_t>(i), .image = assets::material_image(model, static_cast<std::uint32_t>(i))};
        p.shader = state.shader;
        if (state.vertex_state) {
            p.light_material = state.light_material;
            if (state.node >= 0 && static_cast<std::size_t>(state.node) < model.nodes.size())
                p.matrix = model.nodes[static_cast<std::size_t>(state.node)].name;
        }
        p.shape_light_material = i < asset.original_light.size() ? asset.original_light[i] : p.light_material;
        // openRTS's material (PBR stage 4) and where its fields came from.
        p.name = state.name;
        if (i < asset.materials.size()) {
            p.material = asset.materials[i].material;
            p.material_layers = asset.materials[i].layers;
        } else {
            p.material = rts_material(p.light_material);
        }
        for (const auto& draw : model.draws)
            if (draw.material == i) ++p.draws;
        gpu->primitives.push_back(std::move(p));
    }
    {
        // Kept for every model: animations, and posing named nodes (bogies,
        // wheels) of rolling stock.
        auto rig = std::make_shared<assets::Model>();
        rig->nodes = model.nodes;
        rig->parents = model.parents;
        rig->animations = model.animations;
        rig->wheels = model.wheels;
        rig->images = model.images; // a train's displays find theirs by name (viewer/src/train_displays.cpp)
        rig->rig = model.rig;
        // The pantographs' own geometry (the nearest level's primitives on a
        // PANTOGRAPH* node or under one): where each one's head is when up,
        // for its arcs (the viewer's fit_shapes).
        {
            const auto pantograph = [&](std::int32_t node) {
                for (std::size_t guard = 0; node >= 0 && static_cast<std::size_t>(node) < model.nodes.size() && guard <= model.nodes.size();
                     ++guard) {
                    const auto& name = model.nodes[static_cast<std::size_t>(node)].name;
                    if (name.size() >= 10) {
                        std::string head = name.substr(0, 10);
                        for (auto& c : head) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                        if (head == "PANTOGRAPH") return true;
                    }
                    node = static_cast<std::size_t>(node) < model.parents.size() ? model.parents[static_cast<std::size_t>(node)] : -1;
                }
                return false;
            };
            std::unordered_map<std::uint32_t, std::uint32_t> kept;
            for (const auto& draw : model.draws) {
                if (draw.level != 0 || draw.node < 0 || !pantograph(draw.node)) continue;
                assets::Draw range = draw;
                range.first_index = static_cast<std::uint32_t>(rig->indices.size());
                range.index_count = 0;
                for (std::uint32_t k = 0; k < draw.index_count && draw.first_index + k < model.indices.size(); ++k) {
                    const auto index = model.indices[draw.first_index + k];
                    if (index >= model.vertices.size()) continue;
                    const auto [it, added] = kept.try_emplace(index, static_cast<std::uint32_t>(rig->vertices.size()));
                    if (added) rig->vertices.push_back(model.vertices[index]);
                    rig->indices.push_back(it->second);
                    ++range.index_count;
                }
                rig->draws.push_back(range);
            }
        }
        gpu->rig = std::move(rig);
        // The WHEELS* nodes' drawn wheels (RenderModel::wheel).
        gpu->wheels = model.wheels;
        gpu->tail_discs = asset.tail_discs;
        gpu->mirrors = asset.mirrors;
    }

    // Thin wires (renderer/thin_wires.hpp, testers 2026-12-20: wires rippled
    // under the TAA and DLAA): each one's vertices keep their way out from its
    // axis in their colours, which those draws read for nothing else.
    // (Not on a model held by bones: its vertices' colours are the bones'.)
    const auto wires = model.rig ? ThinWires{} : find_thin_wires(model);
    if (wires.any()) gpu->thin_wire_draws = wires.draws;
    gpu->own_wires = wires.any() && model.origin.importer == catenary_importer;
    std::vector<GpuVertex> vertices;
    vertices.reserve(model.vertices.size());
    for (std::size_t i = 0; i < model.vertices.size(); ++i) {
        const auto& vertex = model.vertices[i];
        const bool wire = i < wires.replaced.size() && wires.replaced[i];
        vertices.push_back({
            .position = {vertex.position[0], vertex.position[1], vertex.position[2]},
            .normal = {vertex.normal[0], vertex.normal[1], vertex.normal[2]},
            .uv = {vertex.uv[0], vertex.uv[1]},
            .colour1 = wire ? wires.colours[i][0] : vertex.colour1,
            .colour2 = wire ? wires.colours[i][1] : vertex.colour2,
        });
        // Held by bones: their numbers and their shares instead
        // (model/interface.wgsl's bones_matrix).
        if (model.rig && i < model.influences.size() && model.influences[i].tied()) {
            const auto& by = model.influences[i];
            const auto packed = [](const std::array<std::uint8_t, 4>& four) {
                return std::uint32_t{four[0]} | (std::uint32_t{four[1]} << 8) | (std::uint32_t{four[2]} << 16) | (std::uint32_t{four[3]} << 24);
            };
            vertices.back().colour1 = packed(by.bones);
            vertices.back().colour2 = packed(by.shares);
        }
    }
    if (model.rig && !model.influences.empty()) {
        // As it is at rest: what an instance without a pose is drawn by.
        const bool by_nodes = std::any_of(model.draws.begin(), model.draws.end(),
                                          [&](const auto& draw) { return draw.node >= 0 && !assets::held_by_bones(model, draw); });
        if (by_nodes) {
            std::vector<glm::mat4> local(model.nodes.size());
            for (std::size_t k = 0; k < local.size(); ++k) local[k] = shape_matrix(model.nodes[k]);
            append_locals(gpu->rest_locals, local, model.parents);
        }
        gpu->bones_from = gpu->rest_locals.size();
        gpu->bone_count = model.rig->bones.size();
        anim::Pose pose;
        anim::rest_pose(*model.rig, pose);
        std::vector<anim::Matrix34> joints(model.rig->joints.size()), bones(model.rig->bones.size());
        anim::place_joints(*model.rig, pose, joints);
        anim::skin_matrices(*model.rig, joints, bones);
        for (const auto& bone : bones) gpu->rest_locals.push_back({.matrix = bone.matrix(), .normal = bone.matrix()});
    }
    auto geometry = std::make_shared<GpuGeometry>();
    // In a shared page (ModelPools); a normal-mapped model or one with a
    // second UV set keeps its own, its tangents and second set beside its
    // vertices (GpuExtra).
    const bool tangents = model.tangents.size() == model.vertices.size();
    const bool extra = tangents || model.second_uv;
    if (!extra) {
        if (const auto range = impl_->pools->place_geometry(vertices.data(), vertices.size(), sizeof(GpuVertex), model.indices.data(),
                                                            model.indices.size())) {
            geometry->pools = impl_->pools;
            geometry->range = *range;
            geometry->vertices = range->page->vertices;
            geometry->indices = range->page->indices;
        }
    }
    if (!geometry->range.page) {
        geometry->vertices = create_buffer(
            impl_->device, WGPUBufferUsage_Vertex | ray_input(), vertices.size() * sizeof(GpuVertex), vertices.data());
        geometry->indices = create_buffer(
            impl_->device, WGPUBufferUsage_Index | ray_input(), model.indices.size() * sizeof(std::uint32_t), model.indices.data());
    }
    if (!geometry->vertices || !geometry->indices) return result;
    geometry->bytes = vertices.size() * sizeof(GpuVertex) + model.indices.size() * sizeof(std::uint32_t);
    geometry->vertex_count = vertices.size();
    if (extra) {
        std::vector<GpuExtra> extras(model.vertices.size());
        for (std::size_t i = 0; i < extras.size(); ++i) {
            if (tangents) {
                for (std::size_t k = 0; k < 4; ++k)
                    extras[i].tangent[k] = static_cast<std::int16_t>(std::lround(std::clamp(model.tangents[i][k], -1.0f, 1.0f) * 32767.0f));
            }
            const auto& v = model.vertices[i];
            extras[i].uv2[0] = model.second_uv ? v.uv2[0] : v.uv[0];
            extras[i].uv2[1] = model.second_uv ? v.uv2[1] : v.uv[1];
        }
        geometry->tangents = create_buffer(impl_->device, WGPUBufferUsage_Vertex, extras.size() * sizeof(GpuExtra), extras.data());
        if (geometry->tangents) geometry->bytes += extras.size() * sizeof(GpuExtra);
    }
    geometry->train = asset.source_path.key().rfind("trains/", 0) == 0;
    live_geometry_bytes += geometry->bytes;
    if (geometry->train) live_train_geometry_bytes += geometry->bytes;
    count_model_upload(geometry->bytes); // the benchmark's loading (gpu_work.hpp)
    gpu->geometry = std::move(geometry);

    making_split.geometry_ms = split_ms(split_at);
    split_at = split_clock::now();
    gpu->textures.resize(model.images.size());
    gpu->availability.resize(model.images.size(), TextureAvailability::missing);
    gpu->night_textures.resize(asset.night.size());
    for (std::size_t i = 0; i < model.images.size() && i < asset.textures.size(); ++i) {
        gpu->availability[i] = impl_->texture_for(asset.textures[i], gpu->textures[i]);
    }
    making_split.textures_ms = split_ms(split_at);
    split_at = split_clock::now();
    const auto has = [](const std::vector<std::string>& list, const char* item) {
        return std::find(list.begin(), list.end(), item) != list.end();
    };
    gpu->night_unlit = (model.description.alternative_texture & 0x100u) != 0 && has(asset.texture_folders, "NIGHT");

    impl_->create_draws(*gpu, asset);
    making_split.draws_ms = split_ms(split_at);
    if (gpu->draws.empty()) return result;

    result.impl_ = std::move(gpu);
    return result;
}

std::shared_ptr<const void> ModelRenderer::replace_texture(const core::VirtualPath& path, const formats::AceRgbaImage& image) {
    if (!impl_) return nullptr;
    auto texture = impl_->upload(path, image);
    const std::lock_guard lock(impl_->shared_mutex);
    if (texture) impl_->texture_cache[path.key()] = texture;
    return texture;
}

void ModelRenderer::forget_textures() {
    if (!impl_) return;
    const std::lock_guard lock(impl_->shared_mutex);
    impl_->texture_cache.clear();
}

void ModelRenderer::forget_texture(const core::VirtualPath& path) {
    if (!impl_) return;
    const std::lock_guard lock(impl_->shared_mutex);
    impl_->texture_cache.erase(path.key());
}

void ModelRenderer::forget_material_maps(const std::unordered_set<std::string>& files) {
    if (!impl_ || files.empty()) return;
    const std::lock_guard lock(impl_->shared_mutex);
    // A map's key (model_materials.cpp's map_key): "material <kind> ..." with
    // the keys of the files it is made of.
    std::erase_if(impl_->texture_cache, [&](const auto& entry) {
        if (!entry.first.starts_with("material ")) return false;
        return std::any_of(files.begin(), files.end(), [&](const std::string& file) { return entry.first.find(file) != std::string::npos; });
    });
}

void ModelRenderer::replace(RenderModel& slot, RenderModel&& next) {
    retire(std::move(slot));
    slot = std::move(next);
}

void ModelRenderer::retire(RenderModel&& model) {
    if (impl_ && model.impl_) impl_->retired.retire(std::move(model.impl_));
    model.impl_.reset();
}

namespace {

void on_frame_done(const WGPUQueueWorkDoneStatus status, void* queue, void* frame) {
    if (status == WGPUQueueWorkDoneStatus_Success || status == WGPUQueueWorkDoneStatus_InstanceDropped) {
        static_cast<GpuRetireQueue*>(queue)->complete(reinterpret_cast<std::uintptr_t>(frame));
    }
}

} // namespace

void ModelRenderer::frame_submitted(const WGPUQueue queue) {
    if (!impl_ || !queue) return;
    const auto frame = impl_->retired.submit();
    wgpuQueueOnSubmittedWorkDone(queue, {
        .mode = WGPUCallbackMode_AllowSpontaneous,
        .callback = on_frame_done,
        .userdata1 = &impl_->retired,
        .userdata2 = reinterpret_cast<void*>(static_cast<std::uintptr_t>(frame)),
    });
}

std::size_t ModelRenderer::collect_retired() {
    if (!impl_ || device_lost()) return 0;
    wgpuDevicePoll(impl_->device, false, nullptr);
    return impl_->retired.collect();
}

std::string ModelRenderer::draw_report(const std::size_t top) const {
    if (!impl_) return {};
    struct Row {
        const RenderModel::Impl* model = nullptr;
        std::size_t calls = 0, instances = 0, singles = 0, translucent = 0;
    };
    std::unordered_map<const RenderModel::Impl*, Row> rows;
    std::size_t singles = 0;
    for (const auto& batch : impl_->batches) {
        auto& row = rows[batch.model];
        row.model = batch.model;
        ++row.calls;
        row.instances += batch.count;
        if (batch.count == 1) {
            ++row.singles;
            ++singles;
        }
        if (batch.translucent) ++row.translucent;
    }
    std::vector<Row> sorted;
    sorted.reserve(rows.size());
    for (const auto& [_, row] : rows) sorted.push_back(row);
    std::sort(sorted.begin(), sorted.end(), [](const Row& a, const Row& b) { return a.calls > b.calls; });
    std::ostringstream out;
    out << "draw calls: " << impl_->batches.size() << " from " << rows.size() << " models, " << singles
        << " of one instance; " << impl_->last_commands << " commands (multi-draw " << (impl_->use_multi_draw() ? "on" : "off")
        << ")\n";
    // What changes between calls as they are recorded (render()): the
    // pipeline, the vertex and index buffers (a shared page's or a model's
    // own, ModelPools), the draw's binding (its material page and textures);
    // and how often it would change were a binding per model and texture
    // (as until 2026-11-20).
    {
        std::size_t pipelines = 0, buffers = 0, bindings = 0, textures = 0, translucent = 0;
        std::size_t last_pipeline = SIZE_MAX;
        const void* last_buffers = nullptr;
        const void* last_binding = nullptr;
        std::pair<const void*, const void*> last_texture{nullptr, nullptr};
        for (const auto& batch : impl_->batches) {
            if (batch.pipeline.index() != last_pipeline) ++pipelines;
            if (batch.model->geometry->buffers() != last_buffers) ++buffers;
            if (batch.binding != last_binding) ++bindings;
            const std::pair<const void*, const void*> texture{batch.model, batch.draw ? static_cast<const void*>(batch.draw->view) : nullptr};
            if (texture != last_texture || batch.pipeline.index() != last_pipeline) ++textures;
            last_pipeline = batch.pipeline.index();
            last_buffers = batch.model->geometry->buffers();
            last_binding = batch.binding;
            last_texture = texture;
            if (batch.translucent) ++translucent;
        }
        out << "  switches: " << pipelines << " pipelines, " << buffers << " buffers, " << bindings << " bindings; "
            << textures << " were a binding per model and texture; " << translucent << " translucent calls; "
            << impl_->frame_locals.size() << " node matrices of animated instances ("
            << impl_->frame_locals.size() * sizeof(impl_->frame_locals[0]) / 1024 << " KB a frame)\n";
    }
    // At the nearest level: the shape's parts, and how few draws one per
    // material (primitive state) would leave, the most merging could do.
    std::size_t all_parts = 0, all_states = 0;
    for (const auto& [model, _] : rows) {
        if (!model) continue;
        std::set<std::uint32_t> states;
        for (const auto& draw : model->draws) {
            if (draw.range.level != 0) continue;
            ++all_parts;
            states.insert(draw.range.material);
        }
        all_states += states.size();
    }
    out << "  nearest level: " << all_parts << " parts in these models, " << all_states << " materials\n";
    for (std::size_t i = 0; i < sorted.size() && i < top; ++i) {
        const auto& row = sorted[i];
        std::size_t parts = 0;
        std::set<std::uint32_t> states;
        if (row.model) {
            for (const auto& draw : row.model->draws) {
                if (draw.range.level != 0) continue;
                ++parts;
                states.insert(draw.range.material);
            }
        }
        out << "  " << row.calls << " calls, " << row.instances << " instances, " << row.singles << " single, " << row.translucent
            << " translucent; nearest level " << parts << " parts, " << states.size()
            << " materials: " << (row.model ? row.model->source.str() : std::string("?")) << '\n';
    }
    return out.str();
}

CutoutStats ModelRenderer::cutout_stats() const {
    if (!impl_) return {};
    auto stats = impl_->cutout_frame;
    stats.made = cutouts_made().load(std::memory_order_relaxed);
    stats.never_cut_made = never_cut_made().load(std::memory_order_relaxed);
    return stats;
}

ModelRendererStats ModelRenderer::stats() const {
    if (!impl_) return {};
    std::size_t live = 0;
    std::uint64_t bytes = 0, train_bytes = 0, rgba8_bytes = 0;
    {
        const std::lock_guard lock(impl_->shared_mutex);
        for (const auto& [_, weak] : impl_->texture_cache) {
            const auto texture = weak.lock();
            if (!texture) continue;
            ++live;
            bytes += texture->bytes;
            if (texture->train) train_bytes += texture->bytes;
            if (texture->rgba8) rgba8_bytes += texture->bytes;
        }
    }
    return {
        .cached_textures = live,
        .texture_bytes = bytes,
        .train_texture_bytes = train_bytes,
        .rgba8_texture_bytes = rgba8_bytes,
        .geometry_bytes = live_geometry_bytes.load(),
        .train_geometry_bytes = live_train_geometry_bytes.load(),
        .pick_mesh_bytes = live_pick_bytes.load(),
        .retired_pending = impl_->retired.pending(),
        .completed_frame = impl_->retired.completed_frame(),
        .instances = impl_->last_instances,
        .primitives = impl_->last_primitives,
        .plain_primitives = impl_->last_plain,
        .draw_calls = impl_->last_draw_calls,
        .draw_commands = impl_->last_commands,
    };
}

ModelFrameCounts ModelRenderer::frame_counts() const noexcept {
    if (!impl_) return {};
    return {.instances = impl_->last_instances,
            .primitives = impl_->last_primitives,
            .draw_calls = impl_->last_draw_calls,
            .draw_commands = impl_->last_commands};
}

void ModelRenderer::begin_frame(const ModelFrameContext& frame) {
    if (!impl_) return;
    impl_->frame = frame;
    static std::atomic<std::uint64_t> frames{0};
    impl_->frame_stamp = frames.fetch_add(1, std::memory_order_relaxed) + 1;
    impl_->prepared = false;
    impl_->uploaded = false;
    impl_->queue.clear();
    impl_->own_count = 0;
    impl_->still_drawn.clear();
    impl_->frame_materials.clear();
    impl_->frame_overrides.clear();
    impl_->frame_unlit.clear();
    impl_->frame_hidden.clear();
    impl_->frame_models.clear();
    impl_->frame_locals.clear();
    impl_->frame_posed = 0;
}

void ModelRenderer::submit(RenderModel& model, const ModelTransform& transform) {
    if (!impl_ || !model.impl_) return;
    enqueue(model, transform);
    const auto& rest = model.impl_->rest_locals;
    if (rest.empty()) return;
    auto& queued = *impl_->queue.back();
    queued.matrices = static_cast<std::ptrdiff_t>(impl_->frame_locals.size());
    queued.matrix_count = rest.size();
    queued.pose = 1;
    impl_->frame_locals.insert(impl_->frame_locals.end(), rest.begin(), rest.end());
    ++impl_->frame_posed;
}

void ModelRenderer::submit(RenderModel& model, const ModelTransform& transform, const BonePose& pose) {
    if (!impl_ || !model.impl_) return;
    const auto& gpu = *model.impl_;
    if (gpu.bone_count == 0 || pose.bones.empty()) {
        submit(model, transform);
        return;
    }
    enqueue(model, transform);
    auto& locals = impl_->frame_locals;
    const auto first = locals.size();
    locals.insert(locals.end(), gpu.rest_locals.begin(), gpu.rest_locals.end());
    // A frame ago, in the instance's space of now.
    const auto& before = pose.before.size() == pose.bones.size() ? pose.before : pose.bones;
    const bool stood = pose.stood && *pose.stood != transform;
    const glm::mat4 then = stood ? glm::inverse(transform) * *pose.stood : glm::mat4{1.0f};
    const auto count = (std::min)(gpu.bone_count, pose.bones.size());
    for (std::size_t k = 0; k < count; ++k) {
        auto& local = locals[first + gpu.bones_from + k];
        local.matrix = pose.bones[k].matrix();
        local.normal = before[k].matrix();
        if (stood) local.normal = then * local.normal;
    }
    auto& queued = *impl_->queue.back();
    queued.matrices = static_cast<std::ptrdiff_t>(first);
    queued.matrix_count = gpu.rest_locals.size();
    queued.pose = pose.stamp;
    ++impl_->frame_posed;
}

bool ModelRenderer::has_posed() const noexcept {
    return impl_ && impl_->frame_posed > 0;
}

void ModelRenderer::enqueue(RenderModel& model, const ModelTransform& transform) {
    impl_->hold(model.impl_);
    std::uint8_t level = 0;
    const auto& distances = model.impl_->level_distances;
    if (distances.size() > 1) level = impl_->level_at(distances, glm::vec3{transform * glm::vec4{model.impl_->bounds.center, 1.0f}});
    auto& impl = *impl_;
    if (impl.own_count == impl.own.size()) impl.own.emplace_back();
    auto& queued = impl.own[impl.own_count];
    queued = {.model = model.impl_.get(), .transform = transform, .level = level};
    queued.moving = impl.submit_moving;
    queued.train = impl.submit_train;
    queued.slot = static_cast<std::uint32_t>(impl.still.size() + impl.own_count);
    ++impl.own_count;
    impl.queue.push_back(&queued);
}

void ModelRenderer::set_still(const std::size_t count, const std::span<const StillRun> kept, const std::span<const StillObject> fresh) {
    if (!impl_) return;
    OPENRTS_ZONE("models: still objects");
    auto& impl = *impl_;
    carry_over(impl.still, impl.still_spare, count, kept);
    carry_over(impl.still_data, impl.still_data_spare, count, kept);
    carry_over(impl.still_rings, impl.still_rings_spare, count, kept);
    carry_over(impl.instance_spheres, impl.instance_spheres_spare, count, kept);
    impl.instance_owners.resize(count);
    impl.instance_portals.assign(count, 0);
    for (std::size_t k = 0; k < count; ++k) {
        const auto owner = static_cast<std::uint32_t>(k + 1);
        impl.instance_owners[k] = owner;
        impl.still[k].queued.owner = owner;
        impl.still[k].queued.slot = static_cast<std::uint32_t>(k);
    }
    impl.still_changed.clear();
    impl.still_whole = true;
    std::size_t given = 0;
    each_gap(count, kept, [&](const std::size_t first, const std::size_t many) {
        for (std::size_t k = first; k < first + many; ++k, ++given) work_out_still(k, given < fresh.size() ? fresh[given] : StillObject{});
    });
}

void ModelRenderer::move_still(const std::size_t index, const glm::vec4& place) {
    if (!impl_ || index >= impl_->still.size()) return;
    auto& impl = *impl_;
    auto& one = impl.still[index];
    one.queued.transform[3] = place;
    const auto* model = one.source ? one.source->impl_.get() : nullptr;
    if (!model || model->number != one.number) return; // none in, or made again: submit_still() works it out anew
    impl.still_data[index].transform[3] = place;
    impl.instance_spheres[index] = glm::vec4{glm::vec3{one.queued.transform * glm::vec4{model->bounds.center, 1.0f}}, impl.instance_spheres[index].w};
    if (!impl.still_whole) impl.still_changed.push_back(static_cast<std::uint32_t>(index));
}

void ModelRenderer::set_still(const std::size_t index, const StillObject& object) {
    if (!impl_ || index >= impl_->still.size()) return;
    work_out_still(index, object);
    impl_->still_changed.push_back(static_cast<std::uint32_t>(index));
}

// A still object's data, by its place in the list.
void ModelRenderer::work_out_still(const std::size_t index, const StillObject& object) {
    auto& impl = *impl_;
    auto& one = impl.still[index];
    one = {};
    one.source = object.model;
    const auto* model = object.model ? object.model->impl_.get() : nullptr;
    auto& queued = one.queued;
    queued.transform = object.transform;
    queued.static_flags = object.static_flags;
    queued.transfer = object.transfer;
    queued.forest = object.forest;
    queued.owner = static_cast<std::uint32_t>(index + 1);
    queued.slot = static_cast<std::uint32_t>(index);
    impl.still_rings[index] = 0;
    impl.still_data[index] = {};
    impl.instance_owners[index] = queued.owner;
    impl.instance_portals[index] = 0;
    if (!model) {
        impl.instance_spheres[index] = glm::vec4{0.0f};
        return;
    }
    one.number = model->number;
    queued.model = object.model->impl_.get();
    std::tie(impl.still_data[index], impl.instance_spheres[index]) = Impl::data_of(queued);
}

void ModelRenderer::submit_still(const std::size_t index, const bool shadow_only) {
    if (!impl_ || index >= impl_->still.size()) return;
    auto& impl = *impl_;
    auto& one = impl.still[index];
    if (!one.source || !one.source->impl_) return;
    const auto& model = one.source->impl_;
    impl.hold(model);
    if (one.number != model->number) {
        // Made again (a reload) since: its bounds may be others.
        const auto& had = one.queued;
        set_still(index, StillObject{.model = one.source, .transform = had.transform, .static_flags = had.static_flags,
                                     .transfer = had.transfer, .forest = had.forest});
    }
    auto& queued = one.queued;
    const auto& distances = model->level_distances;
    queued.level = distances.size() > 1 ? impl.level_at(distances, glm::vec3{impl.instance_spheres[index]}) : std::uint8_t{0};
    queued.shadow_only = shadow_only;
    impl.queue.push_back(&queued);
    impl.still_drawn.push_back(static_cast<std::uint32_t>(index));
}

void ModelRenderer::set_stochastic_alpha(const bool on, const std::uint32_t frame, const bool except_trains) noexcept {
    if (!impl_) return;
    impl_->stochastic_alpha = on;
    impl_->stochastic_except_trains = except_trains;
    impl_->stochastic_frame = frame;
}

void ModelRenderer::set_texture_lod_bias(const float bias) noexcept {
    if (impl_) impl_->texture_lod_bias = bias;
}

void ModelRenderer::set_thin_wires(const float half_width_per_metre) noexcept {
    if (!impl_) return;
    impl_->thin_wires = std::isfinite(half_width_per_metre) ? (std::max)(half_width_per_metre, 0.0f) : 0.0f;
}

void ModelRenderer::set_train(const bool train) noexcept {
    if (impl_) impl_->submit_train = train;
}

void ModelRenderer::set_room(const std::optional<ModelRoom>& room) noexcept {
    if (impl_) impl_->frame.lighting.room = room;
}

void ModelRenderer::set_moving(const bool moving) noexcept {
    if (impl_) impl_->submit_moving = moving;
}

std::uint64_t ModelRenderer::moving_signature(const bool with_cab) const noexcept {
    return impl_ ? (with_cab ? impl_->moving_signature : impl_->moving_signature_outside) : 0;
}

namespace {

// After its nodes' matrices, its bones' as at rest (RenderModel::Impl::rest_locals).
template <class Gpu> void append_bones_at_rest(std::vector<GpuLocal>& out, const Gpu& gpu) {
    out.insert(out.end(), gpu.rest_locals.begin() + static_cast<std::ptrdiff_t>(gpu.bones_from), gpu.rest_locals.end());
}

} // namespace

void ModelRenderer::submit(RenderModel& model, const ModelTransform& transform, const float frame) {
    if (!impl_ || !model.impl_) return;
    const auto& rig = model.impl_->rig;
    if (!rig || rig->animations.empty()) {
        submit(model, transform);
        return;
    }
    // World matrices of every node at this frame, through the hierarchy.
    const auto animated = assets::animate_nodes(*rig, 0, frame);
    std::vector<glm::mat4> local(animated.size());
    for (std::size_t index = 0; index < animated.size(); ++index) local[index] = shape_matrix(animated[index]);
    const auto first = static_cast<std::ptrdiff_t>(impl_->frame_locals.size());
    append_locals(impl_->frame_locals, local, rig->parents);
    append_bones_at_rest(impl_->frame_locals, *model.impl_);
    enqueue(model, transform);
    impl_->queue.back()->matrices = first;
    impl_->queue.back()->matrix_count = impl_->frame_locals.size() - static_cast<std::size_t>(first);
}

void ModelRenderer::submit(RenderModel& model, const ModelTransform& transform, const std::span<const NodeAdjustment> adjustments,
                           const std::span<const TextureOverride> textures, const ObjectPass object_pass) {
    if (!impl_ || !model.impl_) return;
    const auto before = impl_->queue.size();
    submit(model, transform, adjustments);
    if (impl_->queue.size() == before) return;
    auto& queued = *impl_->queue.back();
    queued.last_pass = object_pass == ObjectPass::last;
    if (textures.empty()) return;
    queued.overrides = static_cast<std::uint32_t>(impl_->frame_overrides.size());
    queued.override_count = static_cast<std::uint32_t>(textures.size());
    impl_->frame_overrides.insert(impl_->frame_overrides.end(), textures.begin(), textures.end());
}

std::shared_ptr<const GpuTexture> ModelRenderer::texture(const core::Vfs& vfs, const core::VirtualPath& path) {
    if (!impl_) return nullptr;
    {
        const std::lock_guard lock(impl_->shared_mutex);
        if (const auto it = impl_->texture_cache.find(path.key()); it != impl_->texture_cache.end()) {
            if (auto texture = it->second.lock()) return texture;
        }
    }
    const auto decoded = assets::load_texture_image(vfs, path);
    if (!decoded.ok()) return nullptr;
    auto texture = impl_->upload(path, *decoded.image);
    const std::lock_guard lock(impl_->shared_mutex);
    if (texture) impl_->texture_cache[path.key()] = texture;
    return texture;
}

std::shared_ptr<const GpuTexture> ModelRenderer::wrap_texture(const WGPUTextureView view) const {
    if (!view) return nullptr;
    wgpuTextureViewAddRef(view);
    auto texture = std::make_shared<GpuTexture>();
    texture->view = view; // released with it (~GpuTexture)
    texture->rgba8 = true;
    return texture;
}

void ModelRenderer::submit(RenderModel& model, const ModelTransform& transform,
                           const std::span<const NodeAdjustment> adjustments) {
    if (!impl_ || !model.impl_) return;
    // Unlit nodes (RTS node flag 0x40) apply whatever the pose.
    const auto unlit_first = impl_->frame_unlit.size();
    const auto hidden_first = impl_->frame_hidden.size();
    for (const auto& adjustment : adjustments) {
        if (adjustment.matrix < 0) continue;
        if (adjustment.unlit) impl_->frame_unlit.push_back(adjustment.matrix);
        if (adjustment.hidden) impl_->frame_hidden.push_back(adjustment.matrix);
    }
    const auto before = impl_->queue.size();
    submit_posed(model, transform, adjustments);
    if (impl_->queue.size() != before) {
        auto& queued = *impl_->queue.back();
        queued.unlit = static_cast<std::uint32_t>(unlit_first);
        queued.unlit_count = static_cast<std::uint32_t>(impl_->frame_unlit.size() - unlit_first);
        queued.hidden = static_cast<std::uint32_t>(hidden_first);
        queued.hidden_count = static_cast<std::uint32_t>(impl_->frame_hidden.size() - hidden_first);
    }
}

void ModelRenderer::submit_posed(RenderModel& model, const ModelTransform& transform,
                                 const std::span<const NodeAdjustment> adjustments) {
    const auto& rig = model.impl_->rig;
    if (!rig || adjustments.empty()) {
        submit(model, transform);
        return;
    }
    const auto count = rig->nodes.size();
    std::vector<glm::mat4> local(count);
    for (std::size_t index = 0; index < count; ++index) local[index] = shape_matrix(rig->nodes[index]);
    for (const auto& adjustment : adjustments) {
        if (adjustment.matrix < 0 || static_cast<std::size_t>(adjustment.matrix) >= count) continue;
        const auto m = static_cast<std::size_t>(adjustment.matrix);
        // A node posed at its own animation frame (pantographs, cab switches).
        if (adjustment.frame >= 0.0f && !rig->animations.empty()) {
            local[m] = shape_matrix(assets::animate_node(*rig, 0, m, adjustment.frame));
        }
        local[m] *= adjustment.local;
    }
    const auto first = static_cast<std::ptrdiff_t>(impl_->frame_locals.size());
    append_locals(impl_->frame_locals, local, rig->parents);
    append_bones_at_rest(impl_->frame_locals, *model.impl_);
    enqueue(model, transform);
    impl_->queue.back()->matrices = first;
    impl_->queue.back()->matrix_count = impl_->frame_locals.size() - static_cast<std::size_t>(first);
}

void ModelRenderer::submit(RenderModel& model) {
    submit(model, ModelTransform{1.0f});
}

void ModelRenderer::set_world_object(const std::uint32_t static_flags, const bool transfer) {
    auto* last = impl_ ? impl_->last_own() : nullptr;
    if (!last) return;
    last->static_flags = static_flags;
    last->transfer = transfer;
}

void ModelRenderer::set_forest(const bool forest) {
    if (auto* last = impl_ ? impl_->last_own() : nullptr) last->forest = forest;
}

void ModelRenderer::set_owner(const std::uint32_t owner) {
    if (auto* last = impl_ ? impl_->last_own() : nullptr) last->owner = owner;
}

void ModelRenderer::set_material(const glm::vec3& tint, const glm::vec3& emission) {
    auto* last = impl_ ? impl_->last_own() : nullptr;
    if (!last || impl_->frame_materials.size() >= mod_material_slots) return;
    if (tint == glm::vec3{1.0f} && emission == glm::vec3{0.0f}) return;
    const auto fits = [](const glm::vec3& v, const float most) {
        return glm::all(glm::greaterThanEqual(v, glm::vec3{0.0f})) && glm::all(glm::lessThanEqual(v, glm::vec3{most}));
    };
    if (!fits(tint, 16.0f) || !fits(emission, 64.0f)) return;
    impl_->frame_materials.emplace_back(tint, emission);
    last->material = static_cast<std::uint32_t>(impl_->frame_materials.size());
}

void ModelRenderer::set_portal(const std::int32_t code) {
    if (auto* last = impl_ ? impl_->last_own() : nullptr) last->portal = code;
}

// Builds the frame's primitive list for the active shading path, merges
// identical primitives of different instances into instanced draw calls,
// uploads the frame data at once and records the draws.
//
// Merging: within a pass (RTS: opaque, translucent; experimental: opaque,
// masked, blended), primitives that write depth without blending are grouped
// by primitive and state and drawn first, sorted by state and model to save
// state changes; the depth test makes their order irrelevant. The others
// (blended, or not writing depth) follow in their original order, and only
// consecutive identical ones are merged, so their result is unchanged.
void ModelRenderer::prepare() {
    if (!impl_ || impl_->prepared) return;
    OPENRTS_ZONE("models: prepare");
    impl_->prepared = true;
    impl_->uploaded = false;
    impl_->batches.clear();
    impl_->depth_batches.clear();
    impl_->depth_id_total = 0;
    if (!ready()) return;

    // Depth-only draws (SceneEffects): every depth-writing primitive that is
    // not blended, the cab's too, instanced by primitive, binding and alpha
    // test; shadow casters out of view apart, for the shadow passes only.
    // Built on a worker while the main draws are batched here: it only reads
    // the queue and takes each draw's own binding (binding_for may make new
    // ones, on this thread only), so a texture override does not reach a
    // cut-out's shadow.
    const bool build_depth_batches =
        (impl_->shading == ShadingPath::experimental && impl_->depth_passes) || impl_->pick_wanted || impl_->cover_wanted;
    const auto build_depth = [this] {
        OPENRTS_ZONE("models: depth draws");
        auto& scratch = impl_->depth_scratch;
        auto& batches = impl_->depth_batches;
        scratch.instance.clear();
        scratch.group.clear();
        scratch.table.reset(batches.capacity());
        for (const auto* each : impl_->queue) {
            const auto& queued = *each;
            for (const auto index : queued.model->draws_at(queued.level)) {
                const auto& draw = queued.model->draws[index];
                if (impl_->hides(queued, draw)) continue;
                if (!draw.alpha.depth_write) continue;
                // A blended primitive too, cut out where it is nearly opaque: a
                // body drawn blended (the ВЛ60ПК's) hid what was behind it from
                // the light shafts, the occlusion and the shadows (testers
                // 2026-11-25: the footbridge's shafts showed on its side);
                // glass stays out by its alpha.
                const bool alpha_test = draw.alpha.alpha_test || draw.alpha.blend;
                const auto binding = draw.binding;
                // By primitive, binding, alpha test and whether only the shadows take it.
                const auto fresh = static_cast<std::uint32_t>(batches.size());
                const auto group = scratch.table.find_or_add(
                    &draw, binding, (alpha_test ? 1u : 0u) | (queued.shadow_only ? 2u : 0u) | (queued.moving ? 4u : 0u) | (queued.train ? 8u : 0u), fresh);
                if (group == fresh) {
                    Impl::DepthBatch head;
                    head.draw = &draw;
                    head.model = queued.model;
                    head.binding = binding;
                    head.alpha_test = alpha_test;
                    head.shadow_only = queued.shadow_only;
                    head.moving = queued.moving;
                    head.train = queued.train;
                    batches.push_back(head);
                }
                ++batches[group].count;
                scratch.instance.push_back(queued.slot);
                scratch.group.push_back(group);
            }
        }
        // Each batch's instances together, in the order they came.
        std::uint32_t next = 0;
        scratch.cursor.resize(batches.size());
        for (std::size_t g = 0; g < batches.size(); ++g) {
            batches[g].first = next;
            scratch.cursor[g] = next;
            next += batches[g].count;
        }
        impl_->depth_instances.resize(next);
        for (std::size_t e = 0; e < scratch.instance.size(); ++e) {
            impl_->depth_instances[scratch.cursor[scratch.group[e]]++] = scratch.instance[e];
        }
        impl_->depth_id_total = next;
    };
    bool depth_on_worker = false;
    if (build_depth_batches) {
        if (impl_->pool) {
            impl_->pool->start({build_depth});
            depth_on_worker = true;
        } else {
            build_depth();
        }
    }

    core::SequentialZone part;
    part.open("models: primitives");
    const auto eye = impl_->frame.camera_position;
    const auto eye_projection = from_reference(impl_->frame.view_projection, eye);
    const bool rts_path = impl_->shading == ShadingPath::rts_compatible;
    // The short pipelines (Impl::plain_for): the new renderer's, without a
    // debug view (set_effects), the faces culled, not under the cut-outs'
    // study (its pipelines in place of the key's); the glass's not with
    // drops or snow on it (rain_on_glass).
    impl_->plain_frame = impl_->plain_ready && !rts_path && impl_->effects_binding
                         && impl_->effects_ordinary && impl_->face_culling && !impl_->study_ready;
    impl_->plain_glass = !impl_->frame.lighting.rain || impl_->frame.lighting.rain->amount <= 0.0f;
    impl_->widen_frame = impl_->thin_wires > 0.0f && (rts_path ? impl_->rts_wires_ready : impl_->wire_pipelines_ready);
    // The main pass split into its groups (GpuPassTimer, the benchmark's):
    // each phase's groups drawn by group (the scenery, its cut-outs, the
    // forests, the trains), then as before; without it, by their state.
    impl_->split_frame = gpu_pass_timer() && gpu_pass_timer()->splits_passes();
    // The lists the models keep (draw_list) are for one way of drawing:
    // another shading path, rain on the glass, ... and they are made again.
    const std::uint32_t mode = (rts_path ? 0u : 1u) | (impl_->batching ? 2u : 0u) | (impl_->plain_frame ? 4u : 0u)
                               | (impl_->plain_frame && impl_->plain_glass ? 8u : 0u) | (impl_->widen_frame ? 16u : 0u)
                               | (impl_->split_frame ? 32u : 0u);
    auto& groups = *impl_->draw_groups;
    if (mode != impl_->draw_mode) {
        impl_->draw_mode = mode;
        groups.clear();
        impl_->group_draws.clear();
    }
    groups.begin();
    impl_->last_plain = 0;
    auto& item_groups = impl_->frame_item_groups;
    auto& item_ids = impl_->frame_item_ids;
    item_groups.clear();
    item_ids.clear();
    auto& ordered = impl_->frame_ordered;
    for (auto& phase : ordered) phase.clear();
    // GL submits each range separately. Test its animated box against
    // the side planes before resolving textures or allocating slots.
    // As in placement(), subtract the eye before applying projection.
    const auto beside = [&](const Impl::QueuedModel& queued, const RenderModel::Impl::Draw& draw) {
        if (draw.local_half.x < 0.0f || !(queued.last_pass || queued.train || queued.model->draws.size() > 1)) return false;
        const auto node = draw.range.node;
        const auto* local = &draw.world;
        if (queued.matrices >= 0 && node >= 0 && static_cast<std::size_t>(node) < queued.matrix_count) {
            const auto at = static_cast<std::size_t>(queued.matrices) + static_cast<std::size_t>(node);
            if (at < impl_->frame_locals.size()) local = &impl_->frame_locals[at].matrix;
        }
        auto relative = queued.transform;
        relative[3] -= glm::vec4{eye, 0.0f};
        const auto clip = eye_projection * (relative * *local);
        const auto center = clip * glm::vec4{draw.local_center, 1.0f};
        const auto radius = glm::abs(clip[0]) * draw.local_half.x +
                            glm::abs(clip[1]) * draw.local_half.y +
                            glm::abs(clip[2]) * draw.local_half.z;
        const float far_w = center.w + radius.w + 0.02f;
        return std::abs(center.x) > far_w + radius.x || std::abs(center.y) > far_w + radius.y;
    };
    const auto push_ordered = [&](const std::uint32_t instance, const Impl::QueuedModel& queued, const RenderModel::Impl::Draw& draw,
                                  const PipelineKey pipeline, const std::uint8_t phase, const WGPUBindGroup binding, const std::uint32_t slot) {
        float distance2 = 0.0f;
        if (!rts_path && phase == Impl::blended_phase) {
            const auto center = glm::vec3{queued.transform * glm::vec4{draw.center, 1.0f}};
            const auto delta = center - eye;
            distance2 = glm::dot(delta, delta);
        }
        ordered[phase].push_back({&draw, queued.model, binding, pipeline, impl_->kind_of(queued, pipeline), instance, slot, distance2});
    };
    for (auto* each : impl_->queue) {
        auto& queued = *each;
        const auto instance = queued.slot;
        if (queued.shadow_only) continue;
        const auto& list = impl_->draw_list(queued);
        // Drawn as its model is: nothing of its own to look at.
        if (queued.override_count == 0 && queued.unlit_count == 0 && queued.hidden_count == 0 && !impl_->frame.cull_ranges
            && (!impl_->plain_frame || (queued.portal == 0 && queued.material == 0))) {
            impl_->last_plain += list.plain;
            const auto first = item_groups.size();
            const auto count = list.grouped.size();
            item_groups.resize(first + count);
            item_ids.resize(first + count);
            for (std::size_t g = 0; g < count; ++g) {
                groups.meet(list.grouped[g].group);
                item_groups[first + g] = list.grouped[g].group;
                item_ids[first + g] = {instance, list.grouped[g].slot};
            }
            for (const auto at : list.ordered) {
                const auto& entry = list.entries[at];
                push_ordered(instance, queued, *entry.draw, entry.pipeline, entry.phase, entry.draw->binding, entry.draw->slot);
            }
            continue;
        }
        for (const auto& entry : list.entries) {
            const auto& draw = *entry.draw;
            if (impl_->hides(queued, draw)) continue;
            if (impl_->frame.cull_ranges && beside(queued, draw)) continue;
            const auto binding = impl_->binding_for(queued, draw); // before slot_for: it makes an unlit range
            const auto slot = impl_->slot_for(queued, draw);
            auto key = entry.pipeline;
            key.plain = false;
            key.plain = impl_->plain_for(queued, draw, key);
            if (key.plain) ++impl_->last_plain;
            if (entry.group == detail::DrawGroups::none) {
                push_ordered(instance, queued, draw, key, entry.phase, binding, slot);
                continue;
            }
            const auto group = binding == draw.binding && key.plain == entry.pipeline.plain
                                   ? entry.group
                                   : impl_->group_for(*queued.model, draw, key, entry.phase, impl_->kind_of(queued, key), binding);
            groups.meet(group);
            item_groups.push_back(group);
            item_ids.push_back({instance, slot});
        }
    }
    // The experimental path's blended ones back to front.
    if (!rts_path) {
        std::stable_sort(ordered[Impl::blended_phase].begin(), ordered[Impl::blended_phase].end(),
                         [](const auto& a, const auto& b) { return a.distance2 > b.distance2; });
    }
    std::size_t primitives = item_groups.size();
    for (const auto& phase : ordered) primitives += phase.size();
    impl_->last_instances = impl_->queue.size();
    impl_->last_primitives = primitives;
    impl_->last_draw_calls = 0;

    part.open("models: batches");
    // The batches: runs of instance ids per (primitive, pipeline). Phase by
    // phase: the groups the frame met, in their order (DrawGroups), each
    // one's ids in the instances' order; then the phase's ordered ones, only
    // consecutive ones of one kind merged. With them the main pass's indirect
    // arguments, one per batch, in order; the depth slots' regions follow
    // (render_depth).
    const std::size_t first_translucent = rts_path ? std::size_t{4} : std::size_t{Impl::wires_phase}; // RTS's pass 2
    auto& batches = impl_->batches;
    auto& ids = impl_->frame_ids;
    auto& indirect = impl_->frame_indirect;
    ids.resize(primitives);
    indirect.clear();
    std::uint32_t next = 0;
    std::size_t phases_done = 0;
    const auto add_ordered = [&](const std::size_t phase) {
        const bool translucent = phase >= first_translucent;
        const bool last_pass = phase >= Impl::cab_phase;
        for (const auto& item : ordered[phase]) {
            auto* last = batches.empty() ? nullptr : &batches.back();
            const bool same = impl_->batching && last && last->draw == item.draw && last->binding == item.binding
                              && last->pipeline.index() == item.pipeline.index() && last->translucent == translucent
                              && last->last == last_pass && last->group == item.kind;
            if (same) {
                ++last->count;
                if (impl_->multi_draw_supported) ++indirect.back().instance_count;
            } else {
                const auto& geometry = *item.model->geometry;
                batches.push_back({item.draw, item.model, item.pipeline, next, 1, translucent, item.binding, last_pass, item.kind,
                                   geometry.buffers()});
                if (impl_->multi_draw_supported) {
                    indirect.push_back({item.draw->range.index_count, 1, item.draw->range.first_index + geometry.first_index(),
                                        geometry.base_vertex(), next});
                }
            }
            ids[next++] = {item.instance, item.slot};
        }
    };
    impl_->group_cursors.resize(groups.size());
    groups.walk([&](const std::uint32_t group, const detail::DrawGroupKey& key, const std::uint32_t count) {
        while (phases_done < key.phase) add_ordered(phases_done++);
        auto& draw = impl_->group_draws[group];
        draw.batch.first = next;
        draw.batch.count = count;
        batches.push_back(draw.batch);
        if (impl_->multi_draw_supported) {
            draw.indirect.instance_count = count;
            draw.indirect.first_instance = next;
            indirect.push_back(draw.indirect);
        }
        impl_->group_cursors[group] = next;
        next += count;
    });
    while (phases_done < Impl::main_phases) add_ordered(phases_done++);
    for (std::size_t k = 0; k < item_groups.size(); ++k) ids[impl_->group_cursors[item_groups[k]]++] = item_ids[k];
    impl_->last_draw_calls = batches.size();

    // Depth-only draws for SceneEffects (the experimental path): every
    // depth-writing primitive that is not blended, the cab's too, instanced
    // by primitive, binding and alpha test; shadow casters out of view
    // (submit_shadow_caster) apart, for the shadow passes only.
    part.open("models: waiting for the depth draws");
    impl_->depth_id_base = ids.size();
    if (depth_on_worker) impl_->pool->wait();
    part.open("models: instances");
    if (!build_depth_batches) {
        // No depth draws, so nothing a map kept from them would show: a value
        // of this frame's own, so the first frame with them draws the maps.
        impl_->moving_signature = impl_->moving_signature_outside = impl_->frame_stamp;
    } else {
        // The moving instances' signature (moving_signature): the model, its
        // level, a caster out of view or not, its place and its nodes' poses,
        // rounded so a body's settling by a hair does not count.
        std::uint64_t h = 1469598103934665603ull;
        const auto mix = [&h](const std::uint64_t v) {
            h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        };
        const auto mix_matrix = [&mix](const glm::mat4& m) {
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 4; ++r) {
                    const float q = c == 3 ? 1000.0f : 10000.0f; // the translation to a millimetre
                    mix(static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(static_cast<double>(m[c][r]) * q))));
                }
            }
        };
        // The cab (RTS pass 3, its needles and displays alive every frame)
        // in the full signature only.
        for (const auto* each : impl_->queue) {
            const auto& queued = *each;
            if (!queued.moving || queued.last_pass) continue;
            mix(reinterpret_cast<std::uintptr_t>(queued.model));
            mix((static_cast<std::uint64_t>(queued.level) << 1) | (queued.shadow_only ? 1u : 0u));
            mix_matrix(queued.transform);
            if (queued.pose != 0) {
                mix(queued.pose);
            } else if (queued.matrices >= 0) {
                for (std::size_t m = 0; m < queued.matrix_count && static_cast<std::size_t>(queued.matrices) + m < impl_->frame_locals.size(); ++m)
                    mix_matrix(impl_->frame_locals[static_cast<std::size_t>(queued.matrices) + m].matrix);
            }
            for (std::uint32_t k = 0; k < queued.hidden_count && queued.hidden + k < impl_->frame_hidden.size(); ++k)
                mix(static_cast<std::uint64_t>(impl_->frame_hidden[queued.hidden + k]));
        }
        // The cab's own, after the rest.
        const auto without_cab = h;
        for (const auto* each : impl_->queue) {
            const auto& queued = *each;
            if (!queued.moving || !queued.last_pass) continue;
            mix(reinterpret_cast<std::uintptr_t>(queued.model));
            mix_matrix(queued.transform);
            if (queued.pose != 0) {
                mix(queued.pose);
            } else if (queued.matrices >= 0) {
                for (std::size_t m = 0; m < queued.matrix_count && static_cast<std::size_t>(queued.matrices) + m < impl_->frame_locals.size(); ++m)
                    mix_matrix(impl_->frame_locals[static_cast<std::size_t>(queued.matrices) + m].matrix);
            }
            for (std::uint32_t k = 0; k < queued.hidden_count && queued.hidden + k < impl_->frame_hidden.size(); ++k)
                mix(static_cast<std::uint64_t>(impl_->frame_hidden[queued.hidden + k]));
        }
        impl_->moving_signature = h;
        impl_->moving_signature_outside = without_cab;
    }

    // The frame's own instances; the still objects' are worked out already
    // (set_still), but for their rings of further lights, which go by the eye.
    const auto still = impl_->still.size();
    const auto count = impl_->own_count;
    auto& instances = impl_->frame_instances;
    instances.resize(count);
    impl_->instance_spheres.resize(still + count);
    impl_->instance_owners.resize(still + count);
    impl_->instance_portals.resize(still + count);
    const auto& rings = impl_->frame.lighting.light_rings;
    if (!rings.lights[0].empty()) {
        for (const auto k : impl_->still_drawn) {
            // By its bounding sphere (RTS 0x4B042C).
            const auto& sphere = impl_->instance_spheres[k];
            const auto ring = static_cast<std::uint8_t>(rings.ring_for(glm::vec3{sphere}, sphere.w));
            if (ring == impl_->still_rings[k]) continue;
            impl_->still_rings[k] = ring;
            impl_->still_data[k].ring = ring;
            impl_->still_changed.push_back(k);
            impl_->still_ringed = true;
        }
    } else if (impl_->still_ringed) {
        // No lights: every one in the first ring (LightRings::ring_for).
        for (std::size_t k = 0; k < still; ++k) impl_->still_rings[k] = 0, impl_->still_data[k].ring = 0;
        impl_->still_ringed = false;
        impl_->still_whole = true;
    }
    const auto fill = [&](const std::size_t from, const std::size_t to) {
        for (std::size_t k = from; k < to; ++k) {
            const auto& submitted = impl_->own[k];
            auto [data, sphere] = Impl::data_of(submitted);
            data.ring = static_cast<std::int32_t>(rings.ring_for(glm::vec3{sphere}, sphere.w));
            instances[k] = data;
            impl_->instance_spheres[still + k] = sphere;
            impl_->instance_owners[still + k] = submitted.owner;
            impl_->instance_portals[still + k] = submitted.portal;
        }
    };
    constexpr std::size_t chunk = 1024;
    if (impl_->pool && count > chunk) {
        std::vector<std::function<void()>> tasks;
        for (std::size_t from = 0; from < count; from += chunk) tasks.emplace_back([&fill, from, count] { fill(from, (std::min)(from + chunk, count)); });
        impl_->pool->start(std::move(tasks));
        impl_->pool->wait();
    } else {
        fill(0, count);
    }
    part.open("models: uploads");
    impl_->depth_indirect_base = indirect.size();
    const auto had = impl_->instance_buffer ? impl_->instance_capacity : 0;
    impl_->ensure_capacity(still + instances.size(), (std::max)(ids.size() + Impl::depth_slots * impl_->depth_id_total, std::size_t{1}),
                           (std::max)(impl_->frame_locals.size(), std::size_t{1}),
                           indirect.size() + Impl::depth_slots * 2 * impl_->depth_batches.size());
    if (impl_->instance_capacity != had) impl_->still_whole = true; // another buffer
    if (!impl_->frame_binding) return;
    impl_->uploaded = true;

    auto lighting = frame_uniform(impl_->frame.lighting, impl_->frame.view_projection, impl_->frame.camera_position);
    lighting.temporal[0] = !impl_->stochastic_alpha ? 0.0f : impl_->stochastic_except_trains ? 2.0f : 1.0f;
    lighting.temporal[1] = static_cast<float>(impl_->stochastic_frame % 1024u);
    // The benchmark's "without texturing" adds its bias (benchmark_overrides.hpp).
    lighting.temporal[2] = std::clamp(impl_->texture_lod_bias + benchmark_texture_bias(), -16.0f, 15.0f);
    // Thin wires (set_thin_wires): w the half width per metre of depth.
    lighting.temporal[3] = impl_->thin_wires;
    for (std::size_t k = 0; k < impl_->frame_materials.size() && k < mod_material_slots; ++k) {
        const auto& [tint, emission] = impl_->frame_materials[k];
        lighting.mod_materials[k][0] = glm::packHalf2x16(glm::vec2{tint.r, tint.g});
        lighting.mod_materials[k][1] = glm::packHalf2x16(glm::vec2{tint.b, emission.r});
        lighting.mod_materials[k][2] = glm::packHalf2x16(glm::vec2{emission.g, emission.b});
        lighting.mod_materials[k][3] = 0;
    }
    const auto queue = wgpuDeviceGetQueue(impl_->device);
    wgpuQueueWriteBuffer(queue, impl_->frame_buffer, 0, &lighting, sizeof(lighting));
    const auto write_still = [&](const std::size_t from, const std::size_t to) {
        wgpuQueueWriteBuffer(queue, impl_->instance_buffer, from * sizeof(GpuInstance), impl_->still_data.data() + from, (to - from) * sizeof(GpuInstance));
    };
    auto& changed = impl_->still_changed;
    if (impl_->still_whole) {
        if (still > 0) write_still(0, still);
    } else if (!changed.empty()) {
        // Near ones together: a write costs as much as some hundred objects.
        std::sort(changed.begin(), changed.end());
        constexpr std::uint32_t near_one = 128;
        std::size_t first = 0;
        for (std::size_t k = 1; k <= changed.size(); ++k) {
            if (k < changed.size() && changed[k] - changed[k - 1] <= near_one) continue;
            write_still(changed[first], std::size_t{changed[k - 1]} + 1);
            first = k;
        }
    }
    impl_->still_whole = false;
    changed.clear();
    if (!instances.empty())
        wgpuQueueWriteBuffer(queue, impl_->instance_buffer, still * sizeof(GpuInstance), instances.data(), instances.size() * sizeof(GpuInstance));
    if (!ids.empty()) wgpuQueueWriteBuffer(queue, impl_->id_buffer, 0, ids.data(), ids.size() * sizeof(IdEntry));
    if (!indirect.empty() && impl_->indirect_buffer)
        wgpuQueueWriteBuffer(queue, impl_->indirect_buffer, 0, indirect.data(), indirect.size() * sizeof(IndirectDraw));
    if (!impl_->frame_locals.empty()) {
        wgpuQueueWriteBuffer(queue, impl_->local_buffer, 0, impl_->frame_locals.data(),
                             impl_->frame_locals.size() * sizeof(GpuLocal));
    }
    if (queue) wgpuQueueRelease(queue);
    part.close(nullptr);
    if (!impl_->frame.second_view) build_ray_scene();
}

// The ray scene (ray_scene.hpp): every queued instance's opaque primitives
// (not blended, not cut out: the maps keep those), their BLAS made as they
// first come (some hundreds a frame at most), the TLAS built every frame
// (bound in the effects' group, it must be).
// Whether the ray scene takes a primitive, by its material and mask (its
// geometry aside): the untraced cascades (DepthCasters::untraced) draw the
// others.
bool ModelRenderer::in_rays(const RenderModel::Impl& model, const std::size_t index) {
    using Kind = formats::ShadowCaster::Kind;
    const auto& draw = model.draws[index];
    // A mask without its own (the masks' array or the UVs' buffer full)
    // nearly all opaque counts as solid (a body with a mask for its rails
    // and ladders, a wheel's disc: their shadows were rings, testers
    // 2026-11-27); the rest stays out.
    const bool casts = draw.ray_kind == Kind::solid || draw.ray_mask >= 0 || (draw.ray_kind == Kind::mask && draw.opaque_share >= 0.9f);
    // A transmission (glass) only with its own layer; drawn without
    // depth too.
    if (draw.ray_kind == Kind::transmission) return draw.ray_mask >= 0 && draw.range.index_count >= 3;
    return draw.alpha.depth_write && casts && draw.range.index_count >= 3;
}

void ModelRenderer::build_ray_scene() {
#ifdef OPENRTS_HAS_RAY_QUERY
    if (!impl_ || !ray_queries() || !impl_->device) return;
    OPENRTS_ZONE("models: ray scene");
    auto& scene = detail::RayScene::get();
    // Each build entry's geometries, kept until the build.
    std::vector<std::vector<WGPUBlasTriangleGeometry>> pending;
    std::vector<WGPUBlasBuildEntry> builds;
    constexpr std::size_t most_new = 384; // new primitives' BLAS a frame
    std::size_t made = 0;
    pending.reserve(64);
    builds.reserve(64);
    // Whether the ray scene takes a primitive (opaque: the rays read no texture).
    const auto traced = [](const RenderModel::Impl& model, const std::size_t index, const GpuGeometry& geometry) {
        return in_rays(model, index) && geometry.vertex_count > 0;
    };
    // The draws' materials as the rays read them (effects/ray_hit), one each
    // in a row: its first, or none. Unlit as the main pass has it
    // (model/experimental.wgsl: shaders 1, 3, 6, light materials -8 and -16,
    // a night texture's model): no light given back, its texture's colour
    // its own light. The per-instance unlit nodes (NodeAdjustment) not.
    const auto materials_of = [&](RenderModel::Impl& model) -> std::uint32_t {
        if (model.hit_material_first == -1) {
            std::vector<std::uint32_t> words;
            words.reserve(model.draws.size() * 4);
            for (const auto& draw : model.draws) {
                const bool unlit = unlit_by_itself(draw.material) || draw.night_unlit;
                const glm::vec3 albedo = unlit ? glm::vec3{0.0f} : glm::min(draw.hit_colour, glm::vec3{0.95f});
                const glm::vec3 emission = (unlit ? draw.hit_colour : glm::vec3{0.0f}) + draw.hit_glow;
                auto packed = detail::pack_hit_material(albedo, emission);
                packed[3] = draw.hit_known ? 1u : 0u;
                words.insert(words.end(), packed.begin(), packed.end());
            }
            const auto first = scene.add_materials(impl_->device, words.data(), model.draws.size());
            model.hit_material_first = first ? static_cast<std::int64_t>(*first) : -2;
        }
        return model.hit_material_first >= 0 ? static_cast<std::uint32_t>(model.hit_material_first) : detail::RayScene::none;
    };
    // A draw's triangles' normals in its BLAS's space: the level BLAS's (its
    // rest pose: the normals turned by draw.world's inverse transpose) or
    // its own BLAS's (the mesh's); their first, or none.
    const auto normals_of = [&](RenderModel::Impl& model, const std::size_t index, const bool level) -> std::uint32_t {
        auto& firsts = level ? model.hit_normals_level : model.hit_normals_own;
        if (firsts.size() != model.draws.size()) firsts.assign(model.draws.size(), -1);
        if (firsts[index] == -1) {
            const auto& draw = model.draws[index];
            std::optional<std::uint32_t> first;
            if (!draw.ray_normals.empty()) {
                if (level) {
                    const glm::mat3 turn = glm::transpose(glm::inverse(glm::mat3{draw.world}));
                    std::vector<std::uint32_t> turned(draw.ray_normals.size());
                    for (std::size_t t = 0; t < turned.size(); ++t)
                        turned[t] = detail::pack_hit_normal(turn * detail::unpack_hit_normal(draw.ray_normals[t]));
                    first = scene.add_normals(impl_->device, turned.data(), turned.size());
                } else {
                    first = scene.add_normals(impl_->device, draw.ray_normals.data(), draw.ray_normals.size());
                }
            }
            firsts[index] = first ? static_cast<std::int64_t>(*first) : -2;
        }
        return firsts[index] >= 0 ? static_cast<std::uint32_t>(firsts[index]) : detail::RayScene::none;
    };
    // A geometry's entry in the cut-outs' table: (its UVs' first, its mask
    // layer), or opaque (a solid one, or the buffer full); then the surface
    // a ray meets (its normals, its material).
    const auto entry_of = [&](RenderModel::Impl& model, const std::size_t index, std::uint32_t& flags,
                              const bool level) -> std::array<std::uint32_t, detail::RayScene::entry_words> {
        auto& draw = model.draws[index];
        const auto material = materials_of(model);
        const std::uint32_t hit_material = material == detail::RayScene::none ? material : material + static_cast<std::uint32_t>(index);
        const auto normals = normals_of(model, index, level);
        flags = WGPUAccelerationStructureGeometryFlag_Opaque;
        const std::array<std::uint32_t, detail::RayScene::entry_words> opaque{
            0u, detail::RayScene::opaque_layer, 0u, 0u, normals, hit_material, 0u, 0u};
        if (draw.ray_mask < 0 || draw.ray_uvs.empty()) return opaque;
        if (model.ray_uv_first.size() != model.draws.size()) model.ray_uv_first.assign(model.draws.size(), -1);
        if (model.ray_uv_first[index] == -1) {
            const auto first = scene.add_uvs(impl_->device, draw.ray_uvs.data(), draw.ray_uvs.size() / 2);
            model.ray_uv_first[index] = first ? static_cast<std::int64_t>(*first) : -2;
        }
        if (model.ray_uv_first[index] < 0) return opaque;
        flags = 0; // not opaque: its candidates go to the shader
        const std::uint32_t kind = draw.ray_kind == formats::ShadowCaster::Kind::transmission ? 1u : 0u;
        return {static_cast<std::uint32_t>(model.ray_uv_first[index]),
                static_cast<std::uint32_t>(draw.ray_mask) | (static_cast<std::uint32_t>(draw.ray_cutoff) << 16) | (kind << 24),
                draw.ray_tint,
                0u,
                normals,
                hit_material,
                0u,
                0u};
    };
    // A cut-out's opacity micromap (its mask's; none for an opaque geometry,
    // a transmission, or without the device's).
    const bool micromaps = scene.opacity_micromaps(impl_->device);
    // `pending`: its bake still on the worker (the BLAS waits for it).
    const auto micromap_of = [&](RenderModel::Impl& model, const std::size_t index, const std::uint32_t flags,
                                 bool& pending) -> WGPUOpacityMicromap {
        if (!micromaps || flags != 0) return nullptr;
        if (model.ray_omm.size() != model.draws.size()) {
            model.ray_omm.assign(model.draws.size(), nullptr);
            model.ray_omm_tried.assign(model.draws.size(), 0);
            model.ray_omm_job.assign(model.draws.size(), nullptr);
        }
        if (model.ray_omm_tried[index] == 2) return model.ray_omm[index];
        if (model.ray_omm_tried[index] == 0) {
            model.ray_omm_tried[index] = 2;
            const auto& draw = model.draws[index];
            if (draw.ray_kind != formats::ShadowCaster::Kind::mask || draw.ray_mask < 0 || draw.ray_uvs.size() < 6) return nullptr;
            auto pixels = scene.mask_pixels(static_cast<std::uint32_t>(draw.ray_mask));
            if (pixels.empty()) return nullptr;
            constexpr std::uint32_t level = 4;
            model.ray_omm_job[index] = bake_opacity_micromaps_async(draw.ray_uvs, std::move(pixels), detail::RayScene::mask_size, level);
            model.ray_omm_tried[index] = 1;
        }
        // On the worker.
        const auto job = model.ray_omm_job[index];
        if (!job || !job->done.load(std::memory_order_acquire)) {
            pending = pending || job != nullptr;
            return nullptr;
        }
        model.ray_omm_tried[index] = 2;
        model.ray_omm_job[index] = nullptr;
        const auto& baked = job->result;
        const WGPUOpacityMicromapDescriptor descriptor{
            .subdivisionLevel = baked.level,
            .micromapCount = baked.count,
            .data = baked.data.data(),
            .dataSize = baked.data.size(),
            .indices = baked.indices.data(),
            .indexCount = baked.indices.size(),
        };
        const GpuErrorCheck check;
        model.ray_omm[index] = wgpuDeviceCreateOpacityMicromap(impl_->device, &descriptor);
        if (model.ray_omm[index] && !check.failed()) mark_capability_verified(Capability::opacity_micromaps, "a micromap made");
        return model.ray_omm[index];
    };
    const auto queue_handle = wgpuDeviceGetQueue(impl_->device);
    if (ray_scene_wanted()) {
        for (const auto* each : impl_->queue) {
            const auto& queued = *each;
            auto& model = *queued.model;
            if (!model.geometry) continue;
            const auto& geometry = *model.geometry;
            if (model.blas.size() != model.draws.size()) {
                model.blas.assign(model.draws.size(), nullptr);
                model.blas_state.assign(model.draws.size(), 0);
            }
            // Still (rest pose, nothing hidden): the level's BLAS, one instance.
            // The nearest distance level always: a shadow does not change
            // with the camera's distance (a far level's walls, cut-outs, let
            // the light through; testers 2026-11-27).
            if (queued.matrices < 0 && queued.hidden_count == 0) {
                const std::size_t level = 0;
                if (model.level_blas.size() <= level) {
                    model.level_blas.resize(level + 1, nullptr);
                    model.level_state.resize(level + 1, 0);
                    model.level_transforms.resize(level + 1, nullptr);
                }
                if (model.level_state[level] == 0) {
                    model.level_state[level] = 2;
                    std::vector<WGPUBlasTriangleGeometrySize> sizes;
                    std::vector<WGPUBlasTriangleGeometry> geometries;
                    std::vector<float> transforms;
                    std::vector<std::uint32_t> entries;
                    std::vector<WGPUOpacityMicromap> omms;
                    bool omm_pending = false;
                    for (const auto index : model.draws_at(level)) {
                        const auto& draw = model.draws[index];
                        if (!traced(model, index, geometry)) continue;
                        std::uint32_t flags = 0;
                        const auto entry = entry_of(model, index, flags, true);
                        entries.insert(entries.end(), entry.begin(), entry.end());
                        omms.push_back(micromap_of(model, index, flags, omm_pending));
                        const WGPUBlasTriangleGeometrySize size{
                            .vertexFormat = WGPUVertexFormat_Float32x3,
                            .vertexCount = static_cast<std::uint32_t>(geometry.vertex_count),
                            .indexFormat = WGPUIndexFormat_Uint32,
                            .indexCount = draw.range.index_count,
                            .flags = flags,
                        };
                        sizes.push_back(size);
                        geometries.push_back({
                            .size = size,
                            .vertexBuffer = geometry.vertices,
                            .firstVertex = static_cast<std::uint32_t>(geometry.range.vertex_base),
                            .vertexStride = sizeof(GpuVertex),
                            .indexBuffer = geometry.indices,
                            .firstIndex = geometry.first_index() + draw.range.first_index,
                            .transformBufferOffset = transforms.size() * sizeof(float),
                        });
                        for (int row = 0; row < 3; ++row) {
                            for (int column = 0; column < 4; ++column) transforms.push_back(draw.world[column][row]);
                        }
                    }
                    if (omm_pending) {
                        // Its micromaps not baked yet: tried again next frame.
                        model.level_state[level] = 0;
                        geometries.clear();
                    }
                    if (!geometries.empty()) {
                        const WGPUBufferDescriptor transform_descriptor{
                            .label = {.data = "model ray transforms", .length = WGPU_STRLEN},
                            .usage = WGPUBufferUsage_BlasInput | WGPUBufferUsage_CopyDst,
                            .size = transforms.size() * sizeof(float),
                        };
                        const auto buffer = wgpuDeviceCreateBuffer(impl_->device, &transform_descriptor);
                        const WGPUBlasDescriptor descriptor{
                            .label = {.data = "model", .length = WGPU_STRLEN},
                            .flags = WGPUAccelerationStructureFlag_PreferFastTrace | WGPUAccelerationStructureFlag_UseTransform,
                            .updateMode = WGPUAccelerationStructureUpdateMode_Build,
                            .geometryCount = sizes.size(),
                            .geometries = sizes.data(),
                        };
                        const bool with_omm = std::any_of(omms.begin(), omms.end(), [](const auto o) { return o != nullptr; });
                        if (with_omm) wgpuDeviceSetNextBlasOpacityMicromaps(impl_->device, omms.size(), omms.data());
                        const auto blas = buffer ? wgpuDeviceCreateBlas(impl_->device, &descriptor) : nullptr;
                        if (with_omm) wgpuDeviceSetNextBlasOpacityMicromaps(impl_->device, 0, nullptr);
                        if (blas) {
                            wgpuQueueWriteBuffer(queue_handle, buffer, 0, transforms.data(), transforms.size() * sizeof(float));
                            for (auto& g : geometries) g.transformBuffer = buffer;
                            model.level_blas[level] = blas;
                            model.level_transforms[level] = buffer;
                            model.level_state[level] = 1;
                            const auto first = scene.add_entries(impl_->device, entries.data(), entries.size() / detail::RayScene::entry_words);
                            model.level_custom = first ? *first : 0u;
                            model.level_entries = first ? static_cast<std::uint32_t>(entries.size() / detail::RayScene::entry_words) : 0u;
                            if (!first) {
                                // The table full: every geometry taken as opaque is
                                // not possible after the build's flags; it reads entry 0.
                                model.level_custom = 0u;
                            }
                            pending.push_back(std::move(geometries));
                            builds.push_back({.blas = blas, .geometryCount = pending.back().size(), .geometries = nullptr});
                        } else if (buffer) {
                            wgpuBufferRelease(buffer);
                        }
                    }
                }
                if (model.level_state[level] == 1) scene.add(model.level_blas[level], queued.transform, model.level_custom, queued.owner);
                continue;
            }
            // Moving parts or hidden ones: each primitive its own instance.
            for (const auto index : model.draws_at(0)) {
                const auto& draw = model.draws[index];
                if (impl_->hides(queued, draw)) continue;
                auto& state = model.blas_state[index];
                if (state == 0) {
                    if (!traced(model, index, geometry)) {
                        state = 2;
                        continue;
                    }
                    if (made >= most_new) continue;
                    std::uint32_t flags = 0;
                    const auto entry = entry_of(model, index, flags, false);
                    // Its micromap not baked yet: tried again next frame.
                    bool omm_pending = false;
                    const auto omm = micromap_of(model, index, flags, omm_pending);
                    if (omm_pending) continue;
                    ++made;
                    if (model.blas_custom.size() != model.draws.size()) model.blas_custom.assign(model.draws.size(), 0u);
                    // An entry of its own, opaque too (its surface for the
                    // rays); none left: entry 0's (opaque, nothing known).
                    const auto first = scene.add_entries(impl_->device, entry.data(), 1);
                    if (first) model.blas_custom[index] = *first;
                    else flags = WGPUAccelerationStructureGeometryFlag_Opaque;
                    const WGPUBlasTriangleGeometrySize size{
                        .vertexFormat = WGPUVertexFormat_Float32x3,
                        .vertexCount = static_cast<std::uint32_t>(geometry.vertex_count),
                        .indexFormat = WGPUIndexFormat_Uint32,
                        .indexCount = draw.range.index_count,
                        .flags = flags,
                    };
                    const WGPUBlasDescriptor descriptor{
                        .label = {.data = "model primitive", .length = WGPU_STRLEN},
                        .flags = WGPUAccelerationStructureFlag_PreferFastTrace,
                        .updateMode = WGPUAccelerationStructureUpdateMode_Build,
                        .geometryCount = 1,
                        .geometries = &size,
                    };
                    if (omm && flags == 0) wgpuDeviceSetNextBlasOpacityMicromaps(impl_->device, 1, &omm);
                    const auto blas = wgpuDeviceCreateBlas(impl_->device, &descriptor);
                    if (omm && flags == 0) wgpuDeviceSetNextBlasOpacityMicromaps(impl_->device, 0, nullptr);
                    if (!blas) {
                        state = 2;
                        continue;
                    }
                    model.blas[index] = blas;
                    state = 1;
                    pending.push_back({WGPUBlasTriangleGeometry{
                        .size = size,
                        .vertexBuffer = geometry.vertices,
                        .firstVertex = static_cast<std::uint32_t>(geometry.range.vertex_base),
                        .vertexStride = sizeof(GpuVertex),
                        .indexBuffer = geometry.indices,
                        .firstIndex = geometry.first_index() + draw.range.first_index,
                    }});
                    builds.push_back({.blas = blas, .geometryCount = 1, .geometries = nullptr});
                }
                if (state != 1) continue;
                // The world from the primitive's own: as placement() in model/interface.
                glm::mat4 local = draw.world;
                const auto matrix = draw.range.node;
                if (queued.matrices >= 0 && matrix >= 0 && static_cast<std::size_t>(matrix) < queued.matrix_count) {
                    const auto at = static_cast<std::size_t>(queued.matrices) + static_cast<std::size_t>(matrix);
                    if (at < impl_->frame_locals.size()) local = impl_->frame_locals[at].matrix;
                }
                // What bones hold is in the scene as it was made, at rest: for
                // a mirror near enough; its shadows are the maps'.
                scene.add(model.blas[index], queued.transform * local,
                          index < model.blas_custom.size() ? model.blas_custom[index] : 0u, queued.owner,
                          draw.bones_from >= 0 ? detail::RayScene::not_by_shadows : detail::RayScene::seen_by_all);
            }
        }
    }
    if (queue_handle) wgpuQueueRelease(queue_handle);
    for (std::size_t i = 0; i < builds.size(); ++i) builds[i].geometries = pending[i].data();
    scene.build(impl_->device, builds.data(), builds.size());
#endif
}

// The cab drawn last over a world already shaded, with nothing of its own in
// the depth before it, shaded the world behind it and its own hidden layers
// in full: on a Radeon RX 580 the cab's main pass took five times the
// outside's (players, 2026-12-24; the cab's lighting alone made up the
// difference, docs/benchmark.md). Its depth first, before the sky and the
// ground, leaves them to the depth test.
void ModelRenderer::render_cab_depth(const WGPURenderPassEncoder pass) {
    if (!impl_) return;
    impl_->cab_depth_pass = nullptr;
    if (!pass || !cab_depth_first() || !ready() || impl_->shading != ShadingPath::experimental || !impl_->cab_depth_ready) return;
    prepare();
    if (!impl_->uploaded || impl_->batches.empty()) return;
    const auto& batches = impl_->batches;
    // The cab's batches are the last ones (its phase): none, nothing to do.
    if (std::none_of(batches.begin(), batches.end(), [](const auto& b) { return cab_depth_takes(b); })) return;
    const auto effects = impl_->effects_group();
    if (!effects) return;
    OPENRTS_ZONE("models: cab depth first");
    // In the main pass's split the cab's: its depth and its shading together.
    if (auto* timer = gpu_pass_timer(); timer && timer->splits_passes()) timer->mark(pass, GpuGroup::cab);
    wgpuRenderPassEncoderSetBindGroup(pass, 1, impl_->frame_binding, 0, nullptr);
    wgpuRenderPassEncoderSetBindGroup(pass, 2, effects, 0, nullptr);
    const bool multi = impl_->use_multi_draw();
    const std::size_t culled = impl_->face_culling ? 0 : 1;
    // Runs of the same pipeline, buffers and binding, one multi-draw each
    // (the shape's order kept: the depth test makes it irrelevant here).
    WGPURenderPipeline set = nullptr;
    const void* buffers = nullptr;
    WGPUBindGroup group = nullptr;
    std::size_t first = 0, count = 0;
    const auto run = [&] {
        if (count == 0) return;
        if (multi && count > 1) {
            wgpuRenderPassEncoderMultiDrawIndexedIndirect(pass, impl_->indirect_buffer, first * sizeof(IndirectDraw), static_cast<std::uint32_t>(count));
        } else {
            for (std::size_t k = first; k < first + count; ++k) {
                const auto& b = batches[k];
                const auto& geometry = *b.model->geometry;
                wgpuRenderPassEncoderDrawIndexed(pass, b.draw->range.index_count, b.count, b.draw->range.first_index + geometry.first_index(),
                                                 geometry.base_vertex(), b.first);
            }
        }
        count = 0;
    };
    for (std::size_t j = 0; j < batches.size(); ++j) {
        const auto& b = batches[j];
        if (!cab_depth_takes(b)) {
            run();
            continue;
        }
        const bool with_tangents = b.model->geometry->tangents && !b.pipeline.plain;
        const std::size_t t = with_tangents ? 1 : 0;
        // The cut-outs' with their alpha test (as their shading's), the
        // opaque ones' whole.
        const auto pipeline = b.pipeline.alpha_test ? impl_->depth_first_prepass[culled][t] : impl_->cab_depth_opaque[culled][t];
        if (pipeline != set) {
            run();
            set = pipeline;
            wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        }
        if (buffers != b.model->geometry->buffers()) {
            run();
            const auto& geometry = *b.model->geometry;
            buffers = geometry.buffers();
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, geometry.vertices, 0, WGPU_WHOLE_SIZE);
            if (geometry.tangents) wgpuRenderPassEncoderSetVertexBuffer(pass, 1, geometry.tangents, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderSetIndexBuffer(pass, geometry.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        }
        if (group != b.binding) {
            run();
            group = b.binding;
            wgpuRenderPassEncoderSetBindGroup(pass, 0, b.binding, 0, nullptr);
        }
        if (count == 0) first = j;
        ++count;
    }
    run();
    impl_->cab_depth_pass = pass;
}

void ModelRenderer::render(const WGPURenderPassEncoder pass, const std::function<void()>& before_translucent,
                           const std::function<void()>& before_last, const std::function<void()>& after_solids) {
    // The helpers' calls happen exactly once each and in order, whatever returns early.
    bool called_solids = !after_solids;
    bool called = false;
    bool called_last = false;
    const auto call_solids = [&] {
        if (!called_solids) after_solids();
        called_solids = true;
    };
    const auto call = [&] {
        call_solids();
        if (!called && before_translucent) before_translucent();
        called = true;
    };
    const auto call_last = [&] {
        call();
        if (!called_last && before_last) before_last();
        called_last = true;
    };
    struct CallAtExit {
        const decltype(call_last)& f;
        ~CallAtExit() { f(); }
    } at_exit{call_last};
    // The cab's depth drawn first in this pass (render_cab_depth): taken
    // here, whatever returns early, so no later pass sees it.
    const bool cab_depth_drawn = pass && impl_ && std::exchange(impl_->cab_depth_pass, nullptr) == pass;
    if (!ready()) return;
    prepare();
    OPENRTS_ZONE("models: main pass");
    if (!impl_->uploaded || impl_->batches.empty()) return;

    const bool experimental = impl_->shading == ShadingPath::experimental;
    const auto effects = experimental ? impl_->effects_group() : nullptr;
    if (experimental && !effects) return;
    const auto bind_frame = [&] {
        wgpuRenderPassEncoderSetBindGroup(pass, 1, impl_->frame_binding, 0, nullptr);
        if (experimental) wgpuRenderPassEncoderSetBindGroup(pass, 2, effects, 0, nullptr);
    };
    bind_frame();
    std::optional<std::size_t> bound_pipeline;
    const void* bound_buffers = nullptr;
    WGPUBindGroup bound_draw = nullptr;
    // The primitives waiting to be drawn with the bound state: one multi-draw
    // call for several (the order kept: a decal after its body), a plain call
    // for one.
    const bool multi = impl_->use_multi_draw();
    std::size_t run_first = 0;
    std::size_t run_count = 0;
    std::size_t commands = 0;
    const auto& batches = impl_->batches;
    const auto flush = [&] {
        if (run_count == 0) return;
        if (multi && run_count > 1) {
            wgpuRenderPassEncoderMultiDrawIndexedIndirect(pass, impl_->indirect_buffer, run_first * sizeof(IndirectDraw),
                                                          static_cast<std::uint32_t>(run_count));
            ++commands;
        } else {
            for (std::size_t k = run_first; k < run_first + run_count; ++k) {
                const auto& b = batches[k];
                const auto& geometry = *b.model->geometry;
                wgpuRenderPassEncoderDrawIndexed(pass, b.draw->range.index_count, b.count, b.draw->range.first_index + geometry.first_index(),
                                                 geometry.base_vertex(), b.first);
                ++commands;
            }
        }
        run_count = 0;
    };
    // The main pass's split (GpuPassTimer): a mark where the group changes
    // (after the helpers, which mark their own).
    auto* timer = gpu_pass_timer();
    const bool marking = timer && timer->splits_passes();
    std::optional<GpuGroup> marked;
    // The benchmark's study of the cut-outs (benchmark_overrides.hpp): its
    // switches, its pipelines bound in place of the key's; without it the
    // loop draws as always.
    const bool study = experimental && impl_->study_ready;
    const bool as_opaque = study && benchmark_cutouts_as_opaque();
    const bool early_test = study && benchmark_early_alpha_test();
    // The cut-outs' depth first (cutout_depth_first): the new renderer's.
    const bool depth_first = experimental && impl_->depth_first_ready && cutout_depth_first();
    const std::size_t culled = impl_->face_culling ? 0 : 1;
    const auto prepassed = [](const auto& b) { return b.pipeline.alpha_test && !b.pipeline.blend && b.pipeline.depth_write && !b.translucent && !b.last; };
    bool predrawn = false;
    WGPURenderPipeline study_bound = nullptr;
    if (study) impl_->cutout_frame = {};
    // The cut-outs' depth alone with their alpha test, before the first of
    // them is shaded (depth_first): every one in a run of the same
    // pipeline, buffers and binding, as `flush` draws them.
    const auto draw_depth_first = [&] {
        WGPURenderPipeline set = nullptr;
        const void* buffers = nullptr;
        WGPUBindGroup group = nullptr;
        std::size_t first = 0, count = 0;
        const auto run = [&] {
            if (count == 0) return;
            if (multi && count > 1) {
                wgpuRenderPassEncoderMultiDrawIndexedIndirect(pass, impl_->indirect_buffer, first * sizeof(IndirectDraw), static_cast<std::uint32_t>(count));
                ++commands;
            } else {
                for (std::size_t k = first; k < first + count; ++k) {
                    const auto& b = batches[k];
                    const auto& geometry = *b.model->geometry;
                    wgpuRenderPassEncoderDrawIndexed(pass, b.draw->range.index_count, b.count, b.draw->range.first_index + geometry.first_index(),
                                                     geometry.base_vertex(), b.first);
                    ++commands;
                }
            }
            count = 0;
        };
        for (std::size_t j = 0; j < batches.size(); ++j) {
            const auto& b = batches[j];
            if (!prepassed(b)) {
                run();
                continue;
            }
            const bool with_tangents = b.model->geometry->tangents && !b.pipeline.plain;
            const auto pipeline = impl_->depth_first_prepass[culled][with_tangents ? 1 : 0];
            if (pipeline != set) {
                run();
                set = pipeline;
                wgpuRenderPassEncoderSetPipeline(pass, pipeline);
            }
            if (buffers != b.model->geometry->buffers()) {
                run();
                const auto& geometry = *b.model->geometry;
                buffers = geometry.buffers();
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, geometry.vertices, 0, WGPU_WHOLE_SIZE);
                if (geometry.tangents) wgpuRenderPassEncoderSetVertexBuffer(pass, 1, geometry.tangents, 0, WGPU_WHOLE_SIZE);
                wgpuRenderPassEncoderSetIndexBuffer(pass, geometry.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
            }
            if (group != b.binding) {
                run();
                group = b.binding;
                wgpuRenderPassEncoderSetBindGroup(pass, 0, b.binding, 0, nullptr);
            }
            if (count == 0) first = j;
            ++count;
        }
        run();
    };
    // The helpers set their own pipelines and bindings.
    const auto unbound = [&] {
        bound_pipeline.reset();
        bound_buffers = nullptr;
        bound_draw = nullptr;
        study_bound = nullptr;
        bind_frame();
        marked.reset();
    };
    for (std::size_t i = 0; i < batches.size(); ++i) {
        const auto& batch = batches[i];
        // Past the solid ones (a phase's depth writers come first): the
        // cut-outs' depth and the ground.
        if (!called_solids && (batch.translucent || batch.last || batch.pipeline.alpha_test || !batch.pipeline.depth_write)) {
            flush();
            if (depth_first && !batch.translucent && !batch.last) {
                if (marking) timer->mark(pass, GpuGroup::cutout_depth);
                draw_depth_first();
                predrawn = true;
            }
            call_solids();
            unbound();
        }
        if ((batch.translucent && !called) || (batch.last && !called_last)) {
            flush();
            if (batch.last) {
                call_last();
            } else {
                call();
            }
            unbound();
        }
        if (marking) {
            const auto group = batch.last ? GpuGroup::cab : batch.translucent ? GpuGroup::transparent : static_cast<GpuGroup>(batch.group);
            if (marked != group) {
                flush();
                timer->mark(pass, group);
                marked = group;
            }
        }
        // A normal-mapped model's tangents (PBR stage 4): the experimental
        // path's pipelines with them, their buffer.
        const bool plain = batch.pipeline.plain;
        const bool tangents = experimental && !plain && batch.model->geometry->tangents;
        const auto pipeline_index = batch.pipeline.index() + (tangents ? 4 * pipeline_variant_count : 0);
        // The depth-first or the study's pipeline for this cut-out, if any.
        WGPURenderPipeline studied = nullptr;
        if (batch.pipeline.alpha_test && (study || depth_first)) {
            if (study) {
                auto& counted = impl_->cutout_frame;
                ++counted.batches;
                counted.instances += batch.count;
                if (batch.draw->never_cut) {
                    ++counted.never_cut_batches;
                    counted.never_cut_instances += batch.count;
                }
            }
            const std::size_t t = tangents ? 1 : 0;
            if (depth_first && prepassed(batch)) {
                if (!predrawn) {
                    flush();
                    // Its own group in the split: the time and the fragments
                    // of the depth apart from the shading's.
                    if (marking) timer->mark(pass, GpuGroup::cutout_depth);
                    draw_depth_first();
                    if (marking && marked) timer->mark(pass, *marked);
                    predrawn = true;
                    bound_pipeline.reset();
                    bound_buffers = nullptr;
                    bound_draw = nullptr;
                    study_bound = nullptr;
                }
                studied = plain ? impl_->plain_equal : impl_->depth_first_equal[culled][t];
            } else if (as_opaque && batch.draw->never_cut) {
                auto key = batch.pipeline;
                key.alpha_test = false;
                studied = tangents ? (impl_->face_culling ? impl_->tangent_pipelines : impl_->tangent_pipelines_two_sided)[key.index()]
                                   : (impl_->face_culling ? impl_->pipelines : impl_->pipelines_two_sided)[path_index(impl_->shading)][key.index()];
            } else if (early_test) {
                studied = impl_->study_early[culled][t][batch.pipeline.index()];
            }
        }
        // The cab's cut-outs after its depth drawn first (render_cab_depth):
        // shaded as the scenery's above, the depth test EQUAL, no alpha test
        // (the depth holds their samples); its opaque primitives keep their
        // own pipelines, the depth test leaving the hidden ones out.
        if (!studied && cab_depth_drawn && batch.pipeline.alpha_test && cab_depth_takes(batch)) {
            studied = plain ? impl_->plain_equal : impl_->depth_first_equal[culled][tangents ? 1 : 0];
        }
        if (studied) {
            if (study_bound != studied) {
                flush();
                study_bound = studied;
                bound_pipeline.reset();
                wgpuRenderPassEncoderSetPipeline(pass, studied);
            }
        } else if (bound_pipeline != pipeline_index || study_bound) {
            study_bound = nullptr;
            flush();
            bound_pipeline = pipeline_index;
            if (plain) {
                wgpuRenderPassEncoderSetPipeline(pass, batch.pipeline.thin_wire ? impl_->plain_wire : impl_->plain_pipelines[batch.pipeline.state()]);
            } else if (batch.pipeline.thin_wire && !experimental) {
                wgpuRenderPassEncoderSetPipeline(pass, impl_->rts_wire_pipelines[impl_->face_culling ? 0 : 1]);
            } else if (batch.pipeline.thin_wire) {
                wgpuRenderPassEncoderSetPipeline(
                    pass, impl_->wire_pipelines[tangents ? 1 : 0][impl_->face_culling ? 0 : 1][batch.pipeline.depth_write ? 1 : 0]);
            } else if (tangents) {
                const auto& set = impl_->face_culling ? impl_->tangent_pipelines : impl_->tangent_pipelines_two_sided;
                wgpuRenderPassEncoderSetPipeline(pass, set[batch.pipeline.index()]);
            } else {
                const auto& set = impl_->face_culling ? impl_->pipelines : impl_->pipelines_two_sided;
                wgpuRenderPassEncoderSetPipeline(pass, set[path_index(impl_->shading)][*bound_pipeline]);
            }
        }
        if (bound_buffers != batch.model->geometry->buffers()) {
            flush();
            const auto& geometry = *batch.model->geometry;
            bound_buffers = geometry.buffers();
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, geometry.vertices, 0, WGPU_WHOLE_SIZE);
            // The tangents' too, whether this pipeline reads them or not: a
            // later one on the same buffers may (a plain primitive first).
            if (experimental && geometry.tangents) wgpuRenderPassEncoderSetVertexBuffer(pass, 1, geometry.tangents, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderSetIndexBuffer(pass, geometry.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        }
        if (bound_draw != batch.binding) {
            flush();
            bound_draw = batch.binding;
            wgpuRenderPassEncoderSetBindGroup(pass, 0, batch.binding, 0, nullptr);
        }
        if (run_count == 0) run_first = i;
        ++run_count;
    }
    flush();
    impl_->last_commands = commands;
}

void ModelRenderer::render_depth(const WGPURenderPassEncoder pass, const std::uint32_t slot, const glm::mat4& view_projection,
                                 const DepthPassKind kind, const std::uint32_t skip_owner, const DepthCasters casters) {
    if (!ready() || slot >= Impl::depth_slots) return;
    prepare();
    OPENRTS_ZONE("models: depth pass");
    if (!impl_->uploaded || impl_->depth_batches.empty() || !impl_->depth_binding) return;
    auto& impl = *impl_;
    const bool pick = kind == DepthPassKind::pick;
    const bool shadow = !camera_pass(kind) && !pick;
    const bool surfaces = kind == DepthPassKind::camera_surfaces;
    // The untraced cascades (shadows by rays): what the rays do not see
    // alone. The sun's other cascades take everything (the light shafts
    // and the glass read them; until 2026-11-30 they left out the moving
    // primitives the rays saw).
    {
        // The view-projection, and for the camera's pass the frame's portals;
        // the camera's from its eye as the main pass's (placement(): the
        // depth there to the bit), the shadows' from 0.
        const glm::vec3 reference = shadow ? glm::vec3{0.0f} : impl.frame.camera_position;
        struct {
            glm::mat4 view_projection;
            glm::mat4 portals[max_portals];
            glm::vec4 doors[max_portals];
            glm::vec4 reference;
        } data{shadow ? view_projection : from_reference(view_projection, reference), {}, {}, glm::vec4{reference, 0.0f}};
        // The camera's passes widen the thin wires as the main pass does
        // (set_thin_wires): their depth and motion there, not the sky's.
        if (camera_pass(kind)) data.reference.w = impl.thin_wires;
        static_assert(sizeof(data) == depth_frame_size);
        static_assert(depth_frame_size <= Impl::depth_stride);
        const auto& portals = impl.frame.lighting.portals;
        for (std::size_t i = 0; !shadow && i < (std::min)(portals.size(), max_portals); ++i) {
            const auto& p = portals[i];
            data.portals[i] = glm::mat4{glm::vec4{p.centre, p.far_cut}, glm::vec4{p.across, p.half_across}, glm::vec4{p.up, p.half_up},
                                        glm::vec4{impl.frame.camera_position, p.near_cut}};
            data.doors[i] = glm::vec4{p.far_door, p.near_door, p.door_half_across, p.door_half_up};
        }
        const auto queue = wgpuDeviceGetQueue(impl.device);
        wgpuQueueWriteBuffer(queue, impl.depth_buffer, static_cast<std::uint64_t>(slot) * Impl::depth_stride, &data, sizeof(data));
        if (queue) wgpuQueueRelease(queue);
    }
    // The instances this pass sees, in the slot's own region of the ids.
    const auto frustum = Frustum::from_view_projection(view_projection);
    const auto base = impl.depth_id_base + static_cast<std::size_t>(slot) * impl.depth_id_total;
    struct Run {
        const Impl::DepthBatch* batch;
        std::uint32_t first;
        std::uint32_t count;
        bool portal; // the camera's pass: instances seen through a portal (their own pipeline)
    };
    std::vector<Run> runs;
    std::vector<IdEntry> ids;
    ids.reserve(impl.depth_id_total);
    for (const auto& batch : impl.depth_batches) {
        if (batch.shadow_only && !shadow) continue;
        // The contact line's own wires throw none: thinner than a texel.
        if (shadow && batch.model->own_wires && (batch.draw->layer_data[3] & thin_wire_draw_bit) != 0u) continue;
        if (casters == DepthCasters::untraced && batch.draw->bones_from < 0
            && in_rays(*batch.model, static_cast<std::size_t>(batch.draw - batch.model->draws.data())))
            continue;
        if ((casters == DepthCasters::still && batch.moving) || (casters == DepthCasters::moving && !batch.moving)
            || (casters == DepthCasters::trains && !batch.train))
            continue;
        // The camera's pass: the instances without a portal, then those with
        // one; the pick's: every one whole.
        for (int with_portal = 0; with_portal < (shadow || pick ? 1 : 2); ++with_portal) {
            const auto first = ids.size();
            for (std::uint32_t k = batch.first; k < batch.first + batch.count; ++k) {
                const auto instance = impl.depth_instances[k];
                if (skip_owner != 0 && instance < impl.instance_owners.size() && impl.instance_owners[instance] == skip_owner) continue;
                const std::int32_t code = instance < impl.instance_portals.size() ? impl.instance_portals[instance] : 0;
                if (shadow && code > 8) continue; // his car's gangway: no shadow
                const bool portal = !shadow && !pick && code != 0;
                if (portal != (with_portal == 1)) continue;
                const auto& sphere = impl.instance_spheres[instance];
                if (frustum.intersects_sphere(glm::vec3{sphere}, sphere.w)) ids.push_back({instance, batch.draw->slot});
            }
            if (ids.size() > first) {
                runs.push_back({&batch, static_cast<std::uint32_t>(base + first), static_cast<std::uint32_t>(ids.size() - first),
                                with_portal == 1});
            }
        }
    }
    if (runs.empty()) return;
    // By pipeline, buffers and binding (an opaque one by its material page
    // alone: it samples no texture): runs of the same, one multi-draw.
    const auto binding_key = [](const Run& run) -> const void* {
        return run.batch->alpha_test ? static_cast<const void*>(run.batch->binding) : static_cast<const void*>(run.batch->model->material_range.page);
    };
    std::stable_sort(runs.begin(), runs.end(), [&](const Run& a, const Run& b) {
        if (a.batch->alpha_test != b.batch->alpha_test) return b.batch->alpha_test;
        if (a.portal != b.portal) return b.portal;
        const auto ba = a.batch->model->geometry->buffers();
        const auto bb = b.batch->model->geometry->buffers();
        if (ba != bb) return std::less<const void*>{}(ba, bb);
        return std::less<const void*>{}(binding_key(a), binding_key(b));
    });
    if (shadow) {
        // Shadow maps (2026-11-17): the opaque casters first, then the
        // alpha-tested ones (trees, fences), and in each batch the nearest
        // to the light first. The depth so far then holds back the
        // fragments behind it before their shader runs; the alpha test's
        // discard costs a frame's sun shadows most (Ultra, 2ЭС6's cab by
        // day: 1.2 of 1.9 ms). The map holds the same depths.
        std::stable_partition(runs.begin(), runs.end(), [](const Run& run) { return !run.batch->alpha_test; });
        const glm::vec4 along{view_projection[0][2], view_projection[1][2], view_projection[2][2], view_projection[3][2]};
        const glm::vec4 w_row{view_projection[0][3], view_projection[1][3], view_projection[2][3], view_projection[3][3]};
        const auto depth_of = [&](const IdEntry& entry) {
            const glm::vec4 centre{glm::vec3{impl.instance_spheres[entry.instance]}, 1.0f};
            return glm::dot(along, centre) / (std::max)(glm::dot(w_row, centre), 1e-4f);
        };
        std::vector<std::pair<float, IdEntry>> keyed;
        for (const auto& run : runs) {
            if (run.count < 2) continue;
            const auto begin = ids.begin() + static_cast<std::ptrdiff_t>(run.first - base);
            keyed.clear();
            for (auto it = begin; it != begin + run.count; ++it) keyed.push_back({depth_of(*it), *it});
            std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (std::size_t k = 0; k < keyed.size(); ++k) begin[static_cast<std::ptrdiff_t>(k)] = keyed[k].second;
        }
    }
    // The slot's indirect arguments, a region of its own (the passes may be
    // recorded on several threads at once).
    const bool multi = impl.use_multi_draw() && runs.size() <= 2 * impl.depth_batches.size();
    const auto indirect_base = impl.depth_indirect_base + static_cast<std::size_t>(slot) * 2 * impl.depth_batches.size();
    {
        const auto ids_queue = wgpuDeviceGetQueue(impl.device);
        wgpuQueueWriteBuffer(ids_queue, impl.id_buffer, base * sizeof(IdEntry), ids.data(), ids.size() * sizeof(IdEntry));
        if (multi) {
            std::vector<IndirectDraw> indirect;
            indirect.reserve(runs.size());
            for (const auto& run : runs) {
                const auto& geometry = *run.batch->model->geometry;
                indirect.push_back({run.batch->draw->range.index_count, run.count, run.batch->draw->range.first_index + geometry.first_index(),
                                    geometry.base_vertex(), run.first});
            }
            wgpuQueueWriteBuffer(ids_queue, impl.indirect_buffer, indirect_base * sizeof(IndirectDraw), indirect.data(),
                                 indirect.size() * sizeof(IndirectDraw));
        }
        if (ids_queue) wgpuQueueRelease(ids_queue);
    }
    const auto offset = static_cast<std::uint32_t>(slot * Impl::depth_stride);
    wgpuRenderPassEncoderSetBindGroup(pass, 1, impl.depth_binding, 1, &offset);
    WGPURenderPipeline bound = nullptr;
    const void* bound_buffers = nullptr;
    const void* bound_draw = nullptr;
    std::size_t run_first = 0;
    std::size_t run_count = 0;
    const auto flush = [&] {
        if (run_count == 0) return;
        if (multi && run_count > 1) {
            wgpuRenderPassEncoderMultiDrawIndexedIndirect(pass, impl.indirect_buffer, (indirect_base + run_first) * sizeof(IndirectDraw),
                                                          static_cast<std::uint32_t>(run_count));
        } else {
            for (std::size_t k = run_first; k < run_first + run_count; ++k) {
                const auto& run = runs[k];
                const auto& geometry = *run.batch->model->geometry;
                wgpuRenderPassEncoderDrawIndexed(pass, run.batch->draw->range.index_count, run.count,
                                                 run.batch->draw->range.first_index + geometry.first_index(), geometry.base_vertex(), run.first);
            }
        }
        run_count = 0;
    };
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const auto& batch = *runs[i].batch;
        const auto pipeline = impl.depth_pipeline(shadow, batch.alpha_test, runs[i].portal, pick, surfaces);
        if (!pipeline) {
            flush();
            continue;
        }
        if (pipeline != bound) {
            flush();
            bound = pipeline;
            wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        }
        if (bound_buffers != batch.model->geometry->buffers()) {
            flush();
            const auto& geometry = *batch.model->geometry;
            bound_buffers = geometry.buffers();
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, geometry.vertices, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderSetIndexBuffer(pass, geometry.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        }
        if (bound_draw != binding_key(runs[i])) {
            flush();
            bound_draw = binding_key(runs[i]);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, batch.binding, 0, nullptr);
        }
        if (run_count == 0) run_first = i;
        ++run_count;
    }
    flush();
}

std::vector<std::uint32_t> ModelRenderer::instance_owners() const {
    return impl_ ? impl_->instance_owners : std::vector<std::uint32_t>{};
}

void ModelRenderer::submit_shadow_caster(RenderModel& model, const ModelTransform& transform) {
    if (!impl_ || !model.impl_) return;
    const auto posed = impl_->frame_posed;
    submit(model, transform);
    impl_->frame_posed = posed;
    if (auto* last = impl_->last_own()) last->shadow_only = true;
}

void ModelRenderer::submit_shadow_caster(RenderModel& model, const ModelTransform& transform, const BonePose& pose) {
    if (!impl_ || !model.impl_) return;
    const auto posed = impl_->frame_posed;
    submit(model, transform, pose);
    impl_->frame_posed = posed;
    if (auto* last = impl_->last_own()) last->shadow_only = true;
}

void ModelRenderer::render_motion(const WGPURenderPassEncoder pass, const glm::mat4& view_projection, const glm::mat4& steady, const glm::mat4& last) {
    if (!ready() || !has_posed()) return;
    prepare();
    auto& impl = *impl_;
    if (!impl.uploaded || impl.depth_batches.empty() || !impl.depth_binding || !impl.motion_pipelines[0]) return;
    OPENRTS_ZONE("models: motion of what bones hold");
    const auto eye = impl.frame.camera_position;
    // DepthFrame, the portals' places for the two views (vs_motion).
    struct {
        glm::mat4 view_projection, steady, last;
        glm::vec4 unused[max_portals];
        glm::vec4 reference;
    } data{from_reference(view_projection, eye), from_reference(steady, eye), from_reference(last, eye), {}, glm::vec4{eye, 0.0f}};
    static_assert(sizeof(data) == depth_frame_size);
    const auto frustum = Frustum::from_view_projection(view_projection);
    const auto base = impl.depth_id_base + static_cast<std::size_t>(motion_slot) * impl.depth_id_total;
    struct Run {
        const Impl::DepthBatch* batch;
        std::uint32_t first, count;
    };
    std::vector<Run> runs;
    std::vector<IdEntry> ids;
    for (const auto& batch : impl.depth_batches) {
        if (batch.shadow_only || batch.draw->bones_from < 0) continue;
        const auto first = ids.size();
        for (std::uint32_t k = batch.first; k < batch.first + batch.count; ++k) {
            const auto instance = impl.depth_instances[k];
            const auto& sphere = impl.instance_spheres[instance];
            if (frustum.intersects_sphere(glm::vec3{sphere}, sphere.w)) ids.push_back({instance, batch.draw->slot});
        }
        if (ids.size() > first) runs.push_back({&batch, static_cast<std::uint32_t>(base + first), static_cast<std::uint32_t>(ids.size() - first)});
    }
    if (runs.empty()) return;
    if (const auto queue = wgpuDeviceGetQueue(impl.device)) {
        wgpuQueueWriteBuffer(queue, impl.depth_buffer, std::uint64_t{motion_slot} * Impl::depth_stride, &data, sizeof(data));
        wgpuQueueWriteBuffer(queue, impl.id_buffer, base * sizeof(IdEntry), ids.data(), ids.size() * sizeof(IdEntry));
        wgpuQueueRelease(queue);
    }
    const auto offset = static_cast<std::uint32_t>(motion_slot * Impl::depth_stride);
    wgpuRenderPassEncoderSetBindGroup(pass, 1, impl.depth_binding, 1, &offset);
    for (const auto& run : runs) {
        const auto pipeline = impl.motion_pipelines[(run.batch->alpha_test ? 1u : 0u) + (impl.face_culling ? 0u : 2u)];
        if (!pipeline) continue;
        const auto& geometry = *run.batch->model->geometry;
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, geometry.vertices, 0, WGPU_WHOLE_SIZE);
        wgpuRenderPassEncoderSetIndexBuffer(pass, geometry.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, run.batch->binding, 0, nullptr);
        wgpuRenderPassEncoderDrawIndexed(pass, run.batch->draw->range.index_count, run.count, run.batch->draw->range.first_index + geometry.first_index(),
                                         geometry.base_vertex(), run.first);
    }
}

void ModelRenderer::set_effects(const WGPUBindGroup effects, const bool ordinary) {
    if (!impl_) return;
    impl_->effects_binding = effects;
    impl_->effects_ordinary = ordinary;
}

void ModelRenderer::set_cover(const bool wanted) {
    if (impl_) impl_->cover_wanted = wanted;
}

void ModelRenderer::set_pick(const bool wanted) {
    if (impl_) impl_->pick_wanted = wanted;
}

void ModelRenderer::set_depth_passes(const bool wanted) {
    if (impl_) impl_->depth_passes = wanted;
}

void ModelRenderer::set_task_pool(TaskPool* pool) {
    if (impl_) impl_->pool = pool;
}

void ModelRenderer::draw(const WGPURenderPassEncoder pass, RenderModel& model, const ModelFrameContext& frame) {
    begin_frame(frame);
    submit(model);
    render(pass);
}

} // namespace openrts::renderer
#endif
