// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The shadows by rays (ray_scene.hpp), from the camera's pre-pass depth, a
// pixel at a time, into the mask the main pass reads (common/ray_shadow):
//   a: the sun's colour through glass (bits 0-23), bit 24 its ray traced;
//   r: the sun's light (a ray towards a point of the sun's disc widened by
//      the shadow softness, each pixel of a 5 x 5 block another of 25: the
//      blur's box (effects/ray_shadow_blur) takes them all; turned each
//      frame when the temporal AA averages them), 1 lit, 0 something between;
//   lamps: of the pixel's cluster, the three lighting it most that have no
//      shadow map, a ray to each.
// Packed (scene_effects.cpp, ray_mask_format): r the lights 0..255 (the sun
// bits 0-7, the lamps 8-15, 16-23, 24-31), g the first two lamps' indices
// + 1 (16 bits each), b the third's (0: none).
// Sky: lit, no lamp.

@group(0) @binding(3) var mask: texture_storage_2d<rgba32uint, write>;
@group(0) @binding(4) var<storage, read> scene_lights: array<Light>;
@group(0) @binding(5) var<storage, read> cluster_counts: array<u32>;
@group(0) @binding(6) var<storage, read> cluster_lights: array<u32>;
// The scene, the depth, the cut-outs and light_through: effects/ray_common.

// The sun's disc (widened by the softness to `spread`) as 25 points of a
// golden-angle spiral (even over it, the radius growing with the index),
// turned by `turn` (0..1). Pixel p takes point 5 s + t, s = (x + 2 y) mod 5,
// t = y mod 5: any 5 x 5 block (the blur's box) has all 25, any 5 of a row
// or a column every radius band. A random point a pixel (the radius and the
// angle both from one noise) drew a cab curtain's penumbra in dashes along
// the rows without the TAA (testers 2026-11-29).
fn sun_point(sun: vec3<f32>, across: vec3<f32>, along: vec3<f32>, spread: f32, p: vec2<i32>, turn: f32) -> vec3<f32> {
    let x = u32(p.x) % 5u;
    let y = u32(p.y) % 5u;
    let i = 5u * ((x + 2u * y) % 5u) + y;
    let r = sqrt((f32(i) + 0.5) / 25.0) * spread;
    let a = 6.2831853 * turn + 2.3999632 * f32(i);
    return normalize(sun + (across * cos(a) + along * sin(a)) * r);
}

// A lamp with a shadow map of its own (SceneEffects::choose_lamp_shadows).
fn has_map(index: u32) -> bool {
    let count = u32(effects.lamp_shadow_params.x);
    for (var s = 0u; s < count; s = s + 1u) {
        if (effects.lamp_shadow_ids[s / 4u][s % 4u] == index + 1u) { return true; }
    }
    return false;
}

@compute @workgroup_size(8, 8)
fn ray_shadow(@builtin(global_invocation_id) id: vec3<u32>) {
    let dims = textureDimensions(scene_depth);
    if (id.x >= dims.x || id.y >= dims.y) { return; }
    let p = vec2<i32>(id.xy);
    let size = vec2<f32>(dims);
    let d = textureLoad(scene_depth, p, 0);
    // Nothing drawn there (the sky): cleared to the far plane.
    if (d == 0.0 || d == 1.0) {
        textureStore(mask, p, vec4<u32>(0xFFFFFFFFu, 0u, 0u, 0xFFFFFFu));
        return;
    }
    let world = world_at(p, size);
    let to_eye = normalize(effects.eye.xyz - world);
    let n = surface_normal(p, world, size);
    // Where its rays start: effects/ray_common's shadow_start.
    let far = distance(world, effects.eye.xyz);
    let pixel = far * 2.0 * abs(effects.inv_projection[1][1]) / size.y;

    // The sun's points turned each frame (views.w - 1) by the golden ratio
    // when the temporal AA averages the frames; else still (a turning
    // pattern without it would shimmer).
    let frame = u32(effects.views.w) - 1u;
    let turn = select(0.0, fract(f32(frame) * 0.618034), effects.rays.x > 0.5);

    // The sun (facing away from it: its own shade, the lighting has it).
    var sun_lit = vec3<f32>(1.0);
    let sun = normalize(effects.sun.xyz);
    let sun_traced = dot(n, sun) > 0.0;
    if (sun_traced) {
        let spread = 0.0047 * max(effects.shadow.z, 1.0);
        let axis_up = select(vec3<f32>(0.0, 1.0, 0.0), vec3<f32>(1.0, 0.0, 0.0), abs(sun.y) > 0.9);
        let across = normalize(cross(sun, axis_up));
        let along = cross(across, sun);
        let start = shadow_start(world, n, to_eye, sun, far, pixel, 0.0);
        sun_lit = light_through(start.xyz, sun_point(sun, across, along, spread, p, turn), 3000.0, far > cut_out_reach, 0u);
    }

    // The three lamps lighting it most of those without a map (the clustered list).
    var keys = array<u32, 3>(0u, 0u, 0u);
    var lit = array<u32, 3>(255u, 255u, 255u);
    if (effects.flags.x != 0u) {
        let depth = max(dot(world - effects.eye.xyz, effects.forward.xyz), effects.eye.w);
        let slice = u32(clamp(log(depth) * effects.cluster_params.z + effects.cluster_params.w, 0.0, f32(effects.clusters.z - 1u)));
        let cx = min(u32(f32(p.x) / effects.cluster_params.x), effects.clusters.x - 1u);
        let cy = min(u32(f32(p.y) / effects.cluster_params.y), effects.clusters.y - 1u);
        let cluster = (slice * effects.clusters.y + cy) * effects.clusters.x + cx;
        let count = min(cluster_counts[cluster], effects.clusters.w);
        let first = cluster * effects.clusters.w;
        var best = array<f32, 3>(0.0, 0.0, 0.0);
        for (var i = 0u; i < count; i = i + 1u) {
            let index = cluster_lights[first + i];
            let light = scene_lights[index];
            if (has_map(index)) { continue; }
            // On either side of the surface: the normal from the depth is not
            // the model's the lighting takes (curved bodies, smoothed or odd
            // normals). By its sign alone a lamp near the edge of facing a
            // car's side was picked by some pixels and not their neighbours
            // (a speckled band), and where it was not the lighting lit the
            // side unshadowed, through the car (testers 2026-11-29, Nsight).
            // Behind the surface its ray meets the surface: a shadow. One
            // behind ranks at a tenth: it fills a free place only; ranked
            // alike, lamps behind a cab's wall took the three places from the
            // one lighting its pillar through the window, the pillar dark as
            // the head turned a little (testers 2026-11-29).
            let front = physical_light(light, vec4<f32>(world, 1.0), n);
            let strength = select(0.1 * physical_light(light, vec4<f32>(world, 1.0), -n), front, front > 0.0);
            if (strength <= 0.0) { continue; }
            let colour = select(light.diffuse.xyz, light.ambient.xyz, light.ambient.w > 0.5);
            let seen = strength * dot(colour, vec3<f32>(0.2126, 0.7152, 0.0722));
            // Into the three best, kept in order.
            if (seen > best[2]) {
                var at = 2u;
                while (at > 0u && seen > best[at - 1u]) {
                    best[at] = best[at - 1u];
                    keys[at] = keys[at - 1u];
                    at = at - 1u;
                }
                best[at] = seen;
                keys[at] = index + 1u;
            }
        }
        for (var k = 0u; k < 3u; k = k + 1u) {
            if (keys[k] == 0u) { continue; }
            let light = scene_lights[keys[k] - 1u];
            // Towards the lamp: in its own space the lamp is the origin (a
            // row's nearest lamp, as pbr_lamp_way), turned back to the world.
            var lp = light.translation * vec4<f32>(world, 1.0);
            if (light.kind.y >= 2.0) {
                let projection = lp * light.array_step;
                let along_row = (projection.x + projection.y + projection.z) / light.array_step.w;
                let closest = clamp(i32(round(along_row)), 0, i32(light.kind.y) - 1);
                lp = lp - vec4<f32>(light.array_step.xyz, 0.0) * f32(closest);
            }
            let r = mat3x3<f32>(light.translation[0].xyz, light.translation[1].xyz, light.translation[2].xyz);
            let to_lamp = transpose(r) * (-lp.xyz);
            let length_to = length(to_lamp);
            if (length_to > 1e-3) {
                // Short of the lamp's own body (its source and some): half
                // the way, 0.15 .. 1 m, as its shadow map's near plane
                // (scene_effects.cpp). A lamp placed inside another model's
                // head (a light object of its own by a post) threw the
                // head's shadow all round (testers 2026-11-29: Novokuznetsk's
                // station square, dark under the lamps where they had no map).
                let short = max(light.size[3], 0.0) + clamp(0.5 * length_to, 0.15, 1.0);
                // A face turned a little away from the lamp on a rounded
                // body (a hopper's ends) is lit by the body's smooth normals:
                // its ray starts as far off as from afar, over the bend, else
                // the face's edges showed (testers 2026-11-27).
                let towards = to_lamp / length_to;
                let away = 1.0 - smoothstep(0.0, 0.05, dot(n, towards));
                let start = shadow_start(world, n, to_eye, towards, far, pixel, away);
                let through = light_through(start.xyz, towards, length_to - short - start.w, far > cut_out_reach, bitcast<u32>(light.kind.w));
                lit[k] = u32(round(clamp(dot(through, vec3<f32>(0.2126, 0.7152, 0.0722)), 0.0, 1.0) * 255.0));
            }
        }
    }
    // The sun: its strongest channel in r, its colour (each channel over
    // the strongest, 8 bits each) in a (white: 0xFFFFFF).
    let strongest = max(sun_lit.x, max(sun_lit.y, sun_lit.z));
    let sun_byte = u32(round(clamp(strongest, 0.0, 1.0) * 255.0));
    var tint = 0xFFFFFFu;
    if (strongest > 0.0 && any(sun_lit != vec3<f32>(strongest))) {
        let c = vec3<u32>(round(clamp(sun_lit / max(strongest, 1e-6), vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0));
        tint = c.x | (c.y << 8u) | (c.z << 16u);
    }
    // Bit 24: the sun's ray traced here (a surface facing it); one facing
    // away takes the maps' shadow (common/ray_shadow: foliage lit on both
    // sides kept its volume's shade by them).
    if (sun_traced) { tint = tint | (1u << 24u); }
    textureStore(mask, p, vec4<u32>(sun_byte | (lit[0] << 8u) | (lit[1] << 16u) | (lit[2] << 24u), keys[0] | (keys[1] << 16u), keys[2], tint));
}
