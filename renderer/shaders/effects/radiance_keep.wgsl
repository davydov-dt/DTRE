// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The frame's light kept for the next one's light thrown back by rays
// (effects/ray_sky): at half the size, each texel the frame's colour (HDR,
// linear, before the tone curve) over its 2 x 2 pixels on the same surface
// as its first, and that pixel's distance from the eye (a: the next frame
// takes a texel only where what its ray met is that far; less than 0 a
// train's, the trains' own depth, `moving_depth`, has it there: what the
// car the eye rides in carries is looked for where the car took it first,
// effects/ray_sky; 0 the sky).

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var frame_colour: texture_2d<f32>;
@group(0) @binding(3) var kept: texture_storage_2d<rgba16float, write>;
@group(0) @binding(4) var moving_depth: texture_depth_2d;
// The surface's normal (effects/ray_sky's for the denoiser; 0: none): each
// texel's light also into the light kept in the world (effects.cache.x,
// effects/radiance_cache_common), its cell's face by it.
@group(0) @binding(5) var guide: texture_2d<f32>;
// With the reflections by rays (effects.reflect.x): the frame at its own
// size too, each pixel's light (capped higher: a reflection shows a bulb's
// glow) and its distance (a, as `kept`'s), for the next frame's
// reflections (effects/ray_reflect's reflect_source).
@group(0) @binding(6) var reflect_source: texture_storage_2d<rgba16float, write>;

// The world point (the effects' space) of pixel `p` and its depth `d`.
fn kept_world(p: vec2<i32>, d: f32, size: vec2<f32>) -> vec3<f32> {
    let uv = (vec2<f32>(p) + vec2<f32>(0.5)) / size;
    let v = effects.inv_projection * vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let view_point = v.xyz / v.w;
    let r = mat3x3<f32>(effects.view[0].xyz, effects.view[1].xyz, effects.view[2].xyz);
    return transpose(r) * (view_point - effects.view[3].xyz);
}

@compute @workgroup_size(8, 8)
fn radiance_keep(@builtin(global_invocation_id) id: vec3<u32>) {
    let out = vec2<i32>(id.xy);
    let half_size = vec2<i32>(textureDimensions(kept));
    if (out.x >= half_size.x || out.y >= half_size.y) { return; }
    let dims = vec2<i32>(textureDimensions(scene_depth));
    let size = vec2<f32>(dims);
    if (effects.reflect.x > 0.5) {
        for (var k = 0; k < 4; k = k + 1) {
            let q = out * 2 + vec2<i32>(k % 2, k / 2);
            if (any(q >= dims)) { continue; }
            let dq = textureLoad(scene_depth, q, 0);
            if (dq == 0.0 || dq == 1.0) {
                textureStore(reflect_source, q, vec4<f32>(0.0));
                continue;
            }
            let far_q = distance(kept_world(q, dq, size), effects.eye.xyz);
            let mq = textureLoad(moving_depth, q, 0);
            var train_q = false;
            if (mq != 0.0 && mq != 1.0) {
                train_q = abs(distance(kept_world(q, mq, size), effects.eye.xyz) - far_q) <= 0.005 * far_q + 0.01;
            }
            let c = max(textureLoad(frame_colour, q, 0).rgb, vec3<f32>(0.0));
            let peak = max(c.x, max(c.y, c.z));
            textureStore(reflect_source, q, vec4<f32>(c * min(1.0, 256.0 / max(peak, 1e-6)), select(far_q, -far_q, train_q)));
        }
    }
    let first = min(out * 2, dims - 1);
    let d = textureLoad(scene_depth, first, 0);
    // The sky: nothing a ray meets (none that far).
    if (d == 0.0 || d == 1.0) {
        textureStore(kept, out, vec4<f32>(0.0));
        return;
    }
    let world = kept_world(first, d, size);
    let far = distance(world, effects.eye.xyz);
    var sum = vec3<f32>(0.0);
    var count = 0.0;
    for (var k = 0; k < 4; k = k + 1) {
        let q = min(out * 2 + vec2<i32>(k % 2, k / 2), dims - 1);
        let dq = textureLoad(scene_depth, q, 0);
        if (dq == 0.0 || dq == 1.0) { continue; }
        if (abs(distance(kept_world(q, dq, size), effects.eye.xyz) - far) > 0.02 * far + 0.05) { continue; }
        // Not a lamp's bulb, the sun on chrome as such: a pixel's light
        // capped (a ray meeting one now and then flickered).
        let c = max(textureLoad(frame_colour, q, 0).rgb, vec3<f32>(0.0));
        let peak = max(c.x, max(c.y, c.z));
        sum = sum + c * min(1.0, 32.0 / max(peak, 1e-6));
        count = count + 1.0;
    }
    let md = textureLoad(moving_depth, first, 0);
    var train = false;
    if (md != 0.0 && md != 1.0) {
        train = abs(distance(kept_world(first, md, size), effects.eye.xyz) - far) <= 0.005 * far + 0.01;
    }
    let light = sum / max(count, 1.0);
    textureStore(kept, out, vec4<f32>(light, select(far, -far, train)));
    // Within the light thrown back's reach (effects/ray_sky's sky_far).
    if (effects.cache.x != 0u && far < 400.0 && count > 0.0) {
        // The rays' grid at half the size (effects.light.y 2,
        // SceneEffectSettings::ray_sky_half): its pixel `out` is this one.
        let n = textureLoad(guide, select(first, min(out, vec2<i32>(textureDimensions(guide)) - vec2<i32>(1)), effects.light.y > 1.5), 0).xyz;
        if (dot(n, n) > 0.25) {
            let salt = cache_unit(cache_mix(u32(out.x) * 7919u + u32(out.y)) ^ effects.cache.y);
            cache_add(world, normalize(n), light, salt);
        }
    }
}
