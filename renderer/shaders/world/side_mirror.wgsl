// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A side mirror's glass (renderer/side_mirrors.hpp): its image, drawn from
// the eye mirrored in the reflecting plane, laid on the glass where the eye's
// ray through each pixel meets that plane (mirror_uv).
struct Mirror {
    view_projection: mat4x4<f32>,
    eye: vec4<f32>,    // w 1: the frame in linear light
    centre: vec4<f32>, // of the plane; w: the reflection's share of the glass
    normal: vec4<f32>, // the plane's
    glass: vec4<f32>,  // the way the glass looks
    // Along the image: dot(at, xyz) + w is 0..1.
    across: vec4<f32>,
    down: vec4<f32>,
};
@group(0) @binding(0) var<uniform> mirror: Mirror;
@group(0) @binding(1) var image: texture_2d<f32>;
@group(0) @binding(2) var image_sampler: sampler;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) at: vec3<f32>, // from the plane's centre
};

@vertex
fn vs_mirror(@location(0) position: vec3<f32>) -> VertexOut {
    // Over the model's own glass: a millimetre and a half ahead of it, and
    // towards the eye by as much as the depth's rounding takes.
    let to_eye = mirror.eye.xyz - position;
    let lifted = position + mirror.glass.xyz * 0.0015 + to_eye * 0.0008;
    var out: VertexOut;
    out.position = mirror.view_projection * vec4<f32>(lifted, 1.0);
    out.at = position - mirror.centre.xyz;
    return out;
}

@fragment
fn fs_mirror(input: VertexOut) -> @location(0) vec4<f32> {
    let eye = mirror.eye.xyz - mirror.centre.xyz;
    let ray = input.at - eye;
    let met = eye - ray * (dot(eye, mirror.normal.xyz) / min(dot(ray, mirror.normal.xyz), -1e-5));
    let uv = vec2<f32>(dot(met, mirror.across.xyz) + mirror.across.w, dot(met, mirror.down.xyz) + mirror.down.w);
    // The image has more pixels than the glass covers: four of its places
    // a pixel, on a turned square.
    let dx = dpdx(uv);
    let dy = dpdy(uv);
    let a = dx * 0.125 + dy * 0.375;
    let b = dx * 0.375 - dy * 0.125;
    var seen = textureSampleLevel(image, image_sampler, uv + a, 0.0).rgb;
    seen = seen + textureSampleLevel(image, image_sampler, uv - a, 0.0).rgb;
    seen = seen + textureSampleLevel(image, image_sampler, uv + b, 0.0).rgb;
    seen = seen + textureSampleLevel(image, image_sampler, uv - b, 0.0).rgb;
    // Glass over silver gives back nine tenths of the light, a little less
    // of the red.
    let back = select(vec3<f32>(0.945, 0.957, 0.955), vec3<f32>(0.883, 0.908, 0.904), mirror.eye.w > 0.5);
    return vec4<f32>(seen * 0.25 * back, mirror.centre.w);
}

// The temporal AA's mask: a third of this frame there at least.
@fragment
fn fs_mask(input: VertexOut) -> @location(0) vec4<f32> {
    return vec4<f32>(0.35 * mirror.centre.w, 0.0, 0.0, 1.0);
}
