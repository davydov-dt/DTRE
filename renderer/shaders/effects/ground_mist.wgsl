// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The morning's mist on the ground (renderer/ground_mist.hpp): patches a
// metre or two high over the grass and in the hollows. Marched at half the
// frame's size through the map of the ground to what the frame shows, then
// laid over the frame. After common/effects_struct, common/mist and
// effects/sun_in_air.
struct GroundMist {
    inv_view_projection: mat4x4<f32>,
    to_room: mat4x4<f32>,
    eye: vec4<f32>,        // xyz: the camera, w: 1 with a room (the cab: no mist in it)
    room_lower: vec4<f32>,
    room_upper: vec4<f32>,
    sizes: vec4<f32>,      // the half image's width, height; the frame's
    map: vec4<f32>,        // xy: the map's corner from the eye (m, x and z), z: 1 / its side (1/m), w: its base's height
    drift: vec4<f32>,      // the picture's place at the eye (in turns of it): xy the patches', zw the wisps' in them
    air: vec4<f32>,        // x: the thickness at the ground where it is densest (1/m), y: how far it is drawn (m), z: the greatest optical depth of a ray, w: the wisps' picture's size over the patches'
    glow: vec4<f32>,       // x: the damp air's scattering of the sun's light (1/m), y: fs_bare's step (pixels), z: the dew (0..1)
};
@group(0) @binding(0) var<uniform> low: GroundMist;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var half_image: texture_2d<f32>;
@group(0) @binding(3) var ground_map: texture_2d<f32>; // x: the ground over the base (m), y: how much mist lies there, z: 1 on a track's bed
@group(0) @binding(4) var patches: texture_2d<f32>;
@group(0) @binding(5) var wrapped: sampler;

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}

fn world_at(uv: vec2<f32>, depth: f32) -> vec3<f32> {
    let w = low.inv_view_projection * vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    return w.xyz / w.w;
}

// How far from the eye the frame shows something at a full-size texel.
fn distance_at(texel: vec2<i32>) -> f32 { return distance_of(texel, textureLoad(scene_depth, texel, 0)); }

fn distance_of(texel: vec2<i32>, depth: f32) -> f32 {
    if (depth <= 0.0) { return 1.0e6; }
    let uv = (vec2<f32>(texel) + vec2<f32>(0.5)) / low.sizes.zw;
    return min(distance(world_at(uv, depth), low.eye.xyz), 1.0e6);
}

// The same past a wire, a railing or a twig: a texel with something much
// farther off on both sides of it takes the nearer of the two. A wire is a part
// of its pixel, not the 2 x 2 of them the half image's texel stands for: before
// the bright sky by the sun it was a row of dark dots.
fn distance_behind(texel: vec2<i32>) -> f32 {
    let here = textureLoad(scene_depth, texel, 0);
    if (here <= 0.0) { return 1.0e6; }
    let last = vec2<i32>(low.sizes.zw) - vec2<i32>(1);
    let x = vec2<i32>(3, 0);
    let y = vec2<i32>(0, 3);
    let across = max(textureLoad(scene_depth, max(texel - x, vec2<i32>(0)), 0), textureLoad(scene_depth, min(texel + x, last), 0));
    let along = max(textureLoad(scene_depth, max(texel - y, vec2<i32>(0)), 0), textureLoad(scene_depth, min(texel + y, last), 0));
    let behind = min(across, along);
    return distance_of(texel, select(here, behind, behind < 0.6 * here));
}

// The full-size texel a half-size one stands for.
fn full_texel(texel: vec2<i32>) -> vec2<i32> {
    return min(texel * 2, vec2<i32>(low.sizes.zw) - vec2<i32>(1));
}

// How far along the ray the air starts: at the wall of the room the eye is in.
fn out_of_room(eye: vec3<f32>, dir: vec3<f32>) -> f32 {
    if (low.eye.w <= 0.0) { return 0.0; }
    let o = (low.to_room * vec4<f32>(eye, 1.0)).xyz;
    let d = (low.to_room * vec4<f32>(dir, 0.0)).xyz;
    if (any(o < low.room_lower.xyz) || any(o > low.room_upper.xyz)) { return 0.0; }
    let wall = select(low.room_lower.xyz, low.room_upper.xyz, d > vec3<f32>(0.0));
    let t = (wall - o) / select(d, vec3<f32>(1e-6), abs(d) < vec3<f32>(1e-6));
    return max(min(min(abs(t.x), abs(t.y)), abs(t.z)), 0.0);
}

// The horizon behind `ray` (effects_fog_ring's).
fn horizon(ray: vec3<f32>) -> vec3<f32> {
    let way = effects.fog_sun.xy;
    let size = length(ray.xz);
    if (dot(way, way) < 0.5 || size < 1e-3) { return effects.horizon.xyz; }
    let s = sqrt(acos(clamp(dot(ray.xz / size, way), -1.0, 1.0)) / 3.14159265) * 11.0;
    let i = min(u32(s), 10u);
    return mix(effects.fog_ring[i].xyz, effects.fog_ring[i + 1u].xyz, clamp(s - f32(i), 0.0, 1.0));
}

// The mist at a point `p` from the eye: x its height over the ground in the
// layer's own heights, y its thickness at the ground there (0..). `blur`:
// the mip of the patches' picture as coarse as the march's step, so what
// falls between two steps is their mean, not a shimmer.
fn mist_at(p: vec3<f32>, blur: f32) -> vec2<f32> {
    let ground = textureSampleLevel(ground_map, wrapped, (p.xz - low.map.xy) * low.map.z, 0.0).xy;
    let over = low.eye.y + p.y - low.map.w - ground.x;
    // High over it: no patches to read, but the height as it is (held at some
    // layers' heights, a long step down to the ground took mist by its length
    // and not by what of it is in the layer: rings round an eye above).
    if (over > 7.0 * (0.4 + 1.5 * ground.y) || ground.y <= 0.0) { return vec2<f32>(over / (0.4 + 0.6 * ground.y), 0.0); }
    // The patches lean: higher up they stand a little aside.
    let at = (p.xz + over * vec2<f32>(1.3, 0.8)) / 240.0;
    let patch_here = textureSampleLevel(patches, wrapped, at + low.drift.xy, blur).r;
    let wisp = textureSampleLevel(patches, wrapped, at * low.air.w + low.drift.zw, blur + log2(low.air.w)).r;
    // The thicker a patch the higher it stands: no level top along the horizon.
    let h = over / (0.4 + ground.y * (0.15 + 0.6 * patch_here + 0.75 * wisp));
    // Thinning out from the eye on: seen edge-on far off a layer this low is
    // a white line along the horizon.
    let far = clamp(1.0 - length(p) / low.air.y, 0.0, 1.0);
    return vec2<f32>(h, ground.y * patch_here * (0.3 + 1.3 * wisp) * far);
}

fn below(h: f32) -> f32 { return min(h, 0.0) - exp(-max(h, 0.0)); }

const steps: u32 = 20u;

// The steps stand at the same distances for every pixel, closer together
// near the eye; the last ends at what the frame shows. So the mist thins to
// nothing where the layer meets the ground or a thing (no edge), and each
// step sums the layer's thinning with height exactly: no bands and no noise.
@fragment
fn fs_march(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    let texel = full_texel(vec2<i32>(position.xy));
    let uv = (vec2<f32>(texel) + vec2<f32>(0.5)) / low.sizes.zw;
    let dir = normalize(world_at(uv, 1.0) - low.eye.xyz);
    let shown = distance_behind(texel);
    let end = min(shown, low.air.y);
    var begin = out_of_room(low.eye.xyz, dir);
    if (end <= begin) { return vec4<f32>(0.0, 0.0, 0.0, 1.0); }
    let sky = horizon(dir);
    // The whole sky's light, a cold grey, a little of the horizon's behind;
    // the sun's with a Henyey-Greenstein forward peak (g 0.7), times pi: a surface takes the
    // sun with its colour alone here (no 1 / pi).
    let grey = vec3<f32>(0.2126, 0.7152, 0.0722);
    let ambient = vec3<f32>(0.87, 1.0, 1.17) * (0.5 * dot(effects.fog_ring[11].xyz + effects.fog_ring[6].xyz, grey) + 0.15 * dot(sky, grey)) + 0.05 * sky;
    // Towards the low sun the horizon's glow stands in it where the sun
    // reaches it, a little of it in the shade,
    let to_sun = max(dot(dir.xz, effects.fog_sun.xy), 0.0);
    // and no brighter than twice the shade's: the trees before the sun stay seen.
    let warm = effects.mist_z.w * to_sun * to_sun * to_sun * to_sun * min(0.8, 2.0 * dot(ambient, grey) / max(dot(sky, grey), 1e-4)) * sky;
    let c = dot(dir, effects.sun.xyz);
    let phase = 3.14159265 * (0.6 * 0.51 / (12.566371 * pow(max(1.49 - 1.4 * c, 1e-4), 1.5)) + 0.4 / 12.566371);
    let sun = effects.sun_colour.rgb * phase * effects.shadow.y;
    // The air's drops throw it forward far more (g 0.82): a glow that takes the
    // horizon's warm colour over what stands behind it, as a mist would, so
    // never brighter than that however thick, the clouds and the houses by the
    // sun still seen.
    let peak = 3.14159265 * 0.3276 / (12.566371 * pow(max(1.6724 - 1.64 * c, 1e-4), 1.5));
    let shining = low.glow.x * max(peak - 0.15, 0.0) * effects.shadow.y;
    var here = mist_at(dir * begin, 0.0);
    var optical = 0.0;
    var light = vec3<f32>(0.0);
    var glow = 0.0;
    for (var i = 1u; i <= steps; i = i + 1u) {
        let share = f32(i) / f32(steps);
        let to = min(low.air.y * share * share, end);
        let along = to - begin;
        if (along > 0.0) {
            // As coarse as the step, but no longer than its way through the
            // layer: from above only the step's end is in the mist.
            let next = mist_at(dir * to, max(log2(min(along, 2.0 / max(abs(dir.y), 1e-3)) / 0.94) - 0.5, 0.0));
            // The patches at the step's two ends, each by how much of the layer
            // is at its height: looked down at from above, the end high over
            // the ground says nothing of the mist on it (evenly, they drew
            // rings round the eye).
            let by = exp(-max(vec2<f32>(here.x, next.x), vec2<f32>(0.0)));
            let mean = (here.y * by.x + next.y * by.y) / max(by.x + by.y, 1e-6);
            var lit = 0.0;
            if (effects.shadow.x > 0.0 && (mean > 1e-3 || shining > 1e-6)) {
                // The sun's shadows asked twice a step, at the same places
                // for every pixel: by turns from pixel to pixel they drew a
                // grid on a tree's leaves, which the way up cannot join.
                let first = low.eye.xyz + dir * mix(begin, to, 0.25);
                let second = low.eye.xyz + dir * mix(begin, to, 0.75);
                lit = 0.5 * (sun_reaches(first) * cloud_light(first) + sun_reaches(second) * cloud_light(second));
                glow = glow + shining * lit * along * exp(-optical);
            }
            if (mean > 0.0) {
                let rise = next.x - here.x;
                let profile = select((below(next.x) - below(here.x)) / rise, exp(-max(here.x, 0.0)), abs(rise) < 1e-3);
                let depth = low.air.x * mean * profile * along;
                if (depth > 1e-5) {
                    light = light + (ambient + warm * (0.3 + 0.7 * lit) + sun * lit) * exp(-optical) * (1.0 - exp(-depth));
                    optical = optical + depth;
                }
            }
            here = next;
            begin = to;
        }
        if (to >= end) { break; }
    }
    // The air shines on past the march, out to a kilometre.
    let past = clamp(shown - low.air.y, 0.0, 700.0);
    let shone = glow + shining * past * effects.cloud_edge.z * exp(-optical);
    let veil = exp(-0.5 * shone / (shone + 0.5));
    if (optical <= 1e-5) { return vec4<f32>(sky * (1.0 - veil), veil); }
    // Held under low.air.z: what stands behind is softened, never lost.
    let held = optical * low.air.z / (optical + low.air.z);
    let through = exp(-held);
    return vec4<f32>(min(light * (1.0 - through) / (1.0 - exp(-optical)) * veil + sky * (1.0 - veil), vec3<f32>(16.0)), through * veil);
}

// The frame before the mist, small: what the auto exposure measures, the eye
// getting used to the land and not to the veil before it. (With the mist
// measured, a morning's near ground came out a fifth darker than without.)
@fragment
fn fs_bare(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    let texel = min(vec2<i32>(floor(position.xy) * low.glow.y + vec2<f32>(floor(0.5 * low.glow.y))), vec2<i32>(low.sizes.zw) - vec2<i32>(1));
    let colour = textureLoad(half_image, texel, 0).rgb;
    let depth = textureLoad(scene_depth, texel, 0);
    if (depth <= 0.0) { return vec4<f32>(colour, 1.0); }
    let ray = world_at((vec2<f32>(texel) + vec2<f32>(0.5)) / low.sizes.zw, depth) - low.eye.xyz;
    let through = exp(-mist_depth(ray));
    let veil = mist_colour(horizon(ray), ray, through) * (1.0 - through);
    return vec4<f32>(max(colour - veil, vec3<f32>(0.0)) / max(through, 0.2), 1.0);
}

// The dew, over the frame before the mist: no light of its own but a share of
// what the frame shows there (the blending multiplies), so the stones' tops
// shine and the gaps between them stay dark. In the scene's shader it would be
// paid for by every pixel of every card (docs/shaders.md, "What a pixel pays
// for"). On a track's bed a film on the ballast and the sleepers: darker looked
// at from above, shining the way the sky's edge is reflected; elsewhere, on the
// grass, drops: a bright rim against the sun and, near by, points on a 1.2 cm
// lattice, a few bright and most hardly seen, others as the eye moves. Only
// what lies on the ground: no car's floor nor roof.
@fragment
fn fs_dew(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    let as_it_is = vec4<f32>(0.0, 0.0, 0.0, 1.0);
    let depth = textureLoad(scene_depth, vec2<i32>(position.xy), 0);
    if (depth <= 0.0) { return as_it_is; }
    let world = world_at(position.xy / low.sizes.zw, depth);
    let ray = world - low.eye.xyz;
    let away = length(ray);
    if (away > 60.0) { return as_it_is; }
    let ground = textureSampleLevel(ground_map, wrapped, (ray.xz - low.map.xy) * low.map.z, 0.0);
    let over = low.eye.y + ray.y - low.map.w - ground.x;
    let damp = low.glow.z * smoothstep(-1.6, -0.9, over) * (1.0 - smoothstep(0.9, 1.5, over)) * (1.0 - smoothstep(30.0, 60.0, away));
    if (damp <= 0.0) { return as_it_is; }
    let view = ray / max(away, 1e-3);
    // Lagarde, "Water drop 3b: Physically based wet surfaces", 2013: water
    // in the pores darkens a stone, its film reflects by Fresnel's law.
    let grey = vec3<f32>(0.2126, 0.7152, 0.0722);
    let edge = 1.0 - clamp(-view.y, 0.0, 1.0);
    let fresnel = min(0.04 + 0.96 * edge * edge * edge * edge * edge, 0.4);
    // The cold sky above looked at from above, the horizon only along the
    // ground (the horizon's all over: the ballast came out reddish at dawn).
    let brighter = horizon(view) / max(dot(effects.fog_ring[6].xyz, grey), 1e-4);
    let edge_on = brighter * min(1.0, 2.5 / max(dot(brighter, grey), 1e-4));
    let film = 1.6 * fresnel * mix(vec3<f32>(0.87, 1.0, 1.17), edge_on, smoothstep(0.75, 0.97, edge));
    // Henyey-Greenstein, g 0.8, towards the sun where it reaches.
    let forward = min(0.09 / pow(max(1.64 - 1.6 * dot(view, effects.sun.xyz), 1e-3), 1.5), 4.0);
    var sun = 0.0;
    if (effects.shadow.x > 0.0) {
        sun = effects.mist_z.w * sun_reaches(world) * cloud_light(world);
    }
    let place = world * 80.0;
    let cell = floor(place);
    let chance = fract(sin(dot(cell, vec3<f32>(12.9898, 78.233, 37.719))) * 43758.547 - dot(view, vec3<f32>(5.0, 7.0, 3.0)));
    let bright = chance * chance * chance * chance;
    let drop = (1.0 - smoothstep(4.0, 13.0, away)) * bright * bright * bright * (1.0 - smoothstep(0.1, 0.5, distance(place, cell + vec3<f32>(0.5))));
    let drops = 0.35 * forward * sun * effects.sun_colour.rgb + vec3<f32>(drop * (4.0 + 12.0 * forward * sun));
    let bed = clamp(ground.z, 0.0, 1.0);
    return vec4<f32>(damp * mix(drops, film, bed), 1.0 - 0.1 * damp * bed);
}

// Over the frame: the four half-size texels round the pixel, bilinearly,
// those at about its distance.
@fragment
fn fs_over(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    let d = distance_at(vec2<i32>(position.xy));
    let last = vec2<i32>(low.sizes.xy) - vec2<i32>(1);
    let at = position.xy * 0.5 - vec2<f32>(0.25);
    let origin = vec2<i32>(floor(at));
    let f = at - floor(at);
    var sum = vec4<f32>(0.0);
    var weight = 0.0;
    for (var k = 0; k < 4; k = k + 1) {
        let offset = vec2<i32>(k & 1, k >> 1);
        let texel = clamp(origin + offset, vec2<i32>(0), last);
        let bilinear = select(1.0 - f.x, f.x, offset.x == 1) * select(1.0 - f.y, f.y, offset.y == 1);
        let gap = abs(distance_at(full_texel(texel)) - d);
        let w = bilinear * exp(-gap / (0.1 * d + 0.2)) + 1e-5 * bilinear + 1e-8;
        sum = sum + textureLoad(half_image, texel, 0) * w;
        weight = weight + w;
    }
    return sum / weight;
}
