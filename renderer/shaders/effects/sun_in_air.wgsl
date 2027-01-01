// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Whether the sun reaches a point of the air: the scene's shadows and the
// clouds'. For the light shafts and the mist on the ground; after
// common/effects_struct.
@group(1) @binding(0) var<uniform> effects: Effects;
@group(1) @binding(1) var shadow_map: texture_depth_2d_array;
@group(1) @binding(2) var shadow_sampler: sampler_comparison;
@group(1) @binding(8) var cloud_shadow_map: texture_2d<f32>;
@group(1) @binding(9) var cloud_sampler: sampler;

// The clouds' shadow at a point (as effects_cloud_shadow in the models).
fn cloud_light(world: vec3<f32>) -> f32 {
    let strength = effects.cloud_sun.w;
    if (strength <= 0.0) { return effects.cloud_edge.z; }
    let sun = effects.cloud_sun.xyz;
    let d = world - effects.eye.xyz;
    let q = d.xz + sun.xz * ((effects.cloud_area.w - d.y) / max(sun.y, 0.05));
    let uv = (q - effects.cloud_area.xy) / (2.0 * effects.cloud_area.z) + vec2<f32>(0.5);
    let lit = smoothstep(effects.cloud_edge.x, effects.cloud_edge.y, textureSampleLevel(cloud_shadow_map, cloud_sampler, uv, 0.0).r);
    return effects.cloud_edge.z - strength * (1.0 - lit);
}

// Whether the sun reaches a point of the air: the cab's map where it covers
// it, else the cascade of its view depth (one filtered compare); 1 past the
// last cascade.
fn sun_reaches(p: vec3<f32>) -> f32 {
    let count = min(u32(effects.shadow.x), 4u);
    if (effects.focus_params.x > 0.0) {
        let c = effects.focus * vec4<f32>(p, 1.0);
        if (all(abs(c.xy) < vec2<f32>(1.0 - effects.focus_params.z)) && c.z >= 0.0 && c.z <= 1.0) {
            let uv = c.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
            return textureSampleCompareLevel(shadow_map, shadow_sampler, uv, u32(effects.focus_params.x) - 1u, c.z);
        }
    }
    let depth = dot(p - effects.eye.xyz, effects.forward.xyz);
    for (var i = 0u; i < count; i = i + 1u) {
        if (depth < effects.splits[i]) {
            let c = effects.cascades[i] * vec4<f32>(p, 1.0);
            let uv = c.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
            if (any(uv < vec2<f32>(0.0)) || any(uv > vec2<f32>(1.0)) || c.z > 1.0 || c.z < 0.0) { return 1.0; }
            return textureSampleCompareLevel(shadow_map, shadow_sampler, uv, i, c.z);
        }
    }
    return 1.0;
}
