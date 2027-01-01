// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The reflections by rays' filter (after effects/ray_reflect_keep): three
// passes of SVGF's edge-aware à-trous wavelet (Schied et al. 2017; Dammertz
// et al. 2010), a 3 x 3 kernel 1, 2 and 4 pixels apart, as the sky's
// (effects/ray_sky_denoise). A neighbour counts as much as it lies on the
// pixel's plane, its normal is the pixel's, its roughness near it and its
// light within 4 deviations of the pixel's; and the smoother the surface,
// the less: a mirror's reflection is kept sharp (its one ray is near enough
// the mirror's way), a rough one's is blurred as its lobe would.
//
// Each pass reads layer 0 (rgb the light, a its share; -1 none traced) and
// layer 1 (the first: ray_reflect_keep's distance, moment, frames,
// roughness; then r the variance, g the frames, b the roughness) and writes
// the same; the last writes layer 0 alone into the main pass's (ao_texture's
// layer 2).

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var filtered: texture_2d_array<f32>;
@group(0) @binding(3) var filtered_out: texture_storage_2d_array<rgba16float, write>;
@group(0) @binding(4) var surfaces: texture_2d<f32>;

override spacing: i32 = 1;
override first: bool = false;
override last: bool = false;

const luma = vec3<f32>(0.2126, 0.7152, 0.0722);

fn denoise_world_at(p: vec2<i32>, d: f32, size: vec2<f32>) -> vec3<f32> {
    let uv = (vec2<f32>(p) + vec2<f32>(0.5)) / size;
    let ndc = vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let v = effects.inv_projection * ndc;
    let view_point = v.xyz / v.w;
    let r = mat3x3<f32>(effects.view[0].xyz, effects.view[1].xyz, effects.view[2].xyz);
    return transpose(r) * (view_point - effects.view[3].xyz);
}

fn denoise_normal(e: vec2<f32>) -> vec3<f32> {
    var n = vec3<f32>(e, 1.0 - abs(e.x) - abs(e.y));
    let t = max(-n.z, 0.0);
    n.x = n.x + select(t, -t, n.x >= 0.0);
    n.y = n.y + select(t, -t, n.y >= 0.0);
    return normalize(n);
}

// x the variance of the light's brightness, y the frames, z the roughness.
fn stats_of(light: vec4<f32>, b: vec4<f32>) -> vec3<f32> {
    if (first) {
        let l = dot(light.rgb, luma);
        return vec3<f32>(max(b.g - l * l, 0.0), b.b, b.a);
    }
    return b.rgb;
}

fn write_out(p: vec2<i32>, light: vec4<f32>, stats: vec3<f32>) {
    textureStore(filtered_out, p, 0, light);
    if (!last) {
        textureStore(filtered_out, p, 1, vec4<f32>(stats, 0.0));
    }
}

@compute @workgroup_size(8, 8)
fn ray_reflect_denoise(@builtin(global_invocation_id) id: vec3<u32>) {
    let dims = vec2<i32>(textureDimensions(filtered));
    let p = vec2<i32>(id.xy);
    if (p.x >= dims.x || p.y >= dims.y) { return; }
    let centre = textureLoad(filtered, p, 0, 0);
    let stats = stats_of(centre, textureLoad(filtered, p, 1, 0));
    if (centre.a < 0.0) {
        write_out(p, vec4<f32>(0.0, 0.0, 0.0, -1.0), vec3<f32>(0.0));
        return;
    }
    let roughness = stats.z;
    // A mirror's: as it is.
    let blur = smoothstep(0.04, 0.3, roughness);
    let d = textureLoad(scene_depth, p, 0);
    if (blur <= 0.0 || d == 0.0 || d == 1.0) {
        write_out(p, centre, stats);
        return;
    }
    let size = vec2<f32>(dims);
    let world = denoise_world_at(p, d, size);
    let far = distance(world, effects.eye.xyz);
    let pixel = far * 2.0 * abs(effects.inv_projection[1][1]) / size.y;
    let n = denoise_normal(textureLoad(surfaces, p, 0).xy);
    let light = dot(centre.rgb, luma);
    // The variance, a 3 x 3 Gaussian of it; few frames, the wider.
    var variance = 0.0;
    var gauss = 0.0;
    for (var y = -1; y <= 1; y = y + 1) {
        for (var x = -1; x <= 1; x = x + 1) {
            let q = clamp(p + vec2<i32>(x, y), vec2<i32>(0), dims - 1);
            let v = textureLoad(filtered, q, 0, 0);
            if (v.a < 0.0) { continue; }
            let k = select(0.5, 1.0, x == 0) * select(0.5, 1.0, y == 0);
            variance = variance + stats_of(v, textureLoad(filtered, q, 1, 0)).x * k;
            gauss = gauss + k;
        }
    }
    variance = variance / max(gauss, 1e-4);
    let deviation = sqrt(variance) * mix(3.0, 1.0, clamp((stats.y - 1.0) / 3.0, 0.0, 1.0));

    var sum = centre * 0.25;
    var weight = 0.25;
    var variance_sum = stats.x * 0.0625;
    for (var y = -1; y <= 1; y = y + 1) {
        for (var x = -1; x <= 1; x = x + 1) {
            if (x == 0 && y == 0) { continue; }
            let k = select(0.25, 0.5, x == 0) * select(0.25, 0.5, y == 0) * blur;
            let offset = vec2<i32>(x, y) * spacing;
            let q = p + offset;
            if (any(q < vec2<i32>(0)) || any(q >= dims)) { continue; }
            let a = textureLoad(filtered, q, 0, 0);
            if (a.a < 0.0) { continue; }
            let dq = textureLoad(scene_depth, q, 0);
            if (dq == 0.0 || dq == 1.0) { continue; }
            let sq = textureLoad(surfaces, q, 0);
            let nq = denoise_normal(sq.xy);
            let off_plane = abs(dot(n, denoise_world_at(q, dq, size) - world));
            let geometry = k * exp(-off_plane / (pixel * length(vec2<f32>(offset)) + 0.001)) * pow(max(dot(n, nq), 0.0), 64.0)
                           * exp(-abs(sq.z - roughness) * 10.0);
            if (geometry < 1e-5) { continue; }
            let stats_q = stats_of(a, textureLoad(filtered, q, 1, 0));
            let w = geometry * exp(-abs(dot(a.rgb, luma) - light) / (4.0 * deviation + 0.0005 + 0.02 * abs(light)));
            sum = sum + a * w;
            weight = weight + w;
            variance_sum = variance_sum + stats_q.x * w * w;
        }
    }
    write_out(p, sum / weight, vec3<f32>(variance_sum / (weight * weight), stats.y, roughness));
}
