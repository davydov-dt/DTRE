// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The camera's depth pre-pass taken to another size (SceneEffects::
// camera_depth_at): each pixel the depth of the source pixel it lies in.
// DLSS's upscaling: the rain and snow drawn over its output, at the
// window's size, against what stands in front.

struct Resample {
    scale: vec4<f32>, // xy the source's pixels per target pixel
};

@group(0) @binding(0) var<uniform> resample: Resample;
@group(0) @binding(1) var source: texture_depth_2d;

@vertex
fn vs_full(@builtin(vertex_index) v: u32) -> @builtin(position) vec4<f32> {
    let xy = vec2<f32>(f32((v << 1u) & 2u), f32(v & 2u)) * 2.0 - 1.0;
    return vec4<f32>(xy, 0.0, 1.0);
}

@fragment
fn fs_resample(@builtin(position) at: vec4<f32>) -> @builtin(frag_depth) f32 {
    let size = vec2<i32>(textureDimensions(source));
    let p = clamp(vec2<i32>(floor(at.xy * resample.scale.xy)), vec2<i32>(0), size - vec2<i32>(1));
    return textureLoad(source, p, 0);
}
