// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The sky and the light thrown back by rays (effects/ray_sky), each pixel's
// two ways:
// - its box's: summed over the 5 x 5 pixels round it on the same surface (as
//   effects/ray_shadow_blur: a neighbour's depth where the pixel's plane has
//   it, and its normal the pixel's), so the 25 directions a block has make
//   one value: smooth, but some ten of the frame's pixels wide;
// - its own rays' alone: grainy, but what a thing touches is its own.
// The frames averaged (effects/ray_sky_keep) take the pixel's own; the box's
// starts them and shows what changed (2026-12-25: averaged over the frames
// too, the box wiped off the shade between the sleepers, under a platform's
// edge and at a post's foot, and ran one side's light onto the other round
// an edge).
//
// Written:
//   layer 0: g the sky seen, the box's; r, b, a the light thrown back, the
//     pixel's own;
//   layer 1: rgb the light thrown back, the box's; a the sky seen, the
//     pixel's own (-1 less it: a thin thing, its box under 9 pixels).
// The light thrown back, as the albedo takes it: the rays that met something,
// by the light of those the last frame saw; the rays down's less the ground's
// light the main pass's sky light has for them (its probe's ground: the sky
// seen hides the sky's part of that light alone, effects_sky_seen_facing),
// over all the rays.

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var sky_raw: texture_2d<f32>;
@group(0) @binding(3) var both: texture_storage_2d_array<rgba16float, write>;
@group(0) @binding(4) var guide: texture_2d<f32>;
@group(0) @binding(5) var thrown_up: texture_2d<f32>;
@group(0) @binding(6) var thrown_down: texture_2d<f32>;
@group(0) @binding(7) var sky_cube: texture_cube<f32>;
@group(0) @binding(8) var sky_cube_sampler: sampler;

// The view depth of a pre-pass depth value.
// The rays' grid (SceneEffectSettings::ray_sky_half, effects.light.y): the
// frame's pixels, or every second one on each axis; a pixel of it stands for
// the frame's pixel at its 2 x 2 block's top left corner (the one
// effects/radiance_keep reads too).
fn sky_step() -> i32 {
    return max(i32(effects.light.y + 0.5), 1);
}
fn frame_pixel(p: vec2<i32>) -> vec2<i32> {
    return min(p * sky_step(), vec2<i32>(textureDimensions(scene_depth)) - vec2<i32>(1));
}
fn frame_size() -> vec2<f32> {
    return vec2<f32>(textureDimensions(scene_depth));
}

fn view_depth_of(d: f32) -> f32 {
    let v = effects.inv_projection * vec4<f32>(0.0, 0.0, d, 1.0);
    return abs(v.z / v.w);
}

// The workgroup's 8 x 8 pixels and 2 round them (the box's reach), read
// once into the workgroup's memory: each pixel's 25 neighbours from there,
// not 125 reads of the textures a pixel (2026-12-23: the blur was 0.8 ms of
// the sky's 2.1 at 1440p). A place off the frame holds the nearest pixel's
// (the slope's neighbours as min/max had them; the box skips those).
const blur_side = 12;
var<workgroup> blur_depth: array<f32, 144>;
var<workgroup> blur_normal: array<vec3<f32>, 144>;
var<workgroup> blur_sky: array<vec4<f32>, 144>;
var<workgroup> blur_up: array<vec4<f32>, 144>;
var<workgroup> blur_down: array<vec4<f32>, 144>;

@compute @workgroup_size(8, 8)
fn ray_sky_blur(@builtin(global_invocation_id) id: vec3<u32>, @builtin(local_invocation_index) index: u32,
                @builtin(workgroup_id) group: vec3<u32>) {
    let dims = vec2<i32>(textureDimensions(sky_raw));
    let origin = vec2<i32>(group.xy) * 8 - vec2<i32>(2);
    for (var k = i32(index); k < blur_side * blur_side; k = k + 64) {
        let q = clamp(origin + vec2<i32>(k % blur_side, k / blur_side), vec2<i32>(0), dims - 1);
        blur_depth[k] = view_depth_of(textureLoad(scene_depth, frame_pixel(q), 0));
        blur_normal[k] = textureLoad(guide, q, 0).xyz;
        blur_sky[k] = textureLoad(sky_raw, q, 0);
        blur_up[k] = textureLoad(thrown_up, q, 0);
        blur_down[k] = textureLoad(thrown_down, q, 0);
    }
    workgroupBarrier();
    let p = vec2<i32>(id.xy);
    if (p.x >= dims.x || p.y >= dims.y) { return; }
    let at = (p.y - origin.y) * blur_side + p.x - origin.x;
    let centre = blur_depth[at];
    let normal = blur_normal[at];
    // The plane's slope: the nearer neighbour's step on each axis; at the
    // frame's edge the side inside it.
    let right = blur_depth[at + 1] - centre;
    let left = centre - blur_depth[at - 1];
    let below = blur_depth[at + blur_side] - centre;
    let above = centre - blur_depth[at - blur_side];
    let last = dims - 1;
    let slope = vec2<f32>(select(left, right, p.x == 0 || (p.x < last.x && abs(right) < abs(left))),
                          select(above, below, p.y == 0 || (p.y < last.y && abs(below) < abs(above))));
    var sky = vec4<f32>(0.0);
    var up = vec4<f32>(0.0);
    var down = vec4<f32>(0.0);
    var pixels = 0.0;
    for (var y = -2; y <= 2; y = y + 1) {
        for (var x = -2; x <= 2; x = x + 1) {
            let q = p + vec2<i32>(x, y);
            // Off the frame: none (the edge's pixel taken again in their
            // place counted its rays three times: one that met a lit screen
            // a bright dot along the frame's edge, testers 2026-12-03).
            if (any(q < vec2<i32>(0)) || any(q >= dims)) { continue; }
            let there = at + y * blur_side + x;
            let depth = blur_depth[there];
            // Within 1% (and 2 cm) of where the plane has it: the same surface.
            let expected = centre + dot(slope, vec2<f32>(f32(q.x - p.x), f32(q.y - p.y)));
            if (abs(depth - expected) > 0.01 * centre + 0.02 && any(q != p)) { continue; }
            // Nor round an edge (a platform's top and its side).
            if (dot(blur_normal[there], normal) < 0.7 * dot(normal, normal)) { continue; }
            sky = sky + blur_sky[there];
            up = up + blur_up[there];
            down = down + blur_down[there];
            pixels = pixels + 1.0;
        }
    }
    let seen = select(1.0, sky.x / sky.y, sky.y > 0.0);
    // The rays up that met what the last frame did not see (off the
    // screen, behind something) as bright as those it saw.
    let bright_up = up.rgb / max(up.a, 1.0);
    let met_up = select(vec3<f32>(0.0), bright_up * down.a, up.a > 0.0);
    // The rays down: the light of those the last frame saw stands for the
    // rest, less the ground's (the probe's straight down, as the diffuse
    // part takes it; none without the sky's light).
    var ground = vec3<f32>(0.0);
    if (effects.sky_light.x > 0.5) {
        ground = textureSampleLevel(sky_cube, sky_cube_sampler, vec3<f32>(0.0, -1.0, 0.0), effects.sky_light.y).rgb * effects.sky_tune.x;
    }
    let bright_down = down.rgb / max(sky.z, 1.0);
    let met_down = select(vec3<f32>(0.0), (bright_down - ground) * sky.w, sky.z > 0.0);
    let count = max(effects.rays.y, 1.0);
    let rays = max(pixels * count, 1.0);
    let thrown = select(vec3<f32>(0.0), (met_up + met_down) / rays * effects.light.z, effects.light.x > 0.5);
    // The pixel's own rays. The sky seen over the rays that go up of a
    // cosine's many, (1 + n.y) / 2 of them, not over those that did: of one
    // or two, a share of its own has another mean. A surface facing down: the
    // box's. What a ray met unseen by the last frame: as bright as the box's.
    let own = blur_sky[at];
    let own_up = blur_up[at];
    let own_down = blur_down[at];
    let going_up = 0.5 + 0.5 * normal.y;
    let own_seen = select(seen, own.x / (count * max(going_up, 0.1)), going_up > 0.1 && dot(normal, normal) > 0.25);
    let own_met_up = select(vec3<f32>(0.0), own_up.rgb + bright_up * max(own_down.a - own_up.a, 0.0), up.a > 0.0);
    let own_met_down = select(vec3<f32>(0.0), own_down.rgb + bright_down * max(own.w - own.z, 0.0) - ground * own.w, sky.z > 0.0);
    let own_thrown = select(vec3<f32>(0.0), (own_met_up + own_met_down) / count * effects.light.z, effects.light.x > 0.5);
    textureStore(both, p, 0, vec4<f32>(own_thrown.r, seen, own_thrown.g, own_thrown.b));
    textureStore(both, p, 1, vec4<f32>(thrown, select(own_seen, -1.0 - own_seen, pixels < 8.5)));
}
