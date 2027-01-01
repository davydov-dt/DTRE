// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "consist_studio.hpp"

#include "cab_view.hpp"
#include "car_attach.hpp"
#include "consist_look.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <openrts/assets/car_model.hpp>
#include <openrts/assets/mirror_faces.hpp>
#include <openrts/assets/model.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/editor/car_eye.hpp>
#include <openrts/editor/car_tree.hpp>
#include <openrts/editor/consist_scene.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/webgpu_context.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

constexpr float pi = 3.14159265358979f;
// As the game puts a car on the rails (consist_look.hpp).
constexpr float rail_top = consist_rail_top;
constexpr float default_lift = consist_default_lift;
// The side picture's eye (editor/consist_scene.hpp); the studio's lens, radians.
constexpr float side_pitch = editor::consist_side_pitch;
constexpr float side_ground = editor::consist_side_ground;
constexpr float studio_fov = 0.60f;
// The lights stand by the eye (a studio's: the train turns before them):
// each travels so much ahead of the eye, up, to the picture's right. The
// key lights the side looked at; the one behind and above the train casts
// the shadow seen on the floor before it.
const glm::vec3 key_by_eye{0.62f, -0.74f, 0.26f};
const glm::vec3 cast_by_eye{-0.42f, -0.86f, 0.14f};
constexpr std::uint32_t key_map_width = 4096, key_map_height = 512;
constexpr std::uint32_t top_map_width = 2048, top_map_height = 256;
constexpr std::size_t loads_at_once = 4;
// A picture nobody asks for keeps its textures this long.
constexpr auto unasked_kept = std::chrono::seconds(5);
// A picture standing still keeps the frame it was drawn in this long (then
// it holds only itself: the frame is made again when it is next drawn).
constexpr auto frame_kept = std::chrono::seconds(2);
// A model no car of the train has any more is kept this long (a car
// removed and brought back by an undo finds it still there).
constexpr auto unused_kept = std::chrono::seconds(20);
// A frame's side at most, px (every device takes this much), and its
// pixels when it is drawn larger than its picture.
constexpr std::uint32_t most_frame_side = 8192;
constexpr std::uint64_t most_larger_pixels = 4000000;
constexpr std::size_t max_marks = 16;

// The track runs this far past the train's ends, m.
constexpr float track_beyond = 60.0f;
constexpr float stand_in_width = consist_stand_in_width, stand_in_height = consist_stand_in_height;

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

[[nodiscard]] std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

struct StageVertex {
    float position[3];
    float normal[3];
    float colour[4]; // rgb (display), a: 0 the floor, 1 a lit part, 2 a stand-in, 3 a missing car's
};
static_assert(sizeof(StageVertex) == 40);

struct StageUniform {
    glm::mat4 view_projection;
    glm::mat4 key; // world -> the key light's map
    glm::mat4 top; // world -> the map from above
    glm::vec4 light;    // xyz: the way the key light travels; w: the ambient
    glm::vec4 size;     // the picture's width, height; 1: a linear frame; seconds
    glm::vec4 key_blur; // xy: a tap's step in the map; z: the depth's bias
    glm::vec4 top_blur;
    glm::vec4 floor;    // rgb; a: the train's length, m
    glm::vec4 back_top; // rgb; a: where the floor starts to fade into the backdrop, m from the train
    glm::vec4 back_low; // rgb; a: where it is gone
    glm::vec4 accent;   // rgb; a: how many marks
    glm::vec4 shade;    // the floor: x the cast shadow's depth, y the one from above, z the pool of light, w the marks' glow
    glm::vec4 marks[max_marks]; // x, y: a marked car's head and tail ends (world z)
};
static_assert(sizeof(StageUniform) % 16 == 0);

// The studio's own geometry: the backdrop, the floor with the train's
// shadow (the key light's map, and one from straight above: the soft
// dark round where the train stands), the track, the stand-ins of cars
// whose models are not in.
constexpr const char* stage_shader = R"(
struct Stage {
    view_projection: mat4x4<f32>,
    key: mat4x4<f32>,
    top: mat4x4<f32>,
    light: vec4<f32>,
    size: vec4<f32>,
    key_blur: vec4<f32>,
    top_blur: vec4<f32>,
    floor: vec4<f32>,
    back_top: vec4<f32>,
    back_low: vec4<f32>,
    accent: vec4<f32>,
    shade: vec4<f32>,
    marks: array<vec4<f32>, 16>,
};
@group(0) @binding(0) var<uniform> stage: Stage;
@group(0) @binding(1) var key_map: texture_depth_2d;
@group(0) @binding(2) var top_map: texture_depth_2d;
@group(0) @binding(3) var shadow_sampler: sampler_comparison;

struct Surface {
    @builtin(position) clip: vec4<f32>,
    @location(0) world: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) colour: vec4<f32>,
};

@vertex fn vs_stage(@location(0) position: vec3<f32>, @location(1) normal: vec3<f32>, @location(2) colour: vec4<f32>) -> Surface {
    var out: Surface;
    out.clip = stage.view_projection * vec4<f32>(position, 1.0);
    out.world = position;
    out.normal = normal;
    out.colour = colour;
    return out;
}

@vertex fn vs_back(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}

// The backdrop at a row of the picture: the window's colour at the top, lighter below.
fn backdrop(row: f32) -> vec3<f32> {
    let t = clamp(row / max(stage.size.y, 1.0), 0.0, 1.0);
    return mix(stage.back_top.rgb, stage.back_low.rgb, smoothstep(0.0, 1.0, t));
}

fn encoded(colour: vec3<f32>) -> vec4<f32> {
    if (stage.size.z > 0.5) {
        return vec4<f32>(pow(max(colour, vec3<f32>(0.0)), vec3<f32>(2.2)), 1.0);
    }
    return vec4<f32>(colour, 1.0);
}

fn grain(at: vec2<f32>) -> f32 {
    return fract(52.9829189 * fract(dot(at, vec2<f32>(0.06711056, 0.00583715))));
}

// How much of a map's light reaches a point: 25 taps round it, their grid
// moved by a pixel's own part of a step (no bands across the half-shadow).
fn lit(map: texture_depth_2d, to_map: mat4x4<f32>, blur: vec4<f32>, world: vec3<f32>, at: vec2<f32>) -> f32 {
    let clip = to_map * vec4<f32>(world, 1.0);
    let shift = (vec2<f32>(grain(at), grain(at + vec2<f32>(37.0, 17.0))) - 0.5) * blur.xy;
    let uv = vec2<f32>(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5) + shift;
    let reference = clip.z - blur.z;
    var sum = 0.0;
    for (var j = -2; j <= 2; j = j + 1) {
        for (var i = -2; i <= 2; i = i + 1) {
            sum = sum + textureSampleCompareLevel(map, shadow_sampler, uv + vec2<f32>(f32(i), f32(j)) * blur.xy, reference);
        }
    }
    let inside = uv.x > 0.0 && uv.x < 1.0 && uv.y > 0.0 && uv.y < 1.0 && clip.z < 1.0;
    return select(1.0, sum / 25.0, inside);
}

// Metres from the train: across the track, and past its ends.
fn away(world: vec3<f32>) -> f32 {
    let beyond = max(max(world.z, -(world.z + stage.floor.a)), 0.0);
    return length(vec2<f32>(world.x, beyond));
}

@fragment fn fs_back(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    return encoded(backdrop(at.y));
}

@fragment fn fs_stage(input: Surface) -> @location(0) vec4<f32> {
    let kind = input.colour.a;
    let n = normalize(input.normal);
    let towards = max(dot(n, -stage.light.xyz), 0.0);
    let ambient = stage.light.w;
    let d = away(input.world);
    var colour = vec3<f32>(0.0);
    if (kind < 1.5) {
        let key = lit(key_map, stage.key, stage.key_blur, input.world, input.clip.xy);
        let sky = lit(top_map, stage.top, stage.top_blur, input.world, input.clip.xy);
        if (kind < 0.5) {
            // The floor: a pool of light round the train, its shadows, the
            // marked cars' glow from under them.
            let pool = 1.0 + stage.shade.z * exp(-d * d / 180.0);
            colour = stage.floor.rgb * pool * (1.0 - stage.shade.x * (1.0 - key)) * (1.0 - stage.shade.y * (1.0 - sky));
            let reach = abs(input.world.x) - 1.5;
            let band = smoothstep(0.0, 0.3, reach) * exp(-max(reach, 0.0) / 1.25);
            var glow = 0.0;
            let count = u32(stage.accent.a);
            for (var i = 0u; i < count; i = i + 1u) {
                let mark = stage.marks[i];
                glow = max(glow, smoothstep(mark.y - 0.6, mark.y + 0.2, input.world.z) * (1.0 - smoothstep(mark.x - 0.2, mark.x + 0.6, input.world.z)));
            }
            colour = mix(colour, stage.accent.rgb, clamp(glow * band * stage.shade.w, 0.0, 1.0));
        } else {
            colour = input.colour.rgb * (ambient + (1.0 - ambient) * towards) * (1.0 - 0.6 * stage.shade.x * (1.0 - key)) * (1.0 - 0.28 * (1.0 - sky));
        }
    } else {
        var base = input.colour.rgb;
        if (kind > 2.5) {
            // A missing car's: hatched.
            base = base * mix(0.74, 1.0, step(0.5, fract((input.world.z + input.world.y) * 1.3)));
        } else {
            // One still loading: a slow wave along it.
            base = base * mix(0.90, 1.08, 0.5 + 0.5 * sin(input.world.z * 0.8 + stage.size.w * 3.5));
        }
        colour = base * (ambient + (1.0 - ambient) * towards);
    }
    let fade = smoothstep(stage.back_top.a, stage.back_low.a, d);
    return encoded(mix(colour, backdrop(input.clip.y), fade));
}
)";

// The stand-ins into the light's maps.
constexpr const char* cast_shader = R"(
@group(0) @binding(0) var<uniform> to_map: mat4x4<f32>;
@vertex fn vs_cast(@location(0) position: vec3<f32>) -> @builtin(position) vec4<f32> {
    return to_map * vec4<f32>(position, 1.0);
}
)";

// The box of an outlined thing with no shape of its own, into the ids the
// outline is drawn from.
constexpr const char* mark_shader = R"(
@group(0) @binding(0) var<uniform> to_picture: mat4x4<f32>;
@vertex fn vs_mark(@location(0) position: vec3<f32>) -> @builtin(position) vec4<f32> {
    return to_picture * vec4<f32>(position, 1.0);
}
@fragment fn fs_mark() -> @location(0) u32 {
    return 1u;
}
)";

// The drawn frame to the picture ImGui shows: display colours, a little
// noise against the bands of a dark gradient in 8 bits, alpha 1. The car
// editor's: another frame seen through it, the outline of a chosen part.
constexpr const char* present_shader = R"(
struct Present {
    // x: 1 the frame holds linear light; y: the frame's pixels a pixel's
    // side; z: how much of `over` is seen; w: 1 something is outlined.
    mode: vec4<f32>,
    accent: vec4<f32>,
};
@group(0) @binding(0) var<uniform> present: Present;
@group(0) @binding(1) var frame: texture_2d<f32>;
@group(0) @binding(2) var over: texture_2d<f32>;
@group(0) @binding(3) var marked: texture_2d<u32>;

@vertex fn vs_present(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}

@fragment fn fs_present(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    // The frame is drawn larger than the picture: a pixel is the mean of its own.
    let side = max(i32(present.mode.y), 1);
    let first = vec2<i32>(at.xy) * side;
    var colour = vec3<f32>(0.0);
    for (var j = 0; j < side; j = j + 1) {
        for (var i = 0; i < side; i = i + 1) {
            colour = colour + max(textureLoad(frame, first + vec2<i32>(i, j), 0).rgb, vec3<f32>(0.0));
        }
    }
    if (present.mode.z > 0.0) {
        var body = vec3<f32>(0.0);
        for (var j = 0; j < side; j = j + 1) {
            for (var i = 0; i < side; i = i + 1) {
                body = body + max(textureLoad(over, first + vec2<i32>(i, j), 0).rgb, vec3<f32>(0.0));
            }
        }
        colour = mix(colour, body, present.mode.z);
    }
    colour = colour / f32(side * side);
    if (present.mode.x > 0.5) {
        // The highlights rolled off, then the display's encoding.
        let peak = max(colour.r, max(colour.g, colour.b));
        if (peak > 0.76) {
            let room = 1.0 - 0.76;
            colour = colour * ((1.0 - room * room / (peak + room - 0.76)) / peak);
        }
        colour = pow(colour, vec3<f32>(1.0 / 2.2));
    }
    if (present.mode.w > 0.5) {
        // The outlined: a line where a circle of 2.5 pixels is partly on it,
        // and a breath of its colour within.
        let last = vec2<i32>(textureDimensions(marked)) - 1;
        var held = 0.0;
        var taps = 0.0;
        for (var j = -2; j <= 2; j = j + 1) {
            for (var i = -2; i <= 2; i = i + 1) {
                if (i * i + j * j > 6) { continue; }
                let on = textureLoad(marked, clamp(first + vec2<i32>(i, j) * side, vec2<i32>(0), last), 0).r;
                held = held + select(0.0, 1.0, on != 0u);
                taps = taps + 1.0;
            }
        }
        held = held / taps;
        let line = smoothstep(0.0, 0.28, held) * (1.0 - smoothstep(0.72, 1.0, held));
        colour = mix(colour, present.accent.rgb, clamp(line * 0.95 + held * 0.12, 0.0, 1.0));
    }
    let noise = fract(52.9829189 * fract(dot(at.xy, vec2<f32>(0.06711056, 0.00583715))));
    colour = colour + vec3<f32>((noise - 0.5) / 255.0);
    return vec4<f32>(clamp(colour, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}
)";

struct Texture {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
    std::uint64_t bytes = 0;

    void release() {
        if (view) wgpuTextureViewRelease(view);
        if (texture) wgpuTextureRelease(texture);
        view = nullptr;
        texture = nullptr;
        bytes = 0;
    }
};

[[nodiscard]] Texture make_texture(const WGPUDevice device, const std::uint32_t width, const std::uint32_t height, const WGPUTextureFormat format,
                                   const WGPUTextureUsage usage, const std::uint32_t samples, const std::uint32_t texel_bytes) {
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
    made.bytes = static_cast<std::uint64_t>(width) * height * samples * texel_bytes;
    return made;
}

[[nodiscard]] WGPUBuffer make_buffer(const WGPUDevice device, const WGPUBufferUsage usage, const std::uint64_t size) {
    const WGPUBufferDescriptor descriptor{.usage = usage | WGPUBufferUsage_CopyDst, .size = size};
    return wgpuDeviceCreateBuffer(device, &descriptor);
}

void release(WGPUBuffer& buffer) {
    if (buffer) wgpuBufferRelease(buffer);
    buffer = nullptr;
}
void release(WGPUBindGroup& group) {
    if (group) wgpuBindGroupRelease(group);
    group = nullptr;
}

// ---- the studio's own shapes --------------------------------------------------

using Mesh = std::vector<StageVertex>;

void add_quad(Mesh& mesh, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d, const glm::vec3& colour, const float kind) {
    auto normal = glm::cross(b - a, c - a);
    const float length = glm::length(normal);
    normal = length > 1e-9f ? normal / length : glm::vec3{0.0f, 1.0f, 0.0f};
    for (const auto& p : {a, b, c, a, c, d})
        mesh.push_back({{p.x, p.y, p.z}, {normal.x, normal.y, normal.z}, {colour.r, colour.g, colour.b, kind}});
}

// A box; its sides' normals point out.
void add_box(Mesh& mesh, const glm::vec3& low, const glm::vec3& high, const glm::vec3& colour, const float kind, const bool with_bottom = false) {
    const glm::vec3 p[8]{{low.x, low.y, low.z},  {high.x, low.y, low.z},  {high.x, low.y, high.z},  {low.x, low.y, high.z},
                         {low.x, high.y, low.z}, {high.x, high.y, low.z}, {high.x, high.y, high.z}, {low.x, high.y, high.z}};
    add_quad(mesh, p[4], p[7], p[6], p[5], colour, kind); // top
    add_quad(mesh, p[0], p[4], p[5], p[1], colour, kind); // z low
    add_quad(mesh, p[3], p[2], p[6], p[7], colour, kind); // z high
    add_quad(mesh, p[0], p[3], p[7], p[4], colour, kind); // x low
    add_quad(mesh, p[1], p[5], p[6], p[2], colour, kind); // x high
    if (with_bottom) add_quad(mesh, p[0], p[1], p[2], p[3], colour, kind);
}

// The track is laid no longer than this, m: longer than any train (cars
// past it have none under them).
constexpr float track_longest = 6000.0f;

// The floor and the track for a train `length` long: its head's front end
// at z 0, the train towards -z. The rail head's top at the game's height.
[[nodiscard]] Mesh track_mesh(const float length) {
    Mesh mesh;
    const float z1 = track_beyond, z0 = -(length + track_beyond);
    const float reach = 600.0f;
    add_quad(mesh, {-reach, 0.0f, z0 - reach}, {-reach, 0.0f, z1 + reach}, {reach, 0.0f, z1 + reach}, {reach, 0.0f, z0 - reach}, glm::vec3{1.0f}, 0.0f);
    // The ballast: its bed and its shoulders.
    const glm::vec3 ballast{0.34f, 0.33f, 0.32f};
    constexpr float bed = 0.14f, bed_half = 1.85f, foot_half = 2.55f;
    add_quad(mesh, {-bed_half, bed, z0}, {-bed_half, bed, z1}, {bed_half, bed, z1}, {bed_half, bed, z0}, ballast, 1.0f);
    add_quad(mesh, {-foot_half, 0.001f, z0}, {-foot_half, 0.001f, z1}, {-bed_half, bed, z1}, {-bed_half, bed, z0}, ballast * 0.92f, 1.0f);
    add_quad(mesh, {bed_half, bed, z0}, {bed_half, bed, z1}, {foot_half, 0.001f, z1}, {foot_half, 0.001f, z0}, ballast * 0.92f, 1.0f);
    // The sleepers.
    const glm::vec3 sleeper{0.50f, 0.49f, 0.47f};
    constexpr float pitch = 0.545f, sleeper_top = 0.185f;
    // By their count: a float stepped by its own pitch stands still far enough out.
    const int sleepers = static_cast<int>(std::ceil((z1 - 0.2f - z0) / pitch));
    for (int i = 0; i < sleepers; ++i) {
        const float z = z1 - 0.2f - pitch * static_cast<float>(i);
        add_box(mesh, {-1.375f, bed, z - 0.125f}, {1.375f, sleeper_top, z + 0.125f}, sleeper, 1.0f);
    }
    // The rails (1520 mm between their heads): foot, web, head.
    const glm::vec3 steel{0.66f, 0.67f, 0.70f}, rust{0.36f, 0.27f, 0.22f};
    for (const float side : {-1.0f, 1.0f}) {
        const float x = side * 0.796f;
        add_box(mesh, {x - 0.075f, sleeper_top, z0}, {x + 0.075f, sleeper_top + 0.02f, z1}, rust, 1.0f);
        add_box(mesh, {x - 0.010f, sleeper_top + 0.02f, z0}, {x + 0.010f, rail_top - 0.04f, z1}, rust, 1.0f);
        add_box(mesh, {x - 0.036f, rail_top - 0.04f, z0}, {x + 0.036f, rail_top - 0.004f, z1}, rust, 1.0f);
        add_quad(mesh, {x - 0.036f, rail_top, z0}, {x - 0.036f, rail_top, z1}, {x + 0.036f, rail_top, z1}, {x + 0.036f, rail_top, z0}, steel, 1.0f);
    }
    return mesh;
}

// A car's stand-in: an even body of its length on two bogies, its roof's
// corners cut. `centre`: its middle's z; `kind`: 2 loading, 3 missing.
void add_stand_in(Mesh& mesh, const float centre, const float length, float width, float height, const float kind) {
    if (width < 1.0f) width = stand_in_width;
    if (height < 1.0f) height = stand_in_height;
    const glm::vec3 colour = kind > 2.5f ? glm::vec3{0.66f, 0.40f, 0.33f} : glm::vec3{0.50f, 0.54f, 0.60f};
    const float half = (std::max)(0.5f * length - 0.45f, 0.25f * length);
    const float z0 = centre - half, z1 = centre + half;
    const float x = 0.5f * width;
    const float low = (std::min)(1.15f, 0.5f * height), top = (std::max)(height, low + 0.4f);
    const float cut = (std::min)(0.45f, 0.3f * (top - low));
    // The body's section, clockwise seen from the head (+z): walls, the cut
    // corners, the roof, the floor.
    const glm::vec3 section[6]{{-x, low, 0.0f}, {-x, top - cut, 0.0f}, {-x + cut, top, 0.0f}, {x - cut, top, 0.0f}, {x, top - cut, 0.0f}, {x, low, 0.0f}};
    for (int k = 0; k < 6; ++k) {
        const auto a = section[k], b = section[(k + 1) % 6];
        add_quad(mesh, {a.x, a.y, z0}, {a.x, a.y, z1}, {b.x, b.y, z1}, {b.x, b.y, z0}, colour, kind);
    }
    for (const float z : {z0, z1}) {
        // The ends, as fans; either winding is drawn.
        for (int k = 1; k + 1 < 6; ++k) {
            const glm::vec3 a{section[0].x, section[0].y, z}, b{section[k].x, section[k].y, z}, c{section[k + 1].x, section[k + 1].y, z};
            const glm::vec3 normal{0.0f, 0.0f, z == z1 ? 1.0f : -1.0f};
            for (const auto& p : {a, b, c})
                mesh.push_back({{p.x, p.y, p.z}, {normal.x, normal.y, normal.z}, {colour.r, colour.g, colour.b, kind}});
        }
    }
    // The bogies, the couplers.
    const glm::vec3 dark = colour * 0.62f;
    const float bogie = (std::min)(1.3f, 0.22f * length);
    const float offset = (std::max)(half - bogie - 1.1f, 0.0f);
    for (const float at : {centre - offset, centre + offset}) {
        add_box(mesh, {-1.05f, rail_top, at - bogie}, {1.05f, low, at + bogie}, dark, kind);
        if (offset == 0.0f) break;
    }
    add_box(mesh, {-0.12f, 0.95f, centre - 0.5f * length + 0.05f}, {0.12f, 1.2f, z0}, dark, kind);
    add_box(mesh, {-0.12f, 0.95f, z1}, {0.12f, 1.2f, centre + 0.5f * length - 0.05f}, dark, kind);
}

// A light's map over the box of what is shown: world -> its clip space
// (ordinary depth, 0 near), the box's size across the map (m) and in depth.
struct LightMap {
    glm::mat4 matrix{1.0f};
    float width = 1.0f, height = 1.0f, depth = 1.0f;
};
[[nodiscard]] LightMap light_map(const glm::vec3& travels, const glm::vec3& up, const glm::vec3& low, const glm::vec3& high) {
    const glm::vec3 centre = 0.5f * (low + high);
    const auto view = glm::lookAtRH(centre - travels * 100.0f, centre, up);
    glm::vec3 least{1e9f}, most{-1e9f};
    for (int k = 0; k < 8; ++k) {
        const glm::vec3 corner{(k & 1) ? high.x : low.x, (k & 2) ? high.y : low.y, (k & 4) ? high.z : low.z};
        const glm::vec3 seen{view * glm::vec4{corner, 1.0f}};
        least = glm::min(least, seen);
        most = glm::max(most, seen);
    }
    LightMap map;
    const float near_plane = -most.z - 1.0f, far_plane = -least.z + 1.0f;
    map.matrix = glm::orthoRH_ZO(least.x, most.x, least.y, most.y, near_plane, far_plane) * view;
    map.width = most.x - least.x;
    map.height = most.y - least.y;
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

struct ConsistStudio::Impl {
    WGPUDevice device = nullptr;
    std::shared_ptr<const core::Vfs> vfs;
    std::uint64_t vfs_generation = 0;
    std::unique_ptr<renderer::ModelRenderer> renderer;
    std::unique_ptr<renderer::ModelLibrary> library;
    std::uint32_t samples = 1;
    // The frame's pixels a pixel's side of the picture: smooth edges
    // whatever the game's own smoothing is.
    std::uint32_t oversample = 2;
    bool linear = false; // the models' frame holds linear light (the new renderer's path)

    // The stage's pipelines (made with the renderer).
    WGPUBindGroupLayout stage_layout = nullptr, cast_layout = nullptr, present_layout = nullptr;
    WGPURenderPipeline back_pipeline = nullptr, stage_pipeline = nullptr, cast_pipeline = nullptr, mark_pipeline = nullptr, present_pipeline = nullptr;
    WGPUSampler shadow_sampler = nullptr;
    Texture no_over, no_marks; // one texel each: a picture with neither

    // The train.
    editor::ConsistScene scene;
    bool scene_set = false;
    std::map<std::string, ConsistCarLook> looks; // by "folder/name.ext", lower case
    std::map<std::string, std::string> companions; // set_companions, by the paths' keys
    core::VirtualPath route; // the project's built one
    struct Car {
        ConsistCarLook* look = nullptr;
        std::vector<core::VirtualPath> freight; // the consist's objects on it
        std::vector<glm::vec3> freight_at;
        bool own_freight = true;
    };
    std::vector<Car> cars;
    // The car editor's car's cab (or salon), as the game reads it: its
    // model's place, its nodes at rest. Read aside when it is first shown.
    struct Cab {
        std::shared_ptr<const core::Vfs> files; // read by the view while it is there
        std::unique_ptr<CabView> view;
    };
    Cab cab;
    std::future<Cab> cab_load;
    bool cab_asked = false;
    WGPUBuffer track_buffer = nullptr;
    std::uint32_t track_vertices = 0;
    float track_length = -1.0f;
    // The library's models made (ModelLibrary::changes) when the cars were
    // last fitted to theirs.
    std::uint64_t fitted_made = 0;

    // What the cars are drawn from, as it was when read (consist_file_stamp):
    // by a path's key; `look`: the car file's key among `looks`; `part`:
    // what a model is made of beside its shape (a texture, a place one is
    // looked for in).
    struct Stamp {
        core::VirtualPath path;
        std::string stamp;
        std::string look;
        bool part = false;
    };
    std::map<std::string, Stamp> stamps;

    // Models on the way; those of a train let go meanwhile (ended, dropped).
    std::map<std::string, std::future<renderer::StreamedModelAsset>> loads;
    std::vector<std::future<renderer::StreamedModelAsset>> orphans;
    std::vector<std::future<Cab>> cab_orphans;
    std::set<std::string> asked, failed;
    // The models asked for: when a car of the train last had each.
    struct Held {
        core::VirtualPath path;
        std::chrono::steady_clock::time_point used;
    };
    std::map<std::string, Held> held;

    struct View {
        editor::ConsistViewAsk ask;
        std::vector<std::size_t> chosen;
        bool wanted = false; // asked for since the last draw()
        std::chrono::steady_clock::time_point asked_at{}, drawn_at{};
        std::uint64_t drawn = 0; // what its picture shows (a hash); 0: nothing
        std::uint32_t width = 0, height = 0;
        std::uint32_t oversample = 1; // the frame's pixels a pixel's side of the picture
        Texture colour, hdr, msaa, depth, key_map, top_map;
        // The car editor's: the frame seen through the first, the outlined's ids.
        Texture over, marked, marked_depth;
        WGPUBuffer stage_buffer = nullptr, key_buffer = nullptr, top_buffer = nullptr, box_buffer = nullptr, present_buffer = nullptr;
        WGPUBuffer mark_buffer = nullptr, mark_box = nullptr;
        std::uint64_t box_capacity = 0;
        WGPUBindGroup stage_group = nullptr, key_group = nullptr, top_group = nullptr, mark_group = nullptr, present_group = nullptr;
        // The car editor's ask, its lists kept (ask.car is null).
        editor::CarViewAsk car;
        std::vector<std::int32_t> gear, outlined;
        glm::mat4 view_projection{1.0f};
        glm::vec3 eye{};

        // All but `colour`, the picture ImGui was given (Impl::release_view retires it).
        void release_all() {
            for (auto* texture : {&hdr, &msaa, &depth, &key_map, &top_map, &over, &marked, &marked_depth}) texture->release();
            for (auto* buffer : {&stage_buffer, &key_buffer, &top_buffer, &box_buffer, &present_buffer, &mark_buffer, &mark_box}) viewer::release(*buffer);
            for (auto* group : {&stage_group, &key_group, &top_group, &mark_group, &present_group}) viewer::release(*group);
            width = height = 0;
            box_capacity = 0;
            drawn = 0;
        }
        [[nodiscard]] std::uint64_t bytes() const {
            return colour.bytes + hdr.bytes + msaa.bytes + depth.bytes + key_map.bytes + top_map.bytes + over.bytes + marked.bytes + marked_depth.bytes + box_capacity
                   + 3 * sizeof(StageUniform);
        }
    };
    std::array<View, 3> views; // by ConsistViewAsk::Kind
    // Pictures ImGui was given, let go since: released two frames on (a
    // frame's windows are drawn after they were built: a picture let go
    // while they were being built is still in that frame's lists).
    std::vector<std::pair<Texture, std::uint64_t>> retired;
    std::uint64_t frame = 0;
    int waiting = 0; // the cars' models still on the way, as of the last draw()
    float draw_ms = 0.0f, redraw_ms = 0.0f;
    std::uint64_t redraws = 0; // the frames a picture was drawn anew in
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();

    ~Impl() {
        let_go();
        drop_retired(true);
        for (auto& load : orphans)
            if (load.valid()) load.wait();
        for (auto& load : cab_orphans)
            if (load.valid()) load.wait();
    }

    void retire(Texture& texture) {
        if (texture.view || texture.texture) retired.emplace_back(texture, frame);
        texture = {};
    }
    void drop_retired(const bool all) {
        if (retired.empty()) return;
        std::vector<std::pair<Texture, std::uint64_t>> still;
        for (auto& [texture, since] : retired) {
            if (!all && since + 2 > frame) still.emplace_back(texture, since);
            else texture.release();
        }
        retired = std::move(still);
    }
    void release_view(View& view) {
        retire(view.colour);
        view.release_all();
    }

    // The loads let go that have ended: their models dropped.
    void drop_orphans() {
        const auto ended = [](auto& load) { return !load.valid() || load.wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
        std::erase_if(orphans, ended);
        std::erase_if(cab_orphans, ended);
    }

    void drop_cab() {
        cab.view.reset();
        cab.files.reset();
        if (cab_load.valid()) cab_orphans.push_back(std::move(cab_load));
        cab_load = {};
        cab_asked = false;
    }

    void let_go() {
        // The loads still running end by themselves (the window is not held).
        for (auto& [key, load] : loads)
            if (load.valid()) orphans.push_back(std::move(load));
        loads.clear();
        drop_orphans();
        asked.clear();
        failed.clear();
        held.clear();
        stamps.clear();
        for (auto& view : views) release_view(view);
        viewer::release(track_buffer);
        track_vertices = 0;
        track_length = -1.0f;
        cars.clear();
        drop_cab();
        looks.clear();
        fitted_made = 0;
        scene = {};
        scene_set = false;
        if (library) library->clear();
        library.reset();
        if (renderer) {
            // The models' buffers and textures go with the renderer.
            const auto queue = wgpuDeviceGetQueue(device);
            renderer->frame_submitted(queue);
            if (queue) wgpuQueueRelease(queue);
            renderer->collect_retired();
        }
        renderer.reset();
        no_over.release();
        no_marks.release();
        for (auto* pipeline : {&back_pipeline, &stage_pipeline, &cast_pipeline, &mark_pipeline, &present_pipeline}) {
            if (*pipeline) wgpuRenderPipelineRelease(*pipeline);
            *pipeline = nullptr;
        }
        for (auto* layout : {&stage_layout, &cast_layout, &present_layout}) {
            if (*layout) wgpuBindGroupLayoutRelease(*layout);
            *layout = nullptr;
        }
        if (shadow_sampler) wgpuSamplerRelease(shadow_sampler);
        shadow_sampler = nullptr;
    }

    [[nodiscard]] bool ready() const {
        return renderer && renderer->ready() && stage_pipeline && cast_pipeline && mark_pipeline && present_pipeline && back_pipeline && no_over.view && no_marks.view;
    }

    // The renderer of its own and the stage's pipelines, the first time a
    // picture is asked for (and again after close()).
    void make() {
        const auto begun = std::chrono::steady_clock::now();
        samples = (std::max)(renderer::render_sample_count(), std::uint32_t{1});
        oversample = samples >= 4 ? 1 : 2;
        renderer = std::make_unique<renderer::ModelRenderer>(device, renderer::hdr_format);
        if (!renderer->ready()) return;
        // The light's maps are drawn on the RTS path too.
        renderer->set_cover(true);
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
        const std::array<WGPUVertexAttribute, 3> attributes{{
            {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(StageVertex, position), .shaderLocation = 0},
            {.format = WGPUVertexFormat_Float32x3, .offset = offsetof(StageVertex, normal), .shaderLocation = 1},
            {.format = WGPUVertexFormat_Float32x4, .offset = offsetof(StageVertex, colour), .shaderLocation = 2},
        }};
        const WGPUVertexBufferLayout vertices{
            .stepMode = WGPUVertexStepMode_Vertex, .arrayStride = sizeof(StageVertex), .attributeCount = attributes.size(), .attributes = attributes.data()};
        const WGPUVertexBufferLayout positions{
            .stepMode = WGPUVertexStepMode_Vertex, .arrayStride = sizeof(StageVertex), .attributeCount = 1, .attributes = attributes.data()};

        // The stage: the backdrop behind everything, then the floor, the track, the stand-ins.
        {
            std::array<WGPUBindGroupLayoutEntry, 4> entries{};
            entries[0].binding = 0;
            entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
            entries[0].buffer.type = WGPUBufferBindingType_Uniform;
            entries[0].buffer.minBindingSize = sizeof(StageUniform);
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
            stage_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
            const auto layout = layout_of(stage_layout);
            const auto shader = shader_of(stage_shader);
            const WGPUColorTargetState target{.format = renderer::hdr_format, .writeMask = WGPUColorWriteMask_All};
            const auto pipeline_of = [&](const bool backdrop) {
                const WGPUDepthStencilState depth{
                    .format = renderer::depth_format,
                    .depthWriteEnabled = backdrop ? WGPUOptionalBool_False : WGPUOptionalBool_True,
                    .depthCompare = backdrop ? WGPUCompareFunction_Always : renderer::depth_nearer_or_equal,
                    .stencilFront = keep,
                    .stencilBack = keep,
                    .stencilReadMask = ~0u,
                    .stencilWriteMask = ~0u,
                };
                const WGPUFragmentState fragment{
                    .module = shader, .entryPoint = wgsl_name(backdrop ? "fs_back" : "fs_stage"), .targetCount = 1, .targets = &target};
                const WGPURenderPipelineDescriptor pipeline{
                    .layout = layout,
                    .vertex = {.module = shader,
                               .entryPoint = wgsl_name(backdrop ? "vs_back" : "vs_stage"),
                               .bufferCount = backdrop ? 0u : 1u,
                               .buffers = backdrop ? nullptr : &vertices},
                    .primitive = {.topology = WGPUPrimitiveTopology_TriangleList, .frontFace = WGPUFrontFace_CW, .cullMode = WGPUCullMode_None},
                    .depthStencil = &depth,
                    .multisample = {.count = samples, .mask = ~0u},
                    .fragment = &fragment,
                };
                return wgpuDeviceCreateRenderPipeline(device, &pipeline);
            };
            if (shader && layout) {
                back_pipeline = pipeline_of(true);
                stage_pipeline = pipeline_of(false);
            }
            if (shader) wgpuShaderModuleRelease(shader);
            if (layout) wgpuPipelineLayoutRelease(layout);
        }
        // The stand-ins into the light's maps: ordinary depth, biased as the models' are.
        {
            WGPUBindGroupLayoutEntry entry{};
            entry.binding = 0;
            entry.visibility = WGPUShaderStage_Vertex;
            entry.buffer.type = WGPUBufferBindingType_Uniform;
            entry.buffer.minBindingSize = sizeof(glm::mat4);
            const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = 1, .entries = &entry};
            cast_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
            const auto layout = layout_of(cast_layout);
            const auto shader = shader_of(cast_shader);
            const WGPUDepthStencilState depth{
                .format = renderer::depth_format,
                .depthWriteEnabled = WGPUOptionalBool_True,
                .depthCompare = WGPUCompareFunction_LessEqual,
                .stencilFront = keep,
                .stencilBack = keep,
                .stencilReadMask = ~0u,
                .stencilWriteMask = ~0u,
                .depthBias = 2,
                .depthBiasSlopeScale = 2.0f,
            };
            const WGPURenderPipelineDescriptor pipeline{
                .layout = layout,
                .vertex = {.module = shader, .entryPoint = wgsl_name("vs_cast"), .bufferCount = 1, .buffers = &positions},
                .primitive = {.topology = WGPUPrimitiveTopology_TriangleList, .frontFace = WGPUFrontFace_CW, .cullMode = WGPUCullMode_None},
                .depthStencil = &depth,
                .multisample = {.count = 1, .mask = ~0u},
            };
            if (shader && layout) cast_pipeline = wgpuDeviceCreateRenderPipeline(device, &pipeline);
            if (shader) wgpuShaderModuleRelease(shader);
            if (layout) wgpuPipelineLayoutRelease(layout);
        }
        // An outlined box among the outlined's ids, whatever stands before it.
        {
            const auto layout = layout_of(cast_layout);
            const auto shader = shader_of(mark_shader);
            const WGPUColorTargetState target{.format = renderer::pick_format, .writeMask = WGPUColorWriteMask_All};
            const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name("fs_mark"), .targetCount = 1, .targets = &target};
            const WGPUDepthStencilState depth{
                .format = renderer::depth_format,
                .depthWriteEnabled = WGPUOptionalBool_False,
                .depthCompare = WGPUCompareFunction_Always,
                .stencilFront = keep,
                .stencilBack = keep,
                .stencilReadMask = ~0u,
                .stencilWriteMask = ~0u,
            };
            const WGPURenderPipelineDescriptor pipeline{
                .layout = layout,
                .vertex = {.module = shader, .entryPoint = wgsl_name("vs_mark"), .bufferCount = 1, .buffers = &positions},
                .primitive = {.topology = WGPUPrimitiveTopology_TriangleList, .frontFace = WGPUFrontFace_CW, .cullMode = WGPUCullMode_None},
                .depthStencil = &depth,
                .multisample = {.count = 1, .mask = ~0u},
                .fragment = &fragment,
            };
            if (shader && layout) mark_pipeline = wgpuDeviceCreateRenderPipeline(device, &pipeline);
            if (shader) wgpuShaderModuleRelease(shader);
            if (layout) wgpuPipelineLayoutRelease(layout);
            no_over = make_texture(device, 1, 1, renderer::hdr_format, WGPUTextureUsage_TextureBinding, 1, 8);
            no_marks = make_texture(device, 1, 1, renderer::pick_format, WGPUTextureUsage_TextureBinding, 1, 4);
        }
        // The frame to the picture.
        {
            std::array<WGPUBindGroupLayoutEntry, 4> entries{};
            entries[0].binding = 0;
            entries[0].visibility = WGPUShaderStage_Fragment;
            entries[0].buffer.type = WGPUBufferBindingType_Uniform;
            entries[0].buffer.minBindingSize = 2 * sizeof(glm::vec4);
            for (std::uint32_t k = 1; k <= 3; ++k) {
                entries[k].binding = k;
                entries[k].visibility = WGPUShaderStage_Fragment;
                entries[k].texture.sampleType = k == 3 ? WGPUTextureSampleType_Uint : WGPUTextureSampleType_Float;
                entries[k].texture.viewDimension = WGPUTextureViewDimension_2D;
            }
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
        std::cout << trf("consist pictures: their renderer made in %.0f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count())
                  << std::endl;
    }

    // The game's files changed (another route, a reload): everything read
    // from them again.
    void set_vfs(std::shared_ptr<const core::Vfs> files) {
        const auto generation = files ? files->generation() : 0;
        if (files == vfs && generation == vfs_generation) return;
        if (files == vfs && renderer) {
            // The same files published anew (a hot reload, or the watcher's
            // look round every few minutes): what changed is read again,
            // the rest stays as it is drawn.
            vfs_generation = generation;
            look_again();
            return;
        }
        let_go();
        vfs = std::move(files);
        vfs_generation = generation;
    }

    void note(const core::VirtualPath& path, const std::string& look = {}) {
        if (path.empty() || stamps.contains(path.key())) return;
        stamps.emplace(path.key(), Stamp{.path = path, .stamp = consist_file_stamp(*vfs, path), .look = look});
    }

    // What a model is made of (ModelLibrary's dependencies: its textures
    // and the places they are looked for in): it is made again when one of
    // them changes, a texture repainted or put there.
    void note_made_of(const std::vector<std::string>& keys) {
        for (const auto& key : keys) {
            if (stamps.contains(key)) continue;
            if (const auto path = core::VirtualPath::parse(key)) stamps.emplace(key, Stamp{.path = *path, .stamp = consist_file_stamp(*vfs, *path), .part = true});
        }
    }

    // The files changed since they were read: a car's file has its look
    // read again, a model's shape (or its .sd) has the model made again.
    void look_again() {
        std::vector<core::VirtualPath> changed;
        std::set<std::string> again; // the looks to read again
        for (auto& [key, entry] : stamps) {
            auto now = consist_file_stamp(*vfs, entry.path);
            if (now == entry.stamp) continue;
            entry.stamp = std::move(now);
            if (!entry.look.empty()) {
                again.insert(entry.look);
                continue;
            }
            changed.push_back(entry.path);
            // One that could not be read is tried again.
            asked.erase(key);
            failed.erase(key);
        }
        // A changed shape's (or .sd's) cars too: what the .sd says of their parts.
        for (const auto& path : changed) {
            auto shape = path.key();
            if (shape.ends_with(".sd")) shape.pop_back();
            for (const auto& [key, look] : looks)
                if (look.shape.key() == shape || look.own_freight.key() == shape || std::any_of(look.attached.begin(), look.attached.end(), [&](const auto& path) { return path.key() == shape; })) again.insert(key);
        }
        // A model put there after its car was read: that car's look too.
        for (const auto& [key, look] : looks)
            if (look.read && look.shape.str().empty() && !look.named.str().empty() && vfs->exists(look.named)) again.insert(key);
        for (const auto& [key, look] : looks)
            for (std::size_t i = 0; i < look.attached.size(); ++i)
                if (look.attached[i].empty() && !assets::car_model_path(*vfs, key.substr(0, key.rfind('/')), look.definition.attached[i].model, route).empty()) again.insert(key);
        if (!again.empty()) {
            // The looks are held by pointers: the cars set again from the scene.
            for (const auto& key : again) looks.erase(key);
            cars.clear();
            scene_set = false;
        }
        if (!changed.empty() && library) library->notify_changes(changed);
        if (!changed.empty() || !again.empty())
            for (auto& view : views) view.drawn = 0;
    }

    void set_scene(const editor::ConsistScene& now) {
        scene = now;
        scene_set = true;
        cars.clear();
        drop_cab();
        cars.reserve(scene.cars.size());
        for (const auto& placed : scene.cars) {
            Car car;
            if (!placed.name.empty()) {
                const auto key = lower(placed.folder + "/" + placed.name + (placed.engine ? ".eng" : ".wag"));
                auto it = looks.find(key);
                if (it == looks.end()) {
                    const auto companion = companions.find(formats::wagon_override_path(placed.folder, placed.name, placed.engine).key());
                    it = looks.emplace(key, consist_read_look(*vfs, placed.folder, placed.name, placed.engine,
                                                              companion != companions.end() ? &companion->second : nullptr, route))
                             .first;
                    note(formats::wagon_path(placed.folder, placed.name, placed.engine), key);
                }
                car.look = &it->second;
                for (const auto& freight : placed.freight) {
                    car.freight.push_back(assets::freight_model_path(*vfs, placed.folder, freight.shape));
                    car.freight_at.emplace_back(freight.position[0], freight.position[1], freight.position[2]);
                }
                if (placed.remove_own) {
                    const auto own = car.look->own_freight.str().empty() ? std::string() : lower(std::string(car.look->own_freight.filename()));
                    car.own_freight = !(placed.removes.empty() || lower(placed.removes) == own);
                }
            }
            cars.push_back(std::move(car));
        }
        for (auto& view : views) view.drawn = 0;
        // The track for this length (in steps of 25 m: a car added does not make it again).
        const float wanted = (std::min)(std::ceil((std::max)(scene.length, 25.0f) / 25.0f) * 25.0f, track_longest);
        if (wanted != track_length || !track_buffer) {
            const auto mesh = track_mesh(wanted);
            viewer::release(track_buffer);
            track_buffer = make_buffer(device, WGPUBufferUsage_Vertex, mesh.size() * sizeof(StageVertex));
            const auto queue = wgpuDeviceGetQueue(device);
            if (track_buffer && queue) wgpuQueueWriteBuffer(queue, track_buffer, 0, mesh.data(), mesh.size() * sizeof(StageVertex));
            if (queue) wgpuQueueRelease(queue);
            track_vertices = static_cast<std::uint32_t>(mesh.size());
            track_length = wanted;
        }
    }

    // The car editor's car's cab, read aside once it is to be seen.
    void want_cab() {
        if (cab_asked || cars.empty() || !cars.front().look || !cars.front().look->read) return;
        cab_asked = true;
        const auto& car = cars.front().look->definition;
        if (!CabView::has_room(car)) return;
        const auto& placed = scene.cars.front();
        cab_load = std::async(std::launch::async, [files = vfs, car, file = formats::wagon_path(placed.folder, placed.name, placed.engine)] {
            const core::LoadSlot load_slot;
            Cab read{.files = files};
            read.view = CabView::create(*files, car, file);
            return read;
        });
    }

    // A model asked for once; a few at a time.
    void want(const core::VirtualPath& path) {
        if (path.str().empty() || library->find(path) || library->pending(path)) return;
        if (loads.size() >= loads_at_once || !asked.insert(path.key()).second) return;
        held[path.key()] = {path, std::chrono::steady_clock::now()};
        note(path);
        if (path.str().ends_with(".s") || path.str().ends_with(".S"))
            if (const auto description = core::VirtualPath::parse(path.str() + "d")) note(*description);
        loads.emplace(path.key(), std::async(std::launch::async, [files = vfs, path] {
            const core::LoadSlot load_slot; // the loading threads' budget
            return renderer::load_model_asset(*files, path, {});
        }));
    }

    [[nodiscard]] int take_models() {
        for (auto it = loads.begin(); it != loads.end();) {
            if (!it->second.valid() || it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            auto asset = it->second.get();
            if (!asset.ok()) {
                failed.insert(it->first);
            } else {
                note_made_of(asset.dependency_keys());
                library->add(std::move(asset));
            }
            it = loads.erase(it);
        }
        library->update(2);
        // A model made again (its file changed while it was shown): the
        // cars are fitted to their models once more, not left as the old
        // one stood (its lift, its parts' nodes); what it is made of now
        // is watched.
        if (const auto made = library->changes().made; made != fitted_made) {
            fitted_made = made;
            for (auto& [key, look] : looks) look.fitted = false;
            for (const auto& [key, model] : held)
                if (const auto* now_made = library->find(model.path)) note_made_of(now_made->dependency_keys());
        }
        // The cars' models still on the way, each shape once.
        std::set<std::string> on_the_way;
        const auto now = std::chrono::steady_clock::now();
        const auto used = [&](const core::VirtualPath& path) {
            if (const auto it = held.find(path.key()); it != held.end()) it->second.used = now;
        };
        for (auto& car : cars) {
            if (!car.look || car.look->shape.str().empty()) continue;
            const auto& shape = car.look->shape;
            used(shape);
            if (car.own_freight) used(car.look->own_freight);
            for (const auto& path : car.look->attached) used(path);
            for (const auto& path : car.freight) used(path);
            if (auto* model = library->find(shape)) {
                if (!car.look->fitted) {
                    const auto bounds = model->bounds();
                    car.look->box_low = bounds.min;
                    car.look->box_high = bounds.max;
                    if (const auto* rig = model->rig()) consist_fit_look(*car.look, *rig, [&](const std::size_t node) { return model->wheel(node); });
                    car.look->fitted = true;
                }
            } else if (failed.contains(shape.key())) {
                // its stand-in stays
            } else if (loads.contains(shape.key()) || library->pending(shape)) {
                on_the_way.insert(shape.key());
            } else if (asked.contains(shape.key())) {
                failed.insert(shape.key()); // read, and no model could be made of it
            } else {
                want(shape);
                on_the_way.insert(shape.key());
            }
            if (car.own_freight) want(car.look->own_freight);
            for (const auto& path : car.look->attached) want(path);
            for (const auto& path : car.freight) want(path);
        }
        if (cab_load.valid() && cab_load.wait_for(std::chrono::seconds(0)) == std::future_status::ready) cab = cab_load.get();
        if (cab_load.valid()) on_the_way.insert("the cab");
        if (cab.view) {
            const auto& shape = cab.view->shape();
            used(shape);
            if (auto* model = library->find(shape)) {
                if (!cab.view->bound())
                    if (const auto* rig = model->rig()) cab.view->bind(*rig);
            } else if (failed.contains(shape.key())) {
                // it stays empty: the tree says why
            } else if (!loads.contains(shape.key()) && !library->pending(shape) && asked.contains(shape.key())) {
                failed.insert(shape.key());
            } else {
                want(shape);
                on_the_way.insert(shape.key());
            }
        }
        // The models no car has had for a while: let go (asked for again when a car has them).
        bool let_go_some = false;
        for (auto it = held.begin(); it != held.end();) {
            if (now - it->second.used < unused_kept || loads.contains(it->first)) {
                ++it;
                continue;
            }
            library->remove(it->second.path);
            asked.erase(it->first);
            failed.erase(it->first);
            stamps.erase(it->first);
            it = held.erase(it);
            let_go_some = true;
        }
        if (let_go_some) {
            // Only what the models still held are made of stays watched.
            std::erase_if(stamps, [](const auto& entry) { return entry.second.part; });
            for (const auto& [key, model] : held)
                if (const auto* still = library->find(model.path)) note_made_of(still->dependency_keys());
        }
        return static_cast<int>(on_the_way.size());
    }

    [[nodiscard]] bool ensure(View& view, const std::uint32_t width, const std::uint32_t height) {
        if (!view.key_map.view) {
            const auto usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
            view.key_map = make_texture(device, key_map_width, key_map_height, renderer::depth_format, usage, 1, 4);
            view.top_map = make_texture(device, top_map_width, top_map_height, renderer::depth_format, usage, 1, 4);
            view.stage_buffer = make_buffer(device, WGPUBufferUsage_Uniform, sizeof(StageUniform));
            view.key_buffer = make_buffer(device, WGPUBufferUsage_Uniform, sizeof(glm::mat4));
            view.top_buffer = make_buffer(device, WGPUBufferUsage_Uniform, sizeof(glm::mat4));
            view.present_buffer = make_buffer(device, WGPUBufferUsage_Uniform, 2 * sizeof(glm::vec4));
            view.mark_buffer = make_buffer(device, WGPUBufferUsage_Uniform, sizeof(glm::mat4));
            view.mark_box = make_buffer(device, WGPUBufferUsage_Vertex, 36 * sizeof(StageVertex));
            if (!view.key_map.view || !view.top_map.view || !view.stage_buffer || !view.key_buffer || !view.top_buffer || !view.present_buffer || !view.mark_buffer
                || !view.mark_box)
                return false;
            const std::array<WGPUBindGroupEntry, 4> entries{
                WGPUBindGroupEntry{.binding = 0, .buffer = view.stage_buffer, .offset = 0, .size = sizeof(StageUniform)},
                WGPUBindGroupEntry{.binding = 1, .textureView = view.key_map.view},
                WGPUBindGroupEntry{.binding = 2, .textureView = view.top_map.view},
                WGPUBindGroupEntry{.binding = 3, .sampler = shadow_sampler},
            };
            const WGPUBindGroupDescriptor descriptor{.layout = stage_layout, .entryCount = entries.size(), .entries = entries.data()};
            view.stage_group = wgpuDeviceCreateBindGroup(device, &descriptor);
            for (const auto& [buffer, group] : {std::pair{view.key_buffer, &view.key_group}, std::pair{view.top_buffer, &view.top_group}, std::pair{view.mark_buffer, &view.mark_group}}) {
                const WGPUBindGroupEntry entry{.binding = 0, .buffer = buffer, .offset = 0, .size = sizeof(glm::mat4)};
                const WGPUBindGroupDescriptor cast{.layout = cast_layout, .entryCount = 1, .entries = &entry};
                *group = wgpuDeviceCreateBindGroup(device, &cast);
            }
        }
        if (view.width == width && view.height == height && view.colour.view) return true;
        retire(view.colour);
        release_frame(view);
        view.colour = make_texture(device, width, height, WGPUTextureFormat_RGBA8Unorm,
                                   WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc, 1, 4);
        view.width = width;
        view.height = height;
        view.drawn = 0;
        return view.colour.view != nullptr;
    }

    // The frame a picture is drawn in (the picture itself aside): made when
    // the picture is drawn, let go a little after its last drawing.
    void release_frame(View& view) {
        for (auto* texture : {&view.hdr, &view.msaa, &view.depth, &view.over, &view.marked, &view.marked_depth}) texture->release();
        viewer::release(view.present_group);
    }
    // `over`: with another frame seen through it; `marks`: with something outlined.
    [[nodiscard]] bool ensure_frame(View& view, const bool over = false, const bool marks = false) {
        if (view.hdr.view && view.depth.view && view.present_group && (samples <= 1 || view.msaa.view) && (!over || view.over.view) && (!marks || view.marked.view)) return true;
        release_frame(view);
        const std::uint32_t width = view.width, height = view.height;
        // Drawn larger while the card takes a frame that large.
        const bool larger = width * oversample <= most_frame_side && height * oversample <= most_frame_side &&
                            std::uint64_t{width} * height * oversample * oversample <= most_larger_pixels;
        view.oversample = larger ? oversample : 1;
        const std::uint32_t frame_width = width * view.oversample, frame_height = height * view.oversample;
        view.hdr = make_texture(device, frame_width, frame_height, renderer::hdr_format, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding, 1, 8);
        view.depth = make_texture(device, frame_width, frame_height, renderer::depth_format, WGPUTextureUsage_RenderAttachment, samples, 4);
        if (samples > 1) view.msaa = make_texture(device, frame_width, frame_height, renderer::hdr_format, WGPUTextureUsage_RenderAttachment, samples, 8);
        if (!view.hdr.view || !view.depth.view || (samples > 1 && !view.msaa.view)) return false;
        const auto drawn_and_read = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        if (over) view.over = make_texture(device, frame_width, frame_height, renderer::hdr_format, drawn_and_read, 1, 8);
        if (samples > 1) renderer::clear_new_targets(device, {view.hdr.view, over ? view.over.view : nullptr});
        if (marks) {
            view.marked = make_texture(device, frame_width, frame_height, renderer::pick_format, drawn_and_read, 1, 4);
            view.marked_depth = make_texture(device, frame_width, frame_height, renderer::depth_format, WGPUTextureUsage_RenderAttachment, 1, 4);
        }
        if ((over && !view.over.view) || (marks && (!view.marked.view || !view.marked_depth.view))) return false;
        const std::array<WGPUBindGroupEntry, 4> entries{
            WGPUBindGroupEntry{.binding = 0, .buffer = view.present_buffer, .offset = 0, .size = 2 * sizeof(glm::vec4)},
            WGPUBindGroupEntry{.binding = 1, .textureView = view.hdr.view},
            WGPUBindGroupEntry{.binding = 2, .textureView = over ? view.over.view : no_over.view},
            WGPUBindGroupEntry{.binding = 3, .textureView = marks ? view.marked.view : no_marks.view},
        };
        const WGPUBindGroupDescriptor descriptor{.layout = present_layout, .entryCount = entries.size(), .entries = entries.data()};
        view.present_group = wgpuDeviceCreateBindGroup(device, &descriptor);
        return view.present_group != nullptr;
    }

    // The eye of a picture: its view-projection (the game's mirrored x, the
    // depth reversed as the models' pipelines take it), where it is for
    // the models' distance levels, and the stretch of the train it shows
    // (metres behind the head's front end).
    struct Eye {
        glm::mat4 view_projection{1.0f};
        glm::vec3 position{};
        glm::vec3 ahead{1.0f, 0.0f, 0.0f}; // the way it looks, level
        float first = 0.0f, last = 0.0f;

        // A light that stands by the eye (key_by_eye): the way it travels.
        [[nodiscard]] glm::vec3 light(const glm::vec3& by_eye) const {
            // The picture's right (its x is the game's, mirrored).
            const glm::vec3 right{ahead.z, 0.0f, -ahead.x};
            return glm::normalize(by_eye.x * ahead + glm::vec3{0.0f, by_eye.y, 0.0f} + by_eye.z * right);
        }
    };
    [[nodiscard]] Eye eye_of(const editor::ConsistViewAsk& ask, const editor::CarViewAsk* car = nullptr) const {
        Eye eye;
        const auto mirror_x = glm::scale(glm::mat4{1.0f}, glm::vec3{-1.0f, 1.0f, 1.0f});
        const float width = static_cast<float>((std::max)(ask.width, 1)), height = static_cast<float>((std::max)(ask.height, 1));
        if (ask.kind == editor::ConsistViewAsk::Kind::side) {
            const float scale = (std::max)(ask.scale, 0.01f);
            const float shown = width / scale, tall = height / scale;
            const glm::vec3 centre{0.0f, 0.0f, -(ask.start + 0.5f * shown)};
            const glm::vec3 ahead{std::cos(side_pitch), -std::sin(side_pitch), 0.0f};
            constexpr float back = 400.0f;
            const auto view = mirror_x * glm::lookAtRH(centre - ahead * back, centre, glm::vec3{0.0f, 1.0f, 0.0f});
            const float ground = ask.ground > 0.0f ? std::clamp(ask.ground / height, 0.02f, 0.9f) : side_ground;
            eye.view_projection = glm::orthoRH_ZO(-0.5f * shown, 0.5f * shown, -ground * tall, (1.0f - ground) * tall, 2.0f * back, 1.0f) * view;
            eye.ahead = glm::vec3{1.0f, 0.0f, 0.0f};
            // As far as an eye with the game's lens sees a picture this tall.
            eye.position = centre - ahead * std::clamp(tall / 0.9f, 8.0f, 400.0f);
            eye.first = ask.start;
            eye.last = ask.start + shown;
        } else if (car && !scene.cars.empty()) {
            const auto seen = editor::car_eye(car->target, ask.yaw, ask.pitch, ask.distance);
            // The car stands lifted on the rails, its middle at its place on the track.
            const auto place = transform_of((std::min)(car->index, scene.cars.size() - 1));
            const auto from = glm::vec3{place * glm::vec4{seen.from, 1.0f}};
            const auto view = mirror_x * glm::lookAtRH(from, from + seen.ahead, glm::vec3{0.0f, 1.0f, 0.0f});
            eye.view_projection = renderer::reversed_z_perspective(seen.lens, width / height, ask.distance > 0.0f ? 0.08f : 0.03f, 2000.0f) * view;
            eye.ahead = glm::vec3{-std::sin(ask.yaw), 0.0f, -std::cos(ask.yaw)};
            eye.position = from;
            eye.first = -60.0f;
            eye.last = scene.length + 60.0f;
        } else {
            const float pitch = std::clamp(ask.pitch, -0.05f, 1.45f);
            const float distance = std::clamp(ask.distance, 3.0f, 2000.0f);
            const glm::vec3 target{0.0f, ask.target_height, -ask.target};
            const glm::vec3 from = target + distance * glm::vec3{std::cos(pitch) * std::sin(ask.yaw), std::sin(pitch), std::cos(pitch) * std::cos(ask.yaw)};
            const auto view = mirror_x * glm::lookAtRH(from, target, glm::vec3{0.0f, 1.0f, 0.0f});
            eye.view_projection = renderer::reversed_z_perspective(studio_fov, width / height, 0.2f, 4000.0f) * view;
            eye.ahead = glm::vec3{-std::sin(ask.yaw), 0.0f, -std::cos(ask.yaw)};
            eye.position = from;
            const float reach = std::clamp(distance * 4.0f, 60.0f, 600.0f);
            eye.first = ask.target - reach;
            eye.last = ask.target + reach;
        }
        return eye;
    }

    [[nodiscard]] glm::mat4 transform_of(const std::size_t index) const {
        const auto& placed = scene.cars[index];
        const float lift = cars[index].look ? cars[index].look->lift : default_lift;
        auto transform = glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, lift, -placed.centre()});
        // A turned car: its shape's front to the train's rear.
        if (placed.flipped) transform = glm::rotate(transform, pi, glm::vec3{0.0f, 1.0f, 0.0f});
        return transform;
    }

    // True: the picture was drawn anew.
    [[nodiscard]] bool draw_view(View& view, const int on_the_way) {
        const auto& ask = view.ask;
        const auto eye = eye_of(ask, ask.kind == editor::ConsistViewAsk::Kind::car ? &view.car : nullptr);
        view.view_projection = eye.view_projection;
        view.eye = eye.position;
        const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count();

        // What is shown: has anything changed?
        std::uint64_t now = 0x51ED270B1ull;
        now = mixed(now, scene.key);
        now = mixed(now, scene.cars.size());
        for (const float value : {ask.start, ask.scale, ask.ground, ask.yaw, ask.pitch, ask.distance, ask.target, ask.target_height, ask.background[0],
                                  ask.background[1], ask.background[2], ask.accent[0], ask.accent[1], ask.accent[2]})
            now = mixed(now, bits(value));
        now = mixed(now, static_cast<std::uint64_t>(ask.kind));
        for (const auto index : view.chosen) now = mixed(now, index + 1);
        const bool of_car = ask.kind == editor::ConsistViewAsk::Kind::car;
        const auto shown = of_car ? view.car.shown : editor::CarViewAsk::Shown::outside;
        const bool section = shown == editor::CarViewAsk::Shown::section, inside = shown == editor::CarViewAsk::Shown::cab;
        const bool boxed = view.car.low.x <= view.car.high.x;
        const auto its = (std::min)(view.car.index, scene.cars.empty() ? std::size_t{0} : scene.cars.size() - 1); // the car edited
        const bool outlines = of_car && (!view.outlined.empty() || boxed);
        if (of_car) {
            now = mixed(now, static_cast<std::uint64_t>(shown) + 1);
            now = mixed(now, view.car.key);
            for (const float value : {view.car.target.x, view.car.target.y, view.car.target.z, view.car.body}) now = mixed(now, bits(value));
            if (!view.car.moved.empty())
                for (const float value : {view.car.moved_at.x, view.car.moved_at.y, view.car.moved_at.z, view.car.moved_at.yaw, view.car.moved_at.pitch, view.car.moved_at.roll})
                    now = mixed(now, bits(value) + 1);
            now = mixed(now, cab.view ? (cab.view->bound() ? 2 : 1) : 0);
        }
        const auto changes = library->changes();
        now = mixed(now, changes.made);
        now = mixed(now, changes.let_go);
        now = mixed(now, failed.size());
        // While models load their stand-ins' wave moves.
        if (on_the_way > 0) now = mixed(now, frame);
        if (now == view.drawn) return false;
        if (!ensure_frame(view, section, outlines)) return false;
        view.drawn = now;
        view.drawn_at = std::chrono::steady_clock::now();

        // The stretch drawn: what the picture shows and a little more.
        const float first = (std::max)(eye.first - 30.0f, -track_beyond), last = (std::min)(eye.last + 30.0f, scene.length + track_beyond);
        const glm::vec3 box_low{-11.0f, -0.2f, -last}, box_high{11.0f, 7.6f, -first};
        const auto key_light = eye.light(key_by_eye);
        const auto cast_light = eye.light(cast_by_eye);
        const auto key = light_map(cast_light, glm::vec3{0.0f, 1.0f, 0.0f}, box_low, box_high);
        const auto top = light_map(glm::vec3{0.0f, -1.0f, 0.0f}, glm::vec3{1.0f, 0.0f, 0.0f}, box_low, box_high);

        renderer::ModelLighting lighting;
        lighting.sun_diffuse = glm::vec4{1.0f, 0.985f, 0.96f, 1.0f};
        lighting.sun_ambient = glm::vec4{0.56f, 0.58f, 0.62f, 1.0f};
        lighting.sun_direction = key_light;

        // What a frame holds: the train; of the car editor's one car its
        // body, its running gear alone, its cab, the outlined nodes alone.
        enum class What { train, gear_and_cab, cab, marked };
        Mesh boxes;
        std::vector<renderer::NodeAdjustment> adjustments;
        const auto only = [&](const renderer::RenderModel& model, const std::vector<std::int32_t>& kept) {
            const auto count = model.rig() ? model.rig()->nodes.size() : 0;
            std::vector<std::uint8_t> keep(count, 0);
            for (const auto node : kept)
                if (node >= 0 && static_cast<std::size_t>(node) < count) keep[static_cast<std::size_t>(node)] = 1;
            for (std::size_t n = 0; n < count; ++n) // what a mirror's node was parted of: with it
                if (const auto from = assets::mirror_rest_of(*model.rig(), static_cast<std::int32_t>(n)); from >= 0) keep[n] = keep[static_cast<std::size_t>(from)];
            for (std::size_t n = 0; n < count; ++n)
                if (!keep[n]) adjustments.push_back({.matrix = static_cast<std::int32_t>(n), .hidden = true});
        };
        const auto submit_cab = [&](const std::vector<std::int32_t>* kept) {
            auto* model = cab.view && cab.view->bound() ? library->find(cab.view->shape()) : nullptr;
            if (!model) return;
            adjustments.clear();
            cab.view->adjustments(nullptr, adjustments);
            if (kept) only(*model, *kept);
            renderer->submit(*model, transform_of(its) * cab.view->placement(), adjustments, {}, renderer::ObjectPass::last);
        };
        // The models on a car's points: those seen from where the picture
        // is, all of them with the body seen through; `marked`: the one.
        const auto submit_points = [&](const What what, const std::size_t i, const glm::mat4& transform, const renderer::RenderModel& model) {
            using Seen = formats::CarAttach::Shown;
            const auto& look = *cars[i].look;
            const auto& placed = scene.cars[i];
            const bool own = of_car && i == its, through = own && view.car.shown == editor::CarViewAsk::Shown::section;
            const bool head = i == 0, tail = i + 1 == scene.cars.size();
            for (std::size_t k = 0; k < look.attached.size(); ++k) {
                const auto& point = look.definition.attached[k];
                const auto key = own ? editor::attach_key(point.name) : std::string();
                if (what == What::marked ? key != view.car.in_point : !through && point.shown == (what == What::cab ? Seen::outside : Seen::inside)) continue;
                auto* one = look.attached[k].empty() ? nullptr : library->find(look.attached[k]);
                if (!one) continue;
                const auto posed = consist_adjustments(look, placed.flipped ? tail : head, placed.flipped ? head : tail);
                const auto& place = own && view.car.moved == key ? view.car.moved_at : point.place;
                const auto* rig = model.rig();
                adjustments.clear();
                if (what == What::marked) only(*one, view.outlined);
                renderer->submit(*one, transform * attach_place(place, rig, rig ? attach_node(*rig, point.node) : -1, posed), adjustments);
            }
        };
        const auto submit = [&](const What what) {
            const auto encoding = renderer::frame_encoding();
            renderer::frame_encoding() = linear ? renderer::FrameEncoding::linear : renderer::FrameEncoding::gamma;
            renderer->begin_frame({.view_projection = eye.view_projection, .camera_position = eye.position, .lighting = lighting});
            renderer->set_effects(nullptr);
            renderer->set_pick(what == What::marked);
            boxes.clear();
            for (std::size_t i = 0; i < scene.cars.size() && i < cars.size(); ++i) {
                const auto& placed = scene.cars[i];
                if (placed.rear < first || placed.front > last) continue;
                if (what == What::marked && view.car.in_cab) break;
                if (i != its && (what == What::marked || what == What::gear_and_cab || what == What::cab)) continue; // its neighbours: whole, under it
                const auto& car = cars[i];
                auto* model = car.look && !car.look->shape.str().empty() ? library->find(car.look->shape) : nullptr;
                if (!model) {
                    if (what == What::marked || what == What::cab) continue;
                    const bool loading = car.look && !car.look->shape.str().empty() && !failed.contains(car.look->shape.key());
                    const bool sized = car.look && car.look->read;
                    add_stand_in(boxes, -placed.centre(), placed.length, sized ? car.look->definition.width : 0.0f, sized ? car.look->definition.height : 0.0f,
                                 loading ? 2.0f : 3.0f);
                    continue;
                }
                const auto transform = transform_of(i);
                submit_points(what, i, transform, *model);
                if (what == What::cab || (what == What::marked && !view.car.in_point.empty())) continue;
                if (what != What::marked || !view.car.in_load) {
                    // The train's free ends: a turned car's A (its shape's front) is the train's rear end of it.
                    const bool head = i == 0, tail = i + 1 == scene.cars.size();
                    adjustments = consist_adjustments(*car.look, placed.flipped ? tail : head, placed.flipped ? head : tail);
                    if (what == What::gear_and_cab) only(*model, view.gear);
                    if (what == What::marked) only(*model, view.outlined);
                    renderer->submit(*model, transform, adjustments);
                }
                // A freight car's load is seen whole through its body.
                const auto kind = car.look->definition.kind;
                const bool for_loads = kind == formats::WagonKind::freight || kind == formats::WagonKind::tender;
                if ((what == What::gear_and_cab && !for_loads) || (what == What::marked && !view.car.in_load)) continue;
                if (car.own_freight) {
                    if (auto* freight = car.look->own_freight.str().empty() ? nullptr : library->find(car.look->own_freight)) {
                        adjustments.clear();
                        if (what == What::marked) only(*freight, view.outlined);
                        const bool moved = of_car && i == its && view.car.moved == "load";
                        const auto& place = moved ? view.car.moved_at : car.look->definition.freight_place;
                        renderer->submit(*freight, transform * editor::car_place_matrix(place), adjustments);
                    }
                }
                for (std::size_t k = 0; k < car.freight.size(); ++k) {
                    if (auto* freight = car.freight[k].str().empty() ? nullptr : library->find(car.freight[k]))
                        renderer->submit(*freight, transform * glm::translate(glm::mat4{1.0f}, car.freight_at[k]));
                }
            }
            if (what == What::cab || what == What::gear_and_cab) submit_cab(nullptr);
            else if (what == What::marked && view.car.in_cab) submit_cab(&view.outlined);
            renderer->prepare();
            renderer::frame_encoding() = encoding;
        };
        // The section: the whole car first (it casts the shadow), what is
        // left of it whole over it after.
        submit(inside ? What::cab : What::train);

        const auto queue = wgpuDeviceGetQueue(device);
        // The stage's data.
        StageUniform uniform{};
        uniform.view_projection = eye.view_projection;
        uniform.key = key.matrix;
        uniform.top = top.matrix;
        uniform.light = glm::vec4{key_light, 0.50f};
        uniform.size = glm::vec4{static_cast<float>(view.width * view.oversample), static_cast<float>(view.height * view.oversample), linear ? 1.0f : 0.0f, seconds};
        // The taps' steps, m: a soft edge to the cast shadow, a wide one from above.
        constexpr float key_step = 0.16f, top_step = 0.40f;
        uniform.key_blur = glm::vec4{key_step / key.width, key_step / key.height, 0.06f / key.depth, 0.0f};
        uniform.top_blur = glm::vec4{top_step / top.width, top_step / top.height, 0.06f / top.depth, 0.0f};
        // How deep the cast shadow and the one from above are, the light's pool on the floor, the chosen cars' glow.
        uniform.shade = glm::vec4{0.46f, 0.42f, 0.25f, 0.60f};
        // The backdrop from the window's colour: the floor lighter than it
        // (a dark theme) or a little darker (a light one), so the shadow shows.
        const glm::vec3 window{ask.background[0], ask.background[1], ask.background[2]};
        const float luma = glm::dot(window, glm::vec3{0.299f, 0.587f, 0.114f});
        const glm::vec3 ground = luma < 0.5f ? window * 1.25f + glm::vec3{0.17f, 0.175f, 0.185f} : window * 0.90f;
        uniform.floor = glm::vec4{ground, scene.length};
        uniform.back_top = glm::vec4{window, ask.kind == editor::ConsistViewAsk::Kind::side ? 5.0f : 14.0f};
        uniform.back_low = glm::vec4{glm::mix(window, ground, 0.45f), ask.kind == editor::ConsistViewAsk::Kind::side ? 30.0f : 110.0f};
        // The marks: the chosen cars, neighbours as one stretch.
        std::size_t marks = 0;
        auto chosen = view.chosen;
        std::sort(chosen.begin(), chosen.end());
        for (std::size_t k = 0; k < chosen.size() && marks < max_marks; ++k) {
            if (chosen[k] >= scene.cars.size()) continue;
            std::size_t end = k;
            while (end + 1 < chosen.size() && chosen[end + 1] == chosen[end] + 1 && chosen[end + 1] < scene.cars.size()) ++end;
            uniform.marks[marks++] = glm::vec4{-scene.cars[chosen[k]].front - 0.4f, -scene.cars[chosen[end]].rear + 0.4f, 0.0f, 0.0f};
            k = end;
        }
        uniform.accent = glm::vec4{ask.accent[0], ask.accent[1], ask.accent[2], static_cast<float>(marks)};
        wgpuQueueWriteBuffer(queue, view.stage_buffer, 0, &uniform, sizeof(uniform));
        wgpuQueueWriteBuffer(queue, view.key_buffer, 0, &key.matrix, sizeof(glm::mat4));
        wgpuQueueWriteBuffer(queue, view.top_buffer, 0, &top.matrix, sizeof(glm::mat4));
        const glm::vec4 mode[2]{{linear ? 1.0f : 0.0f, static_cast<float>(view.oversample), section ? view.car.body : 0.0f, outlines ? 1.0f : 0.0f},
                                {ask.accent[0], ask.accent[1], ask.accent[2], 0.0f}};
        wgpuQueueWriteBuffer(queue, view.present_buffer, 0, mode, sizeof(mode));
        const std::uint64_t box_bytes = boxes.size() * sizeof(StageVertex);
        if (box_bytes > view.box_capacity) {
            viewer::release(view.box_buffer);
            view.box_capacity = (std::max)(box_bytes * 2, std::uint64_t{64} * 1024);
            view.box_buffer = make_buffer(device, WGPUBufferUsage_Vertex, view.box_capacity);
        }
        if (box_bytes > 0 && view.box_buffer) wgpuQueueWriteBuffer(queue, view.box_buffer, 0, boxes.data(), box_bytes);
        const auto box_vertices = view.box_buffer ? static_cast<std::uint32_t>(boxes.size()) : 0u;

        auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
        // A frame of the renderer's is sent before its next one is made: its data are written over.
        const auto send = [&](const bool more) {
            const auto commands = renderer::finish_commands(encoder);
            if (commands) wgpuQueueSubmit(queue, 1, &commands);
            renderer->frame_submitted(queue);
            if (commands) wgpuCommandBufferRelease(commands);
            wgpuCommandEncoderRelease(encoder);
            encoder = more ? wgpuDeviceCreateCommandEncoder(device, nullptr) : nullptr;
        };
        // The light's maps: the models, then the stand-ins.
        const auto map_pass = [&](const Texture& map, const std::uint32_t slot, const glm::mat4& matrix, const WGPUBindGroup group) {
            const WGPURenderPassDepthStencilAttachment depth{
                .view = map.view,
                .depthLoadOp = WGPULoadOp_Clear,
                .depthStoreOp = WGPUStoreOp_Store,
                .depthClearValue = 1.0f,
                .depthReadOnly = false,
                .stencilLoadOp = WGPULoadOp_Undefined,
                .stencilStoreOp = WGPUStoreOp_Undefined,
                .stencilReadOnly = true,
            };
            const WGPURenderPassDescriptor descriptor{.depthStencilAttachment = &depth};
            const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            renderer->render_depth(pass, slot, matrix, renderer::DepthPassKind::shadow);
            if (box_vertices > 0) {
                wgpuRenderPassEncoderSetPipeline(pass, cast_pipeline);
                wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, view.box_buffer, 0, box_bytes);
                wgpuRenderPassEncoderDraw(pass, box_vertices, 1, 0, 0);
            }
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        };
        map_pass(view.key_map, 0, key.matrix, view.key_group);
        map_pass(view.top_map, 1, top.matrix, view.top_group);
        // The picture: the backdrop, the floor and the track, the stand-ins, the models.
        const auto picture = [&](const Texture& into) {
            const WGPURenderPassColorAttachment colour{
                .view = samples > 1 ? view.msaa.view : into.view,
                .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                .resolveTarget = samples > 1 ? into.view : nullptr,
                .loadOp = WGPULoadOp_Clear,
                .storeOp = samples > 1 ? WGPUStoreOp_Discard : WGPUStoreOp_Store,
                .clearValue = {0.0, 0.0, 0.0, 1.0},
            };
            const WGPURenderPassDepthStencilAttachment depth{
                .view = view.depth.view,
                .depthLoadOp = WGPULoadOp_Clear,
                .depthStoreOp = WGPUStoreOp_Discard,
                .depthClearValue = renderer::depth_clear_value,
                .depthReadOnly = false,
                .stencilLoadOp = WGPULoadOp_Undefined,
                .stencilStoreOp = WGPUStoreOp_Undefined,
                .stencilReadOnly = true,
            };
            const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour, .depthStencilAttachment = &depth};
            const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, view.stage_group, 0, nullptr);
            wgpuRenderPassEncoderSetPipeline(pass, back_pipeline);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuRenderPassEncoderSetPipeline(pass, stage_pipeline);
            if (track_buffer && track_vertices > 0) {
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, track_buffer, 0, static_cast<std::uint64_t>(track_vertices) * sizeof(StageVertex));
                wgpuRenderPassEncoderDraw(pass, track_vertices, 1, 0, 0);
            }
            if (box_vertices > 0) {
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, view.box_buffer, 0, box_bytes);
                wgpuRenderPassEncoderDraw(pass, box_vertices, 1, 0, 0);
            }
            renderer->render(pass);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        };
        picture(section ? view.over : view.hdr);
        if (section) {
            send(true);
            submit(What::gear_and_cab);
            picture(view.hdr);
        }
        if (outlines) {
            if (!view.outlined.empty()) {
                send(true);
                submit(What::marked);
            }
            if (boxed) {
                Mesh box;
                add_box(box, view.car.low, view.car.high, glm::vec3{1.0f}, 1.0f, true);
                const auto to_picture = eye.view_projection * transform_of(its);
                wgpuQueueWriteBuffer(queue, view.mark_box, 0, box.data(), box.size() * sizeof(StageVertex));
                wgpuQueueWriteBuffer(queue, view.mark_buffer, 0, &to_picture, sizeof(to_picture));
            }
            const WGPURenderPassColorAttachment ids{
                .view = view.marked.view, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store};
            const WGPURenderPassDepthStencilAttachment depth{
                .view = view.marked_depth.view,
                .depthLoadOp = WGPULoadOp_Clear,
                .depthStoreOp = WGPUStoreOp_Discard,
                .depthClearValue = renderer::depth_clear_value,
                .depthReadOnly = false,
                .stencilLoadOp = WGPULoadOp_Undefined,
                .stencilStoreOp = WGPUStoreOp_Undefined,
                .stencilReadOnly = true,
            };
            const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &ids, .depthStencilAttachment = &depth};
            const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            if (!view.outlined.empty()) renderer->render_depth(pass, renderer::ModelRenderer::pick_slot, eye.view_projection, renderer::DepthPassKind::pick);
            if (boxed) {
                wgpuRenderPassEncoderSetPipeline(pass, mark_pipeline);
                wgpuRenderPassEncoderSetBindGroup(pass, 0, view.mark_group, 0, nullptr);
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, view.mark_box, 0, 36 * sizeof(StageVertex));
                wgpuRenderPassEncoderDraw(pass, 36, 1, 0, 0);
            }
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
        {
            const WGPURenderPassColorAttachment colour{
                .view = view.colour.view, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store};
            const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
            const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            wgpuRenderPassEncoderSetPipeline(pass, present_pipeline);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, view.present_group, 0, nullptr);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
        send(false);
        if (queue) wgpuQueueRelease(queue);
        return true;
    }

    // The car under a point of a picture: the nearest whose box the eye's
    // ray through it meets.
    [[nodiscard]] int car_under(const View& view, const float x, const float y) const {
        if (x < 0.0f || y < 0.0f || view.width == 0 || view.height == 0 || x >= static_cast<float>(view.width) || y >= static_cast<float>(view.height)) return -1;
        const auto inverse = glm::inverse(view.view_projection);
        const glm::vec2 ndc{2.0f * x / static_cast<float>(view.width) - 1.0f, 1.0f - 2.0f * y / static_cast<float>(view.height)};
        // Reversed depth: 1 near, 0 far.
        glm::vec4 from = inverse * glm::vec4{ndc, 1.0f, 1.0f}, to = inverse * glm::vec4{ndc, 0.02f, 1.0f};
        const glm::vec3 origin = glm::vec3{from} / from.w;
        const glm::vec3 direction = glm::vec3{to} / to.w - origin;
        int best = -1;
        float nearest = 1e9f;
        for (std::size_t i = 0; i < scene.cars.size() && i < cars.size(); ++i) {
            const auto& placed = scene.cars[i];
            const auto* look = cars[i].look;
            const float half_width = look ? 0.5f * (look->box_high.x - look->box_low.x) : 0.5f * stand_in_width;
            const float height = look ? look->box_high.y + look->lift : stand_in_height;
            const glm::vec3 low{-(std::max)(half_width, 1.2f), 0.0f, -placed.rear}, high{(std::max)(half_width, 1.2f), (std::max)(height, 1.5f), -placed.front};
            float enter = 0.0f, leave = 1.0f;
            bool hit = true;
            for (int axis = 0; axis < 3 && hit; ++axis) {
                if (std::abs(direction[axis]) < 1e-9f) {
                    hit = origin[axis] >= low[axis] && origin[axis] <= high[axis];
                    continue;
                }
                float a = (low[axis] - origin[axis]) / direction[axis], b = (high[axis] - origin[axis]) / direction[axis];
                if (a > b) std::swap(a, b);
                enter = (std::max)(enter, a);
                leave = (std::min)(leave, b);
                hit = enter <= leave;
            }
            if (hit && enter < nearest) {
                nearest = enter;
                best = static_cast<int>(i);
            }
        }
        return best;
    }

    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t total = static_cast<std::uint64_t>(track_vertices) * sizeof(StageVertex);
        for (const auto& view : views) total += view.bytes();
        for (const auto& [texture, since] : retired) total += texture.bytes;
        if (renderer) {
            const auto stats = renderer->stats();
            total += stats.texture_bytes + stats.geometry_bytes;
        }
        return total;
    }
};

ConsistStudio::ConsistStudio(const WGPUDevice device) : impl_(std::make_unique<Impl>()) {
    impl_->device = device;
}

ConsistStudio::~ConsistStudio() = default;

void ConsistStudio::set_companions(const std::map<std::string, std::string>& companions, const std::string& route) {
    std::map<std::string, std::string> now;
    for (const auto& [path, bytes] : companions) now.emplace(core::fold_case(path), bytes);
    auto of_project = core::VirtualPath::parse(route).value_or(core::VirtualPath{});
    if (now == impl_->companions && of_project == impl_->route) return;
    impl_->companions = std::move(now);
    impl_->route = std::move(of_project);
    // The looks are held by pointers: the cars set again from the scene.
    impl_->looks.clear();
    impl_->cars.clear();
    impl_->scene_set = false;
}

editor::ConsistViewShown ConsistStudio::view(const editor::ConsistViewAsk& ask, std::shared_ptr<const core::Vfs> vfs) {
    auto& impl = *impl_;
    editor::ConsistViewShown shown;
    if (!vfs || !ask.scene || ask.width < 8 || ask.height < 8) return shown;
    impl.set_vfs(std::move(vfs));
    if (!impl.renderer || impl.samples != (std::max)(renderer::render_sample_count(), std::uint32_t{1})) {
        impl.let_go();
        impl.make();
    }
    if (!impl.ready()) return shown;
    // Another train: the consist changed, or what a car's file says did.
    if (!impl.scene_set || impl.scene.key != ask.scene->key || impl.scene.cars.size() != ask.scene->cars.size()) impl.set_scene(*ask.scene);
    auto& view = impl.views[static_cast<std::size_t>(ask.kind)];
    const auto width = static_cast<std::uint32_t>((std::min)(ask.width, 8192)), height = static_cast<std::uint32_t>((std::min)(ask.height, 4096));
    if (!impl.ensure(view, width, height)) return shown;
    view.ask = ask;
    view.ask.scene = nullptr;
    view.chosen.assign(ask.chosen.begin(), ask.chosen.end());
    view.ask.chosen = {};
    if (ask.kind == editor::ConsistViewAsk::Kind::car) {
        view.car = ask.car ? *ask.car : editor::CarViewAsk{};
        view.gear.assign(view.car.gear.begin(), view.car.gear.end());
        view.outlined.assign(view.car.outlined.begin(), view.car.outlined.end());
        view.car.gear = view.car.outlined = {};
        view.ask.car = nullptr;
        // The cab, or a part of it outlined through the body.
        if (view.car.shown != editor::CarViewAsk::Shown::outside || (view.car.in_cab && !view.outlined.empty())) impl.want_cab();
    }
    view.wanted = true;
    view.asked_at = std::chrono::steady_clock::now();
    shown.texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(view.colour.view));
    shown.loading = impl.waiting;
    // The car under the pointer, by the eye this ask gives.
    if (ask.pointer_x >= 0.0f && ask.pointer_y >= 0.0f) {
        view.view_projection = impl.eye_of(ask, ask.kind == editor::ConsistViewAsk::Kind::car ? ask.car : nullptr).view_projection;
        shown.car_under = impl.car_under(view, ask.pointer_x, ask.pointer_y);
    }
    shown.memory = impl.bytes();
    shown.draw_ms = impl.draw_ms;
    shown.redraw_ms = impl.redraw_ms;
    shown.redraws = impl.redraws;
    return shown;
}

void ConsistStudio::draw() {
    auto& impl = *impl_;
    ++impl.frame;
    impl.drop_orphans();
    impl.drop_retired(false);
    if (!impl.ready() || !impl.scene_set) return;
    const auto begun = std::chrono::steady_clock::now();
    bool any = false;
    for (auto& view : impl.views) {
        any = any || view.wanted;
        // A picture not asked for in a while (its window shut, or behind
        // another's tab) lets its textures go; the models stay till close().
        if (!view.wanted && view.width != 0 && begun - view.asked_at > unasked_kept) impl.release_view(view);
        else if (view.hdr.view && begun - view.drawn_at > frame_kept) impl.release_frame(view);
    }
    if (!any) return;
    impl.waiting = impl.take_models();
    bool anew = false;
    for (auto& view : impl.views) {
        if (!std::exchange(view.wanted, false) || !view.colour.view) continue;
        anew = impl.draw_view(view, impl.waiting) || anew;
    }
    impl.renderer->collect_retired();
    impl.draw_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - begun).count();
    if (anew) impl.redraw_ms = impl.draw_ms, ++impl.redraws;
}

void ConsistStudio::close() {
    const bool held = impl_->renderer != nullptr;
    const auto before = impl_->bytes();
    impl_->let_go();
    impl_->vfs.reset();
    impl_->vfs_generation = 0;
    if (held) std::cout << trf("consist pictures: let go, %.0f MB of the card", static_cast<double>(before) / (1024.0 * 1024.0)) << std::endl;
}

std::uint64_t ConsistStudio::memory() const {
    return impl_->bytes();
}

} // namespace openrts::viewer
