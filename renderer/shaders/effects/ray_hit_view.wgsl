// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The surfaces the rays meet, shown (material views 11-13,
// SceneEffects::show_hits; docs/ray-tracing.md, "The surface a ray
// meets"): a ray from the eye through each pixel, what it meets as the
// light's rays read it (effects/ray_hit), drawn over the frame:
// 11 its albedo, 12 the light it gives of its own, 13 its normal (as
// 0.5 + n / 2). Magenta: not known (no entry, no texture to take it from,
// the tables full); black: nothing met. Drawn after the frame was kept,
// never kept: the light kept and the world's cells take nothing of it.

@vertex
fn vs_hits(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    let corner = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));
    return vec4<f32>(corner * 2.0 - 1.0, 0.0, 1.0);
}

// The world point (the effects' space) at uv `uv` of the screen and depth `d`.
fn hit_view_point(uv: vec2<f32>, d: f32) -> vec3<f32> {
    let ndc = vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let v = effects.inv_projection * ndc;
    let view_point = v.xyz / v.w;
    let r = mat3x3<f32>(effects.view[0].xyz, effects.view[1].xyz, effects.view[2].xyz);
    return transpose(r) * (view_point - effects.view[3].xyz);
}

@fragment
fn fs_hits(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    let size = vec2<f32>(textureDimensions(scene_depth));
    let uv = at.xy / size;
    let eye = effects.eye.xyz;
    let towards = normalize(hit_view_point(uv, 0.5) - eye);
    let meets = ray_meets(eye, towards, 4000.0, false, 0u, true, ray_mask_all);
    if (meets.at < 0.0) { return vec4<f32>(0.0, 0.0, 0.0, 1.0); }
    let surface = ray_surface(meets, towards);
    let unknown = vec4<f32>(0.5, 0.0, 0.5, 1.0);
    let view = u32(effects.views.x + 0.5);
    if (view == 13u) {
        if (surface.known.x == 0u) { return unknown; }
        return vec4<f32>(surface.normal * 0.5 + vec3<f32>(0.5), 1.0);
    }
    if (surface.known.y == 0u) { return unknown; }
    if (view == 12u) { return vec4<f32>(surface.emission, 1.0); }
    return vec4<f32>(surface.albedo, 1.0);
}
