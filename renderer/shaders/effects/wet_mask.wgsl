// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// How wet each pixel's place is (renderer/wet_places.hpp), from the camera's
// depth, before the scene: x wet, y how smooth the water on it stands (1 a
// puddle) and how much of a bed of stones it lies on, zw the tilt of a
// puddle's rings. common/wet.wgsl takes it.
struct Wet {
    inv_view_projection: mat4x4<f32>,
    to_room: mat4x4<f32>,
    eye: vec4<f32>,        // xyz the camera, w 1 in a room (the cab: dry)
    room_lower: vec4<f32>,
    room_upper: vec4<f32>,
    cover: vec4<f32>,      // xy the shelters' map's corner (scene x, z), z texels a metre, w texels a side (0: no map)
    weather: vec4<f32>,    // x wet, y the puddles, z the rain falling now, w the rings' clock (s)
    picture: vec4<f32>,    // the picture's place at the space's origin, in turns: xy near, zw wide
    scale: vec4<f32>,      // x, y its turns a metre, near and wide; z the map's heights' shift (m), w the night (0 by day .. 1)
    ground: vec4<f32>,     // xy the ground's map's corner (scene x, z), z 1 / its side (0: none), w its base's height (scene)
};
@group(0) @binding(0) var<uniform> wet: Wet;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var<storage, read> cover: array<f32>;
@group(0) @binding(3) var picture: texture_2d<f32>;
@group(0) @binding(4) var wrapped: sampler;
@group(0) @binding(6) var ground_map: texture_2d<f32>; // GroundMistMap::wet_halves: x the ground, y the nearest track over the base (m), z 1 on its bed, w how deep a hollow (m)
@group(0) @binding(5) var places: texture_storage_2d<rgba8unorm, write>;

fn world_at(texel: vec2<i32>, size: vec2<f32>, depth: f32) -> vec3<f32> {
    let uv = (vec2<f32>(texel) + vec2<f32>(0.5)) / size;
    let w = wet.inv_view_projection * vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    return w.xyz / w.w;
}

// Which way the surface at a texel looks, by the nearer in depth of its
// neighbours on each side; w 1 for a thing a pixel wide (a rod, a lattice far
// off), whose gloss would be sparks.
fn surface_normal(texel: vec2<i32>, size: vec2<f32>, depth: f32, here: vec3<f32>) -> vec4<f32> {
    let last = vec2<i32>(size) - vec2<i32>(1);
    let left = textureLoad(scene_depth, max(texel - vec2<i32>(1, 0), vec2<i32>(0)), 0);
    let right = textureLoad(scene_depth, min(texel + vec2<i32>(1, 0), last), 0);
    let up = textureLoad(scene_depth, max(texel - vec2<i32>(0, 1), vec2<i32>(0)), 0);
    let down = textureLoad(scene_depth, min(texel + vec2<i32>(0, 1), last), 0);
    var across: vec3<f32>;
    if (abs(right - depth) < abs(left - depth)) {
        across = world_at(texel + vec2<i32>(1, 0), size, right) - here;
    } else {
        across = here - world_at(texel - vec2<i32>(1, 0), size, left);
    }
    var along: vec3<f32>;
    if (abs(down - depth) < abs(up - depth)) {
        along = world_at(texel + vec2<i32>(0, 1), size, down) - here;
    } else {
        along = here - world_at(texel - vec2<i32>(0, 1), size, up);
    }
    let way = cross(along, across);
    // Towards the eye, whichever hand the space is.
    let n = normalize(way * select(-1.0, 1.0, dot(way, wet.eye.xyz - here) > 0.0));
    // The depth is the near plane over the distance: less is farther.
    let far = depth * 0.95;
    let thin = (left < far && right < far) || (up < far && down < far);
    return vec4<f32>(select(vec3<f32>(0.0, 1.0, 0.0), n, all(n == n)), select(0.0, 1.0, thin));
}

// How open to the sky above a point is: 0 under a roof .. 1, between the
// map's four texels round it.
fn open_at(p: vec3<f32>) -> f32 {
    let at = (p.xz - wet.cover.xy) * wet.cover.z - vec2<f32>(0.5);
    let side = i32(wet.cover.w);
    let low = vec2<i32>(floor(at));
    if (any(low < vec2<i32>(0)) || any(low >= vec2<i32>(side - 1))) { return 1.0; }
    let f = at - floor(at);
    let i = u32(low.x + low.y * side);
    let y = vec4<f32>(p.y);
    let h = vec4<f32>(cover[i], cover[i + 1u], cover[i + u32(side)], cover[i + u32(side) + 1u]) + vec4<f32>(wet.scale.z);
    let open = select(vec4<f32>(0.0), vec4<f32>(1.0), y > h);
    return mix(mix(open.x, open.y, f.x), mix(open.z, open.w, f.x), f.y);
}

fn hash3(p: vec3<f32>) -> vec3<f32> {
    let q = vec3<f32>(dot(p, vec3<f32>(127.1, 311.7, 74.7)), dot(p, vec3<f32>(269.5, 183.3, 246.1)), dot(p, vec3<f32>(113.5, 271.9, 124.6)));
    return fract(sin(q) * 43758.547);
}

// The drops' rings on a puddle: in each cell of a grid a drop some twice a
// second, its ring running out and dying.
fn rings(p: vec2<f32>, time: f32, falling: f32) -> vec2<f32> {
    var tilt = vec2<f32>(0.0);
    for (var k = 0u; k < 2u; k = k + 1u) {
        let at = p * 3.2 + vec2<f32>(0.37, 0.71) * f32(k);
        let cell = floor(at);
        let beat = time * 1.7 + 7.0 * fract(sin(dot(cell, vec2<f32>(12.9898, 78.233)) + f32(k)) * 43758.547);
        let drop = hash3(vec3<f32>(cell, floor(beat) + 0.5 * f32(k)));
        if (drop.z > 0.35 + 0.65 * falling) { continue; }
        let age = fract(beat);
        let way = at - cell - vec2<f32>(0.3) - 0.4 * drop.xy;
        let r = length(way);
        let off = (r - 0.55 * age) * 14.0;
        let wave = sin(off * 2.2) * exp(-off * off * 0.5) * (1.0 - age) * (1.0 - age) * (1.0 - smoothstep(0.24, 0.3, r));
        tilt = tilt + way / max(r, 1e-3) * wave;
    }
    return tilt;
}

@compute @workgroup_size(8, 8)
fn cs_places(@builtin(global_invocation_id) id: vec3<u32>) {
    let size = vec2<f32>(textureDimensions(scene_depth));
    let texel = vec2<i32>(id.xy);
    if (any(texel >= vec2<i32>(size))) { return; }
    let depth = textureLoad(scene_depth, texel, 0);
    var out = vec4<f32>(0.0, 0.0, 0.5, 0.5);
    if (depth > 0.0) {
        let here = world_at(texel, size, depth);
        var dry = false;
        if (wet.eye.w > 0.5) {
            let inside = (wet.to_room * vec4<f32>(here, 1.0)).xyz;
            dry = all(inside >= wet.room_lower.xyz) && all(inside <= wet.room_upper.xyz);
        }
        if (!dry) {
            let away = distance(here, wet.eye.xyz);
            let surface = surface_normal(texel, size, depth, here);
            let n = surface.xyz;
            // The picture as fine as the pixel sees it.
            let facing = max(abs(dot(n, here - wet.eye.xyz)) / max(away, 1e-3), 0.05);
            let far = log2(max(away * 0.017 / sqrt(facing), 1.0));
            let near = textureSampleLevel(picture, wrapped, here.xz * wet.scale.x + wet.picture.xy, far).r;
            let wide = textureSampleLevel(picture, wrapped, here.xz * wet.scale.y + wet.picture.zw, max(far - 2.4, 0.0)).r;
            let lies = 0.6 * near + 0.4 * wide;
            var open = 1.0;
            if (wet.cover.w > 0.5) {
                // A little out from the surface: a wall is as open as what
                // lies before it. The rain comes in under a roof's edge
                // unevenly, the wet's edge soft.
                let out_of = here + n * 0.45 + vec3<f32>(0.0, 0.3, 0.0);
                let edge = 0.7 * (near - 0.5);
                open = 0.25 * (open_at(out_of + vec3<f32>(edge + 0.3, 0.0, 0.12)) + open_at(out_of + vec3<f32>(edge - 0.12, 0.0, 0.3))
                             + open_at(out_of + vec3<f32>(edge - 0.3, 0.0, -0.12)) + open_at(out_of + vec3<f32>(edge + 0.12, 0.0, -0.3)));
                // Towards the map's edge all is open.
                let off = abs((here.xz - wet.cover.xy) * wet.cover.z / wet.cover.w - vec2<f32>(0.5)) * 2.0;
                open = mix(open, 1.0, smoothstep(0.85, 0.98, max(off.x, off.y)));
            }
            // It dries in patches, where it lies highest first.
            let w = wet.weather.x;
            let film = clamp(w + (lies - 0.5) * 2.0 * w * (1.0 - w), 0.0, 1.0) * open * (1.0 - surface.w);
            var puddle = 0.0;
            var bed = 0.0;
            if (n.y > 0.7) {
                // On what is built as on a table; on the ground more in a
                // hollow, less on a rise; the ballast lets the water through.
                var stands = 1.0;
                var built = 0.0;
                bed = 0.5; // past the map
                let at = (here.xz - wet.ground.xy) * wet.ground.z;
                if (wet.ground.z > 0.0 && all(at > vec2<f32>(0.0)) && all(at < vec2<f32>(1.0))) {
                    let ground = textureSampleLevel(ground_map, wrapped, at, 0.0);
                    // A bed as high as its track; a platform or a car over it is not.
                    let height = here.y - wet.ground.w;
                    bed = ground.z * (1.0 - smoothstep(0.35, 0.7, height - ground.y));
                    built = smoothstep(0.7, 1.3, height - ground.x) * (1.0 - bed);
                    stands = mix(clamp(0.75 + 0.7 * ground.w, 0.2, 1.1) * (1.0 - 0.6 * bed), 1.0, built);
                }
                // On the ground the water stands between the tufts: its edge
                // ragged by them, no sharper than they are.
                let loose = (1.0 - built) * (1.0 - bed);
                var tufts = 0.0;
                if (loose > 0.0 && wet.weather.y > 0.0) {
                    tufts = textureSampleLevel(picture, wrapped, here.xz * wet.scale.x * 9.0 + wet.picture.xy * 9.0, far + 3.2).r - 0.5;
                }
                let level = 1.0 - 0.37 * wet.weather.y * stands;
                puddle = select(0.0, smoothstep(level, level + 0.1 + 0.03 * far + 0.12 * loose, lies + 0.22 * loose * tufts) * open, n.y > 0.9 && wet.weather.y > 0.0);
                // Seen at a low angle a puddle on the ground mirrors what
                // stands round it (grass, a bank, trees), as dark as itself,
                // and the sky only from above that; a platform stands clear.
                puddle = puddle * mix(smoothstep(0.0, 0.3, facing), 1.0, built);
                if (puddle > 0.0) {
                    // The water never lies quite still: by what it leans to
                    // the eye and from it a lamp in it is a streak. By night
                    // alone: the grey sky in it would only come out in spots.
                    var tilt = vec2<f32>(0.0);
                    if (wet.scale.w > 0.0) {
                        let leans = textureSampleLevel(picture, wrapped, here.xz * wet.scale.x * 7.0 + wet.picture.xy * 7.0, far + 2.8).r - 0.5;
                        tilt = normalize(here.xz - wet.eye.xz + vec2<f32>(1e-3)) * leans * 0.17 * wet.scale.w;
                    }
                    if (wet.weather.z > 0.0 && away < 30.0) {
                        tilt = tilt + rings(here.xz + vec2<f32>(wet.picture.xy / wet.scale.x), wet.weather.w, wet.weather.z) * 0.3
                                      * (1.0 - smoothstep(6.0, 28.0, away));
                    }
                    out = vec4<f32>(0.0, 0.0, clamp(tilt * 1.25 + vec2<f32>(0.5), vec2<f32>(0.0), vec2<f32>(1.0)));
                }
            }
            // Five bits of the puddle, three of the bed.
            let both = u32(puddle * 31.0 + 0.5) * 8u + u32(clamp(bed, 0.0, 1.0) * 7.0 + 0.5);
            out = vec4<f32>(film, f32(both) / 255.0, out.zw);
        }
    }
    textureStore(places, texel, out);
}
