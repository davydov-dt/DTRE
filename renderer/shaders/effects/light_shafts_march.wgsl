// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

@group(1) @binding(7) var lamp_shadow_map: texture_depth_2d_array;

// The dust at a point: thin outdoors, thinning with height above the eye;
// thicker in the room.
fn dust(p: vec3<f32>) -> f32 {
    var d = shafts.room_upper.w * exp(-max(p.y - shafts.eye.y, 0.0) / 300.0);
    if (shafts.eye.w > 0.0) {
        let q = (shafts.to_room * vec4<f32>(p, 1.0)).xyz;
        if (all(q >= shafts.room_lower.xyz) && all(q <= shafts.room_upper.xyz)) { d = d + shafts.room_lower.w; }
    }
    return d;
}

// The shadow map of a beam's lamp, if it has one: the slot whose view is
// from the lamp (its clip w nought at the apex), else -1.
fn beam_shadow_slot(apex: vec3<f32>) -> i32 {
    let count = min(u32(effects.lamp_shadow_params.x), 8u);
    for (var s = 0u; s < count; s = s + 1u) {
        let c = effects.lamp_shadows[s] * vec4<f32>(apex, 1.0);
        if (abs(c.w) < 0.05) { return i32(s); }
    }
    return -1;
}

// Whether a beam's lamp reaches a point of the air (testers 2026-11-28: the
// air lit behind trains and inside the cab): one compare in its map, faded
// by the slot's weight as the surfaces' are; 1 off the map.
fn beam_reaches(slot: i32, p: vec3<f32>) -> f32 {
    if (slot < 0) { return 1.0; }
    let s = u32(slot);
    let clip = effects.lamp_shadows[s] * vec4<f32>(p, 1.0);
    if (clip.w <= 0.0) { return 1.0; }
    let ndc = clip.xyz / clip.w;
    let uv = ndc.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
    if (any(uv < vec2<f32>(0.0)) || any(uv > vec2<f32>(1.0)) || ndc.z < 0.0 || ndc.z > 1.0) { return 1.0; }
    let lit = textureSampleCompareLevel(lamp_shadow_map, shadow_sampler, uv, s, ndc.z);
    return mix(1.0, lit, effects.lamp_shadow_keys[s].w);
}

// Whether a point is inside the cab (the room): the lamps outside light no
// air in it.
fn in_room(p: vec3<f32>) -> bool {
    if (shafts.eye.w <= 0.0) { return false; }
    let q = (shafts.to_room * vec4<f32>(p, 1.0)).xyz;
    return all(q >= shafts.room_lower.xyz) && all(q <= shafts.room_upper.xyz);
}

// The lamps' light at a point of the air (as the snowflakes take it,
// weather_particles.wgsl): brightest near the lamp, soft to the cone's edge
// and its reach, falling off as the square of the distance (2026-11-28: with
// the eye in a beam the air glowed as bright a hundred metres off as at the
// lamp, the frame one wash), unless something stands between.
fn beam_light(p: vec3<f32>, slots: array<i32, 4>) -> vec3<f32> {
    var light = vec3<f32>(0.0);
    let n = min(u32(shafts.beam.x), 4u);
    for (var k = 0u; k < n; k = k + 1u) {
        let apex = shafts.beams[k * 3u];
        let axis = shafts.beams[k * 3u + 1u];
        let v = p - apex.xyz;
        var slot = -1;
        if (k < 4u) { slot = slots[k]; }
        if (axis.w < 0.0) {
            // A lamp shining every way (a platform's): a glowing ball of air
            // round it, brighter towards it.
            let d = length(v);
            if (d >= apex.w) { continue; }
            let near = 1.0 - d / apex.w;
            light = light + shafts.beams[k * 3u + 2u].xyz * near * near * 2.0 * beam_reaches(slot, p);
            continue;
        }
        let along = dot(v, axis.xyz);
        if (along <= 0.0 || along >= apex.w) { continue; }
        let off = length(v - axis.xyz * along) / max(along * axis.w, 1e-3);
        // The cone's core, softly out to its edge, and the light the snow
        // scatters again round it (2026-11-24: from the cab the cone's side
        // stood as a hard line): a faint halo falling off past the edge.
        let core = 1.0 - smoothstep(0.3, 1.0, off);
        let halo = 0.22 * exp(-max(off - 0.7, 0.0) * 1.6);
        let reach = 1.0 - along / apex.w;
        let fall = 6.0 / (1.0 + along * 0.12 + along * along * 0.03);
        let lit = max(core, halo) * reach * reach * fall;
        if (lit <= 1e-4) { continue; }
        light = light + shafts.beams[k * 3u + 2u].xyz * lit * beam_reaches(slot, p);
    }
    return light;
}

// Snow or rain in the lamps' beams: the light they scatter towards the eye
// (a weak forward phase: an even scatter, times pi as the sun's), dimmed by
// the air between, out to what the frame shows (2026-11-24: at night a
// blizzard showed only its flakes, the air between them black).
fn beams_in_air(eye: vec3<f32>, dir: vec3<f32>, nearest: f32, jitter: f32) -> vec3<f32> {
    let sigma = shafts.beam.y;
    if (shafts.beam.x < 0.5 || sigma <= 0.0) { return vec3<f32>(0.0); }
    var reach = 0.0;
    let n = min(u32(shafts.beam.x), 4u);
    for (var k = 0u; k < n; k = k + 1u) {
        reach = max(reach, distance(eye, shafts.beams[k * 3u].xyz) + shafts.beams[k * 3u].w);
    }
    let end = min(nearest * 0.98, reach);
    if (end <= 0.0) { return vec3<f32>(0.0); }
    // The nearest four beams' shadow maps, found once.
    var slots = array<i32, 4>(-1, -1, -1, -1);
    for (var k = 0u; k < n; k = k + 1u) { slots[k] = beam_shadow_slot(shafts.beams[k * 3u].xyz); }
    let steps = 24u;
    var light = vec3<f32>(0.0);
    for (var i = 0u; i < steps; i = i + 1u) {
        let a = (f32(i) + jitter) / f32(steps);
        let t = end * a * a;
        let dt = end * (2.0 * f32(i) + 1.0) / f32(steps * steps);
        let p = eye + dir * t;
        if (in_room(p)) { continue; }
        light = light + beam_light(p, slots) * exp(-sigma * t) * sigma * dt;
    }
    // 0.4 until v0.39.6: beside the lit flakes near the eye the haze from
    // the lamps to them hardly showed, the beam seemed to start where the
    // flakes do, metres off its lamp (testers 2026-11-24).
    return light * 1.0;
}

@fragment
fn fs_march(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    // The nearest of the four full-size texels under this one, or the
    // farthest on every other texel (a checkerboard): a railing's bars or a
    // wire in each 2 x 2 left no texel for the sky between them, whose
    // pixels took the bars' short march (blocks of dim light between the
    // bars, and a dim band round each wire jumping with the TAA's jitter;
    // the developer's report 2026-12-20). The blurs and the way up keep to
    // texels at about the pixel's distance, so each finds its own kind.
    let size = vec2<i32>(textureDimensions(scene_depth));
    let base = vec2<i32>(position.xy) * 2;
    let farthest_here = ((u32(position.x) + u32(position.y)) & 1u) == 1u;
    var nearest = select(farthest, 0.0, farthest_here);
    for (var k = 0; k < 4; k = k + 1) {
        let texel = min(base + vec2<i32>(k & 1, k >> 1), size - vec2<i32>(1));
        let d = distance_at(texel);
        nearest = select(min(nearest, d), max(nearest, d), farthest_here);
    }
    let count = min(u32(effects.shadow.x), 4u);
    let uv = (vec2<f32>(base) + vec2<f32>(1.0)) / shafts.sizes.zw;
    let eye = shafts.eye.xyz;
    let dir = normalize(world_at(uv, 1.0) - eye);
    let jitter = fract(52.9829189 * fract(dot(floor(position.xy), vec2<f32>(0.06711056, 0.00583715))));
    let lamps = beams_in_air(eye, dir, nearest, jitter);
    if (count == 0u || shafts.march.z <= 0.0) { return vec4<f32>(min(lamps, vec3<f32>(16.0)), nearest); }
    // Henyey-Greenstein (g 0.7) and a little of an even scatter, times pi:
    // the scene lights a surface with its albedo x the sun (no 1 / pi), so
    // the air's light is weighed the same way.
    let c = dot(dir, effects.sun.xyz);
    let g = 0.7;
    let hg = (1.0 - g * g) / (12.566371 * pow(max(1.0 + g * g - 2.0 * g * c, 1e-4), 1.5));
    let phase = 3.14159265 * (0.85 * hg + 0.15 / 12.566371);
    // Interleaved gradient noise (jitter above): each pixel's steps start
    // apart (the blur joins them).
    let steps = 32u;
    let near_end = min(nearest * 0.98, shafts.march.x);
    var light = 0.0;
    var optical = 0.0;
    for (var i = 0u; i < steps; i = i + 1u) {
        // Closer together near the eye: t = end x ((i + jitter) / n)^2.
        let a = (f32(i) + jitter) / f32(steps);
        let t = near_end * a * a;
        let dt = near_end * (2.0 * f32(i) + 1.0) / f32(steps * steps);
        let p = eye + dir * t;
        let sigma = dust(p);
        light = light + sigma * exp(-optical) * sun_reaches(p) * cloud_light(p) * dt;
        optical = optical + sigma * dt;
    }
    // On under the clouds' shadow only (no cascade covers it there).
    let far_end = min(nearest * 0.98, shafts.march.y);
    if (effects.cloud_sun.w > 0.0 && far_end > near_end) {
        let far_steps = 8u;
        let dt = (far_end - near_end) / f32(far_steps);
        for (var i = 0u; i < far_steps; i = i + 1u) {
            let p = eye + dir * (near_end + (f32(i) + jitter) * dt);
            let sigma = 0.5 * dust(p);
            light = light + sigma * exp(-optical) * cloud_light(p) * dt;
            optical = optical + sigma * dt;
        }
    }
    let colour = effects.sun_colour.rgb * (phase * light * effects.shadow.y * shafts.march.z) + lamps;
    return vec4<f32>(min(colour, vec3<f32>(16.0)), nearest);
}
