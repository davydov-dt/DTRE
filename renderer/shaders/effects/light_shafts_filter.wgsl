// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A 9-tap Gaussian along x or y over texels at about the same distance.
fn blur(position: vec4<f32>, axis: vec2<i32>) -> vec4<f32> {
    let size = vec2<i32>(textureDimensions(input_image));
    let centre = vec2<i32>(position.xy);
    let middle = textureLoad(input_image, centre, 0);
    let d0 = middle.a;
    var sum = vec3<f32>(0.0);
    var weight = 0.0;
    for (var k = -4; k <= 4; k = k + 1) {
        let texel = clamp(centre + axis * k, vec2<i32>(0), size - vec2<i32>(1));
        let tap = textureLoad(input_image, texel, 0);
        let w = exp(-f32(k * k) / 8.0) * exp(-abs(tap.a - d0) / (0.1 * d0 + 0.2));
        sum = sum + tap.rgb * w;
        weight = weight + w;
    }
    return vec4<f32>(sum / max(weight, 1e-5), d0);
}

@fragment
fn fs_blur_x(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    return blur(position, vec2<i32>(1, 0));
}

@fragment
fn fs_blur_y(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    return blur(position, vec2<i32>(0, 1));
}
