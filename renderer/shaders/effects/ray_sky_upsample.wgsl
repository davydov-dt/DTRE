// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The sky seen and the light thrown back by rays from their grid at half the
// frame's size (SceneEffectSettings::ray_sky_half, 2026-12-23) to the
// frame's pixels, after the denoiser's passes there: in place of its last
// pass, beside GTAO's occlusion, the two layers the main pass reads
// (common/effects_main: layer 0 r the occlusion, g the sky seen; layer 1
// the light thrown back).
//
// A grid pixel h stands for the frame's pixel h * 2 (its 2 x 2 block's top
// left; effects/ray_sky). A frame pixel takes the grid's pixels round it
// (a tent 1.5 grid pixels wide on each axis: 9 for a pixel on the grid, 4
// for one between), each as much as the pixel lies on its surface: its
// distance from that pixel's plane (the denoiser's normal, effects/ray_sky's
// guide) against the way between them, as the denoiser weighs its
// neighbours. A step off an edge, a post before a wall: none of the
// other's. A pixel on none of them (a wire, a post one pixel wide between
// the grid's pixels) takes the one whose plane it lies nearest to.
//
// In: the denoiser's last (layer 0 g the sky seen; layer 1 rgb the light
// thrown back). Out: as the full-size denoiser's last pass writes.

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var filtered: texture_2d_array<f32>;
@group(0) @binding(3) var filtered_out: texture_storage_2d_array<rgba16float, write>;
@group(0) @binding(4) var guide: texture_2d<f32>;
@group(0) @binding(5) var occlusion: texture_2d<f32>;

// The world point (the effects' space) of the frame's pixel `f` at depth `d`.
fn upsample_world_at(f: vec2<i32>, d: f32, size: vec2<f32>) -> vec3<f32> {
    let uv = (vec2<f32>(f) + vec2<f32>(0.5)) / size;
    let ndc = vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let v = effects.inv_projection * ndc;
    let view_point = v.xyz / v.w;
    let r = mat3x3<f32>(effects.view[0].xyz, effects.view[1].xyz, effects.view[2].xyz);
    return transpose(r) * (view_point - effects.view[3].xyz);
}

fn sky_pixel(d: f32) -> bool {
    return d == 0.0 || d == 1.0;
}

@compute @workgroup_size(8, 8)
fn ray_sky_upsample(@builtin(global_invocation_id) id: vec3<u32>) {
    let full = vec2<i32>(textureDimensions(scene_depth));
    let f = vec2<i32>(id.xy);
    if (f.x >= full.x || f.y >= full.y) { return; }
    let grid = vec2<i32>(textureDimensions(filtered));
    let step = max(i32(effects.light.y + 0.5), 1);
    let size = vec2<f32>(full);
    let ao = select(1.0, textureLoad(occlusion, f, 0).r, effects.flags.y != 0u);
    let d = textureLoad(scene_depth, f, 0);
    // The sky itself: seen whole, nothing thrown back (as the rays' grid has it).
    if (sky_pixel(d)) {
        textureStore(filtered_out, f, 0, vec4<f32>(ao, 1.0, 0.0, 1.0));
        textureStore(filtered_out, f, 1, vec4<f32>(0.0, 0.0, 0.0, 1.0));
        return;
    }
    let world = upsample_world_at(f, d, size);
    let far = distance(world, effects.eye.xyz);
    // A frame pixel's width in metres there.
    let pixel = far * 2.0 * abs(effects.inv_projection[1][1]) / size.y;
    // f's place on the grid: a grid pixel h at the frame pixel h * step's centre.
    let at = vec2<f32>(f) / f32(step);
    let base = vec2<i32>(floor(at));
    var seen_sum = 0.0;
    var light_sum = vec3<f32>(0.0);
    var weight = 0.0;
    var nearest = 3.4e38;
    var nearest_seen = 1.0;
    var nearest_light = vec3<f32>(0.0);
    for (var y = -1; y <= 1; y = y + 1) {
        for (var x = -1; x <= 1; x = x + 1) {
            let h = base + vec2<i32>(x, y);
            if (any(h < vec2<i32>(0)) || any(h >= grid)) { continue; }
            let span = abs(vec2<f32>(h) - at);
            let spatial = max(1.0 - span.x / 1.5, 0.0) * max(1.0 - span.y / 1.5, 0.0);
            if (spatial <= 0.0) { continue; }
            let fh = min(h * step, full - vec2<i32>(1));
            let dh = textureLoad(scene_depth, fh, 0);
            if (sky_pixel(dh)) { continue; }
            let wh = upsample_world_at(fh, dh, size);
            let nh = textureLoad(guide, h, 0).xyz;
            // Off h's plane; without its normal (past the rays' reach) the
            // distance between the points.
            var off = distance(world, wh);
            if (dot(nh, nh) > 0.25) {
                off = abs(dot(normalize(nh), world - wh));
            }
            let a = textureLoad(filtered, h, 0, 0);
            let b = textureLoad(filtered, h, 1, 0);
            if (off < nearest) {
                nearest = off;
                nearest_seen = a.g;
                nearest_light = b.rgb;
            }
            let between = pixel * max(length(vec2<f32>(fh - f)), 1.0);
            let w = spatial * exp(-off / (between + 0.001));
            seen_sum = seen_sum + a.g * w;
            light_sum = light_sum + b.rgb * w;
            weight = weight + w;
        }
    }
    var seen = nearest_seen;
    var thrown = nearest_light;
    if (weight > 1e-12) {
        seen = seen_sum / weight;
        thrown = light_sum / weight;
    }
    textureStore(filtered_out, f, 0, vec4<f32>(ao, seen, 0.0, 1.0));
    textureStore(filtered_out, f, 1, vec4<f32>(thrown, 1.0));
}
