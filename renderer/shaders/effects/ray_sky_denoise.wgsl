// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The sky seen and the light thrown back by rays, the denoiser's filter
// after their frames averaged (effects/ray_sky_keep): SVGF's edge-aware
// à-trous wavelet (Schied et al. 2017; Dammertz et al. 2010), five passes of
// a 3 x 3 kernel (1/4, 1/2, 1/4 a side) `spacing` pixels apart (1, 2, 4, 8, 16:
// some 60 pixels across in all). A neighbour counts as much as
//   - it lies on the pixel's plane: its distance from that plane against
//     the way between them on the screen (a step off an edge, a post
//     before a wall: none);
//   - its normal is the pixel's (the depth's, effects/ray_sky's guide);
//   - its value is the pixel's, within 4 of the pixel's deviation (the
//     variance, a 3 x 3 Gaussian of it): where the frames have settled the
//     value, a shade's edge stays sharp; where they have not (a pixel just
//     come into view, fewer than 4 frames: its variance from its
//     neighbours instead), it is blurred wide.
// The sky seen and the light's brightness weigh each its own value; the
// variance is filtered with the squares of the weights, as the values are.
//
// In (`first`: the frames' average, effects/ray_sky_keep's): layer 0 r the
// point's distance, g the sky seen, b its square's average, a the light's
// brightness squared's; layer 1 rgb the light thrown back, a the frames.
// Else: layer 0 g the sky seen, b its variance, a the light's; layer 1 the
// same. Out (`last`): layer 0 r the occlusion (GTAO's, 1 without it), g the
// sky seen; layer 1 rgb the light thrown back: what the main pass reads
// (common/effects_main).

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var filtered: texture_2d_array<f32>;
@group(0) @binding(3) var filtered_out: texture_storage_2d_array<rgba16float, write>;
@group(0) @binding(4) var guide: texture_2d<f32>;
@group(0) @binding(5) var occlusion: texture_2d<f32>;

override spacing: i32 = 1;
override first: bool = false;
override last: bool = false;

const luma = vec3<f32>(0.2126, 0.7152, 0.0722);

// The world point (the effects' space) of pixel `p` at depth `d`.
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

// The world point (the effects' space) of the grid's pixel `p` at depth `d`.
fn denoise_world_at(p: vec2<i32>, d: f32) -> vec3<f32> {
    let uv = (vec2<f32>(frame_pixel(p)) + vec2<f32>(0.5)) / frame_size();
    let ndc = vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let v = effects.inv_projection * ndc;
    let view_point = v.xyz / v.w;
    let r = mat3x3<f32>(effects.view[0].xyz, effects.view[1].xyz, effects.view[2].xyz);
    return transpose(r) * (view_point - effects.view[3].xyz);
}

// The variance at `q`: x the sky seen's, y the light's brightness's (from the
// moments of a frame's rays: that of the frames' average, so many times less).
fn variance_at(q: vec2<i32>) -> vec2<f32> {
    let a = textureLoad(filtered, q, 0, 0);
    if (first) {
        let b = textureLoad(filtered, q, 1, 0);
        let light = dot(b.rgb, luma);
        return max(vec2<f32>(a.b - a.g * a.g, a.a - light * light), vec2<f32>(0.0)) / max(b.a, 1.0);
    }
    return a.ba;
}

fn sky_pixel(d: f32) -> bool {
    return d == 0.0 || d == 1.0;
}

fn write_out(p: vec2<i32>, seen: f32, thrown: vec3<f32>, variance: vec2<f32>, frames: f32) {
    if (last) {
        let ao = select(1.0, textureLoad(occlusion, frame_pixel(p), 0).r, effects.flags.y != 0u);
        textureStore(filtered_out, p, 0, vec4<f32>(ao, seen, 0.0, 1.0));
        textureStore(filtered_out, p, 1, vec4<f32>(thrown, 1.0));
    } else {
        textureStore(filtered_out, p, 0, vec4<f32>(0.0, seen, variance));
        textureStore(filtered_out, p, 1, vec4<f32>(thrown, frames));
    }
}

@compute @workgroup_size(8, 8)
fn ray_sky_denoise(@builtin(global_invocation_id) id: vec3<u32>) {
    let dims = vec2<i32>(textureDimensions(filtered));
    let p = vec2<i32>(id.xy);
    if (p.x >= dims.x || p.y >= dims.y) { return; }
    let size = vec2<f32>(dims);
    let centre0 = textureLoad(filtered, p, 0, 0);
    let centre1 = textureLoad(filtered, p, 1, 0);
    let seen = centre0.g;
    let thrown = centre1.rgb;
    let frames = centre1.a;
    let d = textureLoad(scene_depth, frame_pixel(p), 0);
    let n = textureLoad(guide, p, 0).xyz;
    // The sky, past the rays' reach, or the filter off
    // (SceneEffectSettings::ray_sky_denoise: the frames' average alone): as
    // it is.
    if (sky_pixel(d) || dot(n, n) < 0.25 || effects.sky_history.w < 0.5) {
        write_out(p, seen, thrown, vec2<f32>(0.0), frames);
        return;
    }
    let world = denoise_world_at(p, d);
    let far = distance(world, effects.eye.xyz);
    // A pixel's width in metres there.
    let pixel = far * 2.0 * abs(effects.inv_projection[1][1]) / size.y;
    let light = dot(thrown, luma);

    // The variance, a 3 x 3 Gaussian of it (fewer than 4 frames: from the
    // neighbours on the pixel's surface instead).
    var variance = vec2<f32>(0.0);
    var gauss = 0.0;
    for (var y = -1; y <= 1; y = y + 1) {
        for (var x = -1; x <= 1; x = x + 1) {
            let q = clamp(p + vec2<i32>(x, y), vec2<i32>(0), dims - 1);
            let k = select(0.5, 1.0, x == 0) * select(0.5, 1.0, y == 0);
            variance = variance + variance_at(q) * k;
            gauss = gauss + k;
        }
    }
    variance = variance / gauss;
    if (first && frames < 4.0) {
        var sum = vec2<f32>(0.0);
        var square = vec2<f32>(0.0);
        var weight = 0.0;
        for (var y = -3; y <= 3; y = y + 1) {
            for (var x = -3; x <= 3; x = x + 1) {
                let q = p + vec2<i32>(x, y);
                if (any(q < vec2<i32>(0)) || any(q >= dims)) { continue; }
                let dq = textureLoad(scene_depth, frame_pixel(q), 0);
                if (sky_pixel(dq)) { continue; }
                let nq = textureLoad(guide, q, 0).xyz;
                let off_plane = abs(dot(n, denoise_world_at(q, dq) - world));
                let w = exp(-off_plane / (pixel * length(vec2<f32>(f32(x), f32(y))) + 0.001)) * pow(max(dot(n, nq), 0.0), 32.0);
                let v = vec2<f32>(textureLoad(filtered, q, 0, 0).g, dot(textureLoad(filtered, q, 1, 0).rgb, luma));
                sum = sum + v * w;
                square = square + v * v * w;
                weight = weight + w;
            }
        }
        let mean = sum / max(weight, 1e-4);
        // Fewer frames, the more of it.
        variance = max(square / max(weight, 1e-4) - mean * mean, vec2<f32>(0.0)) * (4.0 / max(frames, 1.0));
    }
    // Its first 3 frames (a fast turn, a surface just come into view):
    // three times as wide again, down to once by the 4th. The few rays'
    // grain stood out for a third of a second (testers 2026-12-06); a
    // shade's edge blurred over 3 frames is not seen, the plane's and the
    // normal's weights keep the things' own edges.
    let deviation = sqrt(variance) * mix(3.0, 1.0, clamp((frames - 1.0) / 3.0, 0.0, 1.0));

    // The 3 x 3 à-trous pass.
    var seen_sum = 0.0;
    var seen_weight = 0.0;
    var seen_variance = 0.0;
    var light_sum = vec3<f32>(0.0);
    var light_weight = 0.0;
    var light_variance = 0.0;
    // Fewer than 4 frames: the variance from the neighbours goes on.
    let own_variance = select(variance_at(p), variance, first && frames < 4.0);
    for (var y = -1; y <= 1; y = y + 1) {
        for (var x = -1; x <= 1; x = x + 1) {
            let k = select(0.25, 0.5, x == 0) * select(0.25, 0.5, y == 0);
            if (x == 0 && y == 0) {
                seen_sum = seen_sum + seen * k;
                seen_weight = seen_weight + k;
                seen_variance = seen_variance + own_variance.x * k * k;
                light_sum = light_sum + thrown * k;
                light_weight = light_weight + k;
                light_variance = light_variance + own_variance.y * k * k;
                continue;
            }
            let offset = vec2<i32>(x, y) * spacing;
            let q = p + offset;
            if (any(q < vec2<i32>(0)) || any(q >= dims)) { continue; }
            let dq = textureLoad(scene_depth, frame_pixel(q), 0);
            if (sky_pixel(dq)) { continue; }
            let nq = textureLoad(guide, q, 0).xyz;
            if (dot(nq, nq) < 0.25) { continue; }
            let off_plane = abs(dot(n, denoise_world_at(q, dq) - world));
            let geometry = k * exp(-off_plane / (pixel * length(vec2<f32>(offset)) + 0.001)) * pow(max(dot(n, nq), 0.0), 32.0);
            if (geometry < 1e-5) { continue; }
            let a = textureLoad(filtered, q, 0, 0);
            let b = textureLoad(filtered, q, 1, 0);
            let light_q = dot(b.rgb, luma);
            // variance_at(q) from the texels read (the first pass: from the
            // moments).
            let variance_q = select(a.ba, max(vec2<f32>(a.b - a.g * a.g, a.a - light_q * light_q), vec2<f32>(0.0)) / max(b.a, 1.0), first);
            let ws = geometry * exp(-abs(a.g - seen) / (4.0 * deviation.x + 0.002));
            let wl = geometry * exp(-abs(light_q - light) / (4.0 * deviation.y + 0.0005 + 0.01 * abs(light)));
            seen_sum = seen_sum + a.g * ws;
            seen_weight = seen_weight + ws;
            seen_variance = seen_variance + variance_q.x * ws * ws;
            light_sum = light_sum + b.rgb * wl;
            light_weight = light_weight + wl;
            light_variance = light_variance + variance_q.y * wl * wl;
        }
    }
    write_out(p, seen_sum / seen_weight, light_sum / light_weight,
              vec2<f32>(seen_variance / (seen_weight * seen_weight), light_variance / (light_weight * light_weight)), frames);
}
