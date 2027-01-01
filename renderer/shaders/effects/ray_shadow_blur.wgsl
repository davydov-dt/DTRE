// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The ray shadows' mask blurred (effects/ray_shadow): a 5 x 5 box of the
// pixels on the same surface, so a ray a pixel (another point of the sun's
// disc each, the box all 25) does not crackle; a caster's edge stays where
// the depth jumps. The same surface: a neighbour's depth where the pixel's
// plane has it (its slope from the nearer neighbours on each axis). Within
// 2% of the pixel's own depth instead, a surface seen edge on (a cab's
// window frame by its curtain) kept its row only: each row its own average,
// the penumbra in dashes (testers 2026-11-29). Each lamp's light among the
// pixels that traced the same lamp in the same place only. Packed as the
// rays' (ray_mask_format).
//
// The sun's light among the pixels its ray was traced from only: one facing
// away from the sun has no value of its own (written as lit, the maps have
// its shadow). Counted in, it lit the faces beside it: a light line two
// pixels wide along every edge between a face turned to the sun and one
// turned away, in full shadow too (testers 2026-12-25: a cab's handles and
// knobs; the corners of houses).

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var raw: texture_2d<u32>;
@group(0) @binding(3) var mask: texture_storage_2d<rgba32uint, write>;

// The mask's a: the sun's ray traced at the pixel (effects/ray_shadow).
const sun_traced = 1u << 24u;

// The view depth of a pre-pass depth value.
fn view_depth_of(d: f32) -> f32 {
    let v = effects.inv_projection * vec4<f32>(0.0, 0.0, d, 1.0);
    return abs(v.z / v.w);
}

@compute @workgroup_size(8, 8)
fn ray_shadow_blur(@builtin(global_invocation_id) id: vec3<u32>) {
    let dims = vec2<i32>(textureDimensions(raw));
    let p = vec2<i32>(id.xy);
    if (p.x >= dims.x || p.y >= dims.y) { return; }
    let centre = view_depth_of(textureLoad(scene_depth, p, 0));
    // The plane's slope: the nearer neighbour's step on each axis.
    let right = view_depth_of(textureLoad(scene_depth, min(p + vec2<i32>(1, 0), dims - 1), 0)) - centre;
    let left = centre - view_depth_of(textureLoad(scene_depth, max(p - vec2<i32>(1, 0), vec2<i32>(0)), 0));
    let below = view_depth_of(textureLoad(scene_depth, min(p + vec2<i32>(0, 1), dims - 1), 0)) - centre;
    let above = centre - view_depth_of(textureLoad(scene_depth, max(p - vec2<i32>(0, 1), vec2<i32>(0)), 0));
    // At the frame's edge the side inside it.
    let last = dims - 1;
    let slope = vec2<f32>(select(left, right, p.x == 0 || (p.x < last.x && abs(right) < abs(left))),
                          select(above, below, p.y == 0 || (p.y < last.y && abs(below) < abs(above))));
    // How far off that plane is the same surface still: 1% and 2 cm, less
    // near the eye (from 8 m in, a tenth at 0.8 m): a cab's knob stands two
    // centimetres off its panel.
    let within = (0.01 * centre + 0.02) * clamp(centre / 8.0, 0.1, 1.0);
    let own = textureLoad(raw, p, 0);
    let own_keys = vec3<u32>(own.g & 65535u, own.g >> 16u, own.b);
    var sums = vec4<f32>(0.0);
    var weights = vec4<f32>(0.0);
    for (var y = -2; y <= 2; y = y + 1) {
        for (var x = -2; x <= 2; x = x + 1) {
            let q = clamp(p + vec2<i32>(x, y), vec2<i32>(0), dims - 1);
            let depth = view_depth_of(textureLoad(scene_depth, q, 0));
            // Near where the plane has it: the same surface.
            let expected = centre + dot(slope, vec2<f32>(f32(q.x - p.x), f32(q.y - p.y)));
            if (abs(depth - expected) > within) { continue; }
            let texel = textureLoad(raw, q, 0);
            let keys = vec3<u32>(texel.g & 65535u, texel.g >> 16u, texel.b);
            if ((texel.a & sun_traced) != 0u) {
                sums.x = sums.x + f32(texel.r & 255u);
                weights.x = weights.x + 1.0;
            }
            for (var k = 0u; k < 3u; k = k + 1u) {
                if (own_keys[k] == 0u) { continue; }
                // The same lamp wherever it stands in the neighbour's three.
                for (var m = 0u; m < 3u; m = m + 1u) {
                    if (keys[m] == own_keys[k]) {
                        sums[k + 1u] = sums[k + 1u] + f32((texel.r >> (8u * (m + 1u))) & 255u);
                        weights[k + 1u] = weights[k + 1u] + 1.0;
                    }
                }
            }
        }
    }
    // Not traced: as written (the maps' shadow is taken there).
    var packed = own.r & 255u;
    if ((own.a & sun_traced) != 0u) { packed = u32(round(sums.x / max(weights.x, 1.0))) & 255u; }
    for (var k = 0u; k < 3u; k = k + 1u) {
        var value = (own.r >> (8u * (k + 1u))) & 255u;
        if (weights[k + 1u] > 0.0) { value = u32(round(sums[k + 1u] / weights[k + 1u])) & 255u; }
        packed = packed | (value << (8u * (k + 1u)));
    }
    // The sun's colour through glass (a) the pixel's own.
    textureStore(mask, p, vec4<u32>(packed, own.g, own.b, own.a));
}
