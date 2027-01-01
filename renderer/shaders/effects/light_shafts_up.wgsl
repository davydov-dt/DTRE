// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Up to the frame's size, kept over frames (renderer/src/light_shafts.cpp).
@group(0) @binding(3) var history_image: texture_2d<f32>;   // the last frame's result
@group(0) @binding(4) var motion_image: texture_2d<f32>;    // MotionVectors: xy to where the pixel was (uv)
@group(0) @binding(5) var history_sampler: sampler;

// The four half-size texels round the pixel, bilinearly, those at about its
// distance (a tree's edge against the sky keeps its own). Then the last
// frame's result where the pixel was, held within the four texels' light,
// takes history.y of it: the TAA's jitter moves a wire or a railing by a
// part of a pixel each frame and the half-size texels under it change, and
// the shafts are added after the AA (tone_map.wgsl), so without a history
// of their own they flickered (2026-12-20, "the ripple goes away with the
// light shafts off"). Within the four texels' light a moved object leaves
// no trail.
@fragment
fn fs_up(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    let pixel = vec2<i32>(position.xy);
    let d = distance_at(pixel);
    let half_size = vec2<i32>(textureDimensions(input_image));
    let at = position.xy * 0.5 - vec2<f32>(0.5);
    let origin = vec2<i32>(floor(at));
    let f = at - floor(at);
    var sum = vec3<f32>(0.0);
    var weight = 0.0;
    var closest = vec3<f32>(0.0);
    var closest_gap = 1.0e9;
    var low = vec3<f32>(1.0e9);
    var high = vec3<f32>(0.0);
    for (var k = 0; k < 4; k = k + 1) {
        let offset = vec2<i32>(k & 1, k >> 1);
        let texel = clamp(origin + offset, vec2<i32>(0), half_size - vec2<i32>(1));
        let tap = textureLoad(input_image, texel, 0);
        let bilinear = select(1.0 - f.x, f.x, offset.x == 1) * select(1.0 - f.y, f.y, offset.y == 1);
        let gap = abs(tap.a - d);
        let w = bilinear * exp(-gap / (0.1 * d + 0.2)) + 1e-6 * bilinear;
        sum = sum + tap.rgb * w;
        weight = weight + w;
        low = min(low, tap.rgb);
        high = max(high, tap.rgb);
        if (gap < closest_gap) {
            closest_gap = gap;
            closest = tap.rgb;
        }
    }
    let now = select(sum / max(weight, 1e-6), closest, weight < 1e-3);
    if (shafts.history.x < 0.5) { return vec4<f32>(now, 1.0); }
    let was_at = position.xy / shafts.sizes.zw + textureLoad(motion_image, pixel, 0).xy;
    if (any(was_at < vec2<f32>(0.0)) || any(was_at > vec2<f32>(1.0))) { return vec4<f32>(now, 1.0); }
    let past = textureSampleLevel(history_image, history_sampler, was_at, 0.0).rgb;
    let kept = clamp(past, min(low, now), max(high, now));
    return vec4<f32>(mix(now, kept, shafts.history.y), 1.0);
}
