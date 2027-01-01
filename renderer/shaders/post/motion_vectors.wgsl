// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The screen's motion of every pixel since the last frame
// (renderer/motion_vectors.hpp): xy to where it was (texture coordinates),
// z 1 a train's, w 1 where there is a last frame.
struct Params {
    inverse_view_projection: mat4x4<f32>,  // this frame's clip (jittered) -> route space
    previous_view_projection: mat4x4<f32>, // the last frame's (steady) route space -> clip
    steady_view_projection: mat4x4<f32>,   // this frame's without the jitter
    train_motion: mat4x4<f32>,             // the trains' pixels: this frame's route space -> the last's
    flags: vec4<f32>,                      // x: 1 a last frame
    size: vec4<f32>,                       // width, height, 1 / width, 1 / height
};

// The trains' cars near the eye (renderer/moving_cars.hpp): a train's point
// in a car's box moved as that car did.
struct MovingBox {
    to_local: mat4x4<f32>,    // route space -> the car's own
    to_previous: mat4x4<f32>, // this frame's route space -> the last's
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

@group(0) @binding(0) var depth: texture_depth_2d;
@group(0) @binding(1) var moving: texture_depth_2d;
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var<storage, read> cars: MovingBoxes;

// The last frame's place of a train's point: its car's move, else the
// player's train's (params.train_motion).
fn train_then(place: vec4<f32>) -> vec4<f32> {
    let point = vec4<f32>(place.xyz / place.w, 1.0);
    let count = min(min(cars.count, arrayLength(&cars.boxes)), 256u);
    for (var i = 0u; i < count; i = i + 1u) {
        let local = (cars.boxes[i].to_local * point).xyz;
        if (all(local >= cars.boxes[i].low.xyz) && all(local <= cars.boxes[i].high.xyz)) {
            return cars.boxes[i].to_previous * point;
        }
    }
    return params.train_motion * place;
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    let uv = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));
    return vec4<f32>(uv * 2.0 - 1.0, 0.0, 1.0);
}

@fragment
fn fs_main(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    let p = vec2<i32>(position.xy);
    let d = textureLoad(depth, p, 0); // reversed Z: larger is nearer
    let moving_depth = textureLoad(moving, p, 0);
    let is_train = moving_depth > 0.0 && moving_depth >= d * 0.9999;
    let train = select(0.0, 1.0, is_train);
    if (params.flags.x < 0.5) {
        return vec4<f32>(0.0, 0.0, train, 0.0);
    }
    // From this frame's depth back to route space (homogeneous: the sky at
    // infinity too), then through the last frame's view; both places
    // without the jitter.
    let uv = (vec2<f32>(p) + 0.5) * params.size.zw;
    let clip = vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let place = params.inverse_view_projection * clip;
    var then_place = place;
    if (is_train) {
        then_place = train_then(place);
    }
    let before = params.previous_view_projection * then_place;
    let now = params.steady_view_projection * place;
    if (before.w <= 1e-6 || now.w <= 1e-6) {
        return vec4<f32>(0.0, 0.0, train, 0.0);
    }
    let before_ndc = before.xy / before.w;
    let now_ndc = now.xy / now.w;
    let motion = vec2<f32>(before_ndc.x - now_ndc.x, now_ndc.y - before_ndc.y) * 0.5;
    return vec4<f32>(motion, train, 1.0);
}
