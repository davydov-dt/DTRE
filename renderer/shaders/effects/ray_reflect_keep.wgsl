// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The reflections by rays (effects/ray_reflect's) averaged over the frames,
// the first part of their denoiser (then effects/ray_reflect_denoise): a
// pixel takes what it had where the last frame saw its point (a train's
// where its car took it, as effects/ray_sky_keep), held within this frame's
// spread round it (SVGF's and ReBLUR's anti-lag, as the sky's), up to
// effects.reflect_frames.x frames on a rough surface, .z on a mirror: a
// mirror's reflection moves over it as the eye moves, the surface's own
// point keeps it only so long (its one ray is near enough the same way each
// frame: little to average).
//
// Written (the next frame reads it as `history`): layer 0 rgb the light, a
// its share (effects/ray_reflect; -1 none traced); layer 1 r the point's
// distance from the eye (-1 none), g the light's brightness squared
// averaged (its moment), b the frames in it, a the roughness.

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var fresh: texture_2d<f32>;
@group(0) @binding(3) var history: texture_2d_array<f32>;
@group(0) @binding(4) var kept_out: texture_storage_2d_array<rgba16float, write>;
@group(0) @binding(5) var moving_depth: texture_depth_2d;

struct MovingBox {
    to_local: mat4x4<f32>,
    to_previous: mat4x4<f32>,
    low: vec4<f32>,
    high: vec4<f32>,
};
struct MovingBoxes {
    count: u32,
    pad0: u32,
    pad1: u32,
    pad2: u32,
    boxes: array<MovingBox>,
};
@group(0) @binding(6) var<storage, read> cars: MovingBoxes;
@group(0) @binding(7) var surfaces: texture_2d<f32>;

const luma = vec3<f32>(0.2126, 0.7152, 0.0722);

// The car whose box holds `point` (its index), else -1.
fn car_of(point: vec3<f32>) -> i32 {
    let count = min(cars.count, arrayLength(&cars.boxes));
    for (var i = 0u; i < count; i = i + 1u) {
        let local = (cars.boxes[i].to_local * vec4<f32>(point, 1.0)).xyz;
        if (all(local >= cars.boxes[i].low.xyz) && all(local <= cars.boxes[i].high.xyz)) {
            return i32(i);
        }
    }
    return -1;
}

fn keep_world_of(p: vec2<i32>, size: vec2<f32>, d: f32) -> vec3<f32> {
    let uv = (vec2<f32>(p) + vec2<f32>(0.5)) / size;
    let ndc = vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let v = effects.inv_projection * ndc;
    let view_point = v.xyz / v.w;
    let r = mat3x3<f32>(effects.view[0].xyz, effects.view[1].xyz, effects.view[2].xyz);
    return transpose(r) * (view_point - effects.view[3].xyz);
}

// What the last frame had at `point`: between its four nearest pixels,
// those traced whose point was that far from its eye; weight their share.
struct Kept {
    light: vec4<f32>,
    square: f32,
    frames: f32,
    weight: f32,
};

fn kept_from(point: vec3<f32>) -> Kept {
    var k = Kept(vec4<f32>(0.0), 0.0, 0.0, 0.0);
    let clip = effects.previous_clip * vec4<f32>(point, 1.0);
    if (clip.w <= 0.0) { return k; }
    let ndc = clip.xy / clip.w;
    if (any(abs(ndc) > vec2<f32>(1.0))) { return k; }
    let size = vec2<i32>(textureDimensions(history));
    let at = vec2<f32>(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * vec2<f32>(size) - vec2<f32>(0.5);
    let corner = vec2<i32>(floor(at));
    let f = at - floor(at);
    let far = distance(point, effects.previous_eye.xyz);
    for (var t = 0; t < 4; t = t + 1) {
        let o = vec2<i32>(t & 1, t >> 1u);
        let q = corner + o;
        if (any(q < vec2<i32>(0)) || any(q >= size)) { continue; }
        let a = textureLoad(history, q, 0, 0);
        let b = textureLoad(history, q, 1, 0);
        if (a.a < 0.0 || b.r < 0.0 || b.b < 0.5 || abs(b.r - far) > 0.02 * far + 0.05) { continue; }
        let w = select(1.0 - f.x, f.x, o.x == 1) * select(1.0 - f.y, f.y, o.y == 1);
        k.light = k.light + a * w;
        k.square = k.square + b.g * w;
        k.frames = k.frames + b.b * w;
        k.weight = k.weight + w;
    }
    if (k.weight > 0.0001) {
        let inverse = 1.0 / k.weight;
        k.light = k.light * inverse;
        k.square = k.square * inverse;
        k.frames = k.frames * inverse;
    }
    return k;
}

@compute @workgroup_size(8, 8)
fn ray_reflect_keep(@builtin(global_invocation_id) id: vec3<u32>) {
    let dims = vec2<i32>(textureDimensions(fresh));
    let p = vec2<i32>(id.xy);
    if (p.x >= dims.x || p.y >= dims.y) { return; }
    let now = textureLoad(fresh, p, 0);
    if (now.a < 0.0) {
        textureStore(kept_out, p, 0, vec4<f32>(0.0, 0.0, 0.0, -1.0));
        textureStore(kept_out, p, 1, vec4<f32>(-1.0, 0.0, 0.0, 0.0));
        return;
    }
    let size = vec2<f32>(dims);
    let d = textureLoad(scene_depth, p, 0);
    let world = keep_world_of(p, size, d);
    let far = distance(world, effects.eye.xyz);
    let roughness = textureLoad(surfaces, p, 0).z;
    var kept = Kept(vec4<f32>(0.0), 0.0, 0.0, 0.0);
    if (effects.reflect.w > 0.5) {
        let md = textureLoad(moving_depth, p, 0);
        var train = false;
        if (md != 0.0 && md != 1.0) {
            train = abs(distance(keep_world_of(p, size, md), effects.eye.xyz) - far) <= 0.005 * far + 0.01;
        }
        if (train) {
            let car = car_of(world);
            if (car >= 0) {
                kept = kept_from((cars.boxes[car].to_previous * vec4<f32>(world, 1.0)).xyz);
            } else {
                kept = kept_from((effects.previous_riding * vec4<f32>(world, 1.0)).xyz);
            }
            if (kept.weight < 0.25) { kept = kept_from(world); }
        } else {
            kept = kept_from(world);
        }
    }
    let light_now = dot(now.rgb, luma);
    var light = now;
    var square = light_now * light_now;
    var frames = 1.0;
    if (kept.weight >= 0.25) {
        // This frame's spread round the pixel: 3 x 3 traced pixels 2 apart.
        var mean = vec4<f32>(0.0);
        var squares = vec4<f32>(0.0);
        var count = 0.0;
        for (var y = -1; y <= 1; y = y + 1) {
            for (var x = -1; x <= 1; x = x + 1) {
                let q = p + vec2<i32>(x, y) * 2;
                if (any(q < vec2<i32>(0)) || any(q >= dims)) { continue; }
                let v = textureLoad(fresh, q, 0);
                if (v.a < 0.0) { continue; }
                mean = mean + v;
                squares = squares + v * v;
                count = count + 1.0;
            }
        }
        mean = mean / max(count, 1.0);
        let deviation = sqrt(max(squares / max(count, 1.0) - mean * mean, vec4<f32>(0.0)));
        // Nor nearer than the pixel's own spread over the frames.
        let was = dot(kept.light.rgb, luma);
        let over_frames = sqrt(max(kept.square - was * was, 0.0));
        let colour_spread = over_frames * kept.light.rgb / max(was, 1e-5);
        let reach = max(deviation * 1.5, vec4<f32>(colour_spread * 1.5, 0.0))
                    + vec4<f32>(vec3<f32>(0.002 + 0.02 * abs(mean.rgb)), 0.02);
        let held = clamp(kept.light, mean - reach, mean + reach);
        let moved = dot(abs(held - kept.light) / reach, vec4<f32>(0.25));
        // A mirror's few frames, a rough surface's many.
        let most = mix(effects.reflect_frames.z, effects.reflect_frames.x, smoothstep(0.05, 0.4, roughness));
        frames = min(kept.frames / (1.0 + 2.0 * moved) + 1.0, max(most, 1.0));
        let share = 1.0 / frames;
        light = mix(held, now, share);
        let held_light = dot(held.rgb, luma);
        square = mix(max(kept.square + held_light * held_light - was * was, 0.0), light_now * light_now, share);
    }
    textureStore(kept_out, p, 0, light);
    textureStore(kept_out, p, 1, vec4<f32>(far, square, frames, roughness));
}
