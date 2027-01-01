// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The shadows by rays (ray_scene.hpp): effects/ray_shadow's mask, a value a
// pixel of the camera's pre-pass, packed (scene_effects.cpp, ray_mask_format).
@group(2) @binding(14) var ray_mask: texture_2d<u32>;
// The camera's pre-pass depth the mask was traced from.
@group(2) @binding(15) var ray_depth: texture_depth_2d;
// The untraced cascades: the casters the rays do not see (scene_effects).
@group(2) @binding(16) var untraced_map: texture_depth_2d_array;

// Their shadow at a point (as effects_cascade_shadow, at half its size, no
// cab focus, 8 compares): 1 lit.
fn effects_untraced_shadow(world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    let count = min(u32(effects.shadow.x), 4u);
    if (count == 0u) { return 1.0; }
    let depth = dot(world - effects.eye.xyz, effects.forward.xyz);
    var cascade = count;
    for (var i = 0u; i < count; i = i + 1u) {
        if (depth < effects.splits[i]) {
            cascade = i;
            break;
        }
    }
    if (cascade >= count) { return 1.0; }
    let n = normalize(normal);
    let slope = 1.0 - clamp(abs(dot(n, effects.sun.xyz)), 0.0, 1.0);
    let softness = max(effects.shadow.z, 0.5);
    let texel = 2.0 * effects.texel[cascade];
    let clip = effects.cascades[cascade] * vec4<f32>(world + n * texel * (1.0 + 2.0 * slope + 0.5 * softness), 1.0);
    let uv = clip.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
    if (any(uv < vec2<f32>(0.0)) || any(uv > vec2<f32>(1.0)) || clip.z > 1.0 || clip.z < 0.0) { return 1.0; }
    let radius = softness / (0.5 * effects.shadow.w);
    let turn = 6.2831853 * fract(52.9829189 * fract(dot(floor(frag.xy), vec2<f32>(0.06711056, 0.00583715))));
    var lit = 0.0;
    for (var i = 0; i < 8; i = i + 1) {
        let r = sqrt((f32(i) + 0.5) / 8.0) * radius;
        let angle = f32(i) * 2.3999632 + turn;
        lit = lit + textureSampleCompareLevel(untraced_map, shadow_sampler, uv + vec2<f32>(cos(angle), sin(angle)) * r, cascade, clip.z);
    }
    let last = effects.splits[count - 1u];
    let fade = clamp((last - depth) / (last * 0.1), 0.0, 1.0);
    return mix(1.0, lit / 8.0, fade * effects.shadow.y);
}

fn effects_ray_view_depth(d: f32) -> f32 {
    let v = effects.inv_projection * vec4<f32>(0.0, 0.0, d, 1.0);
    return abs(v.z / v.w);
}

// The mask's pixel of the surface this fragment is on. The mask is a value
// a pixel of the pre-pass: a fragment of another surface there (a
// polygon's edge with the MSAA, a cut-out's edge the pre-pass's alpha test
// left out) took the one behind it, often lit: the edges and a grating's
// wires shone in the lamps' light at night (testers 2026-11-29). Its own
// pixel when the pre-pass drew it there. Else, of the nine, the one on the
// fragment's own face: the depth goes straight over the screen on a flat
// face, so its slope there says the face's depth at the pixels round it.
// None on it (a face narrower than a pixel): the one nearest its depth, one
// the sun's ray was traced from before the others (a face turned away has no
// light of its own to give). By the depth alone an edge's fragment took the
// face behind the edge as often, turned away from the sun: a light line
// along a cab handle's edges, in shadow too (testers 2026-12-25).
// `z` 1 when that is its surface (within 1% of the depth), 0 when none is:
// before the pre-pass's surface (glass, a blended body) or a sliver it has
// not (a fine wire, an edge): then the darkest round it
// (effects_ray_around_at), never a light only the background had. Once a
// fragment (the lamps ask for each of theirs).
var<private> ray_picked: bool = false;
var<private> ray_pick_at: vec3<i32>;

fn effects_ray_pick(frag: vec4<f32>) -> vec3<i32> {
    if (ray_picked) { return ray_pick_at; }
    ray_picked = true;
    // Before any branch on the fragment (a derivative's).
    let slope = vec2<f32>(dpdx(frag.z), dpdy(frag.z));
    let size = vec2<i32>(textureDimensions(ray_mask));
    let p = clamp(vec2<i32>(frag.xy), vec2<i32>(0), size - 1);
    let own = textureLoad(ray_depth, p, 0);
    if (abs(own - frag.z) <= 2e-5 * max(abs(frag.z), 1e-7)) {
        ray_pick_at = vec3<i32>(p, 1);
        return ray_pick_at;
    }
    let z = effects_ray_view_depth(frag.z);
    let within = 0.01 * z + 0.01;
    var on_face = p; // the nearest to the face's plane
    var off_face = 1e9;
    var sunny = p; // the nearest in depth the sun's ray was traced from
    var sunny_gap = 1e9;
    var nearest = p;
    var gap = 1e9;
    for (var y = -1; y <= 1; y = y + 1) {
        for (var x = -1; x <= 1; x = x + 1) {
            let q = clamp(p + vec2<i32>(x, y), vec2<i32>(0), size - 1);
            let d = textureLoad(ray_depth, q, 0);
            let off = abs(d - frag.z - dot(slope, vec2<f32>(q - p)));
            if (off < off_face) {
                off_face = off;
                on_face = q;
            }
            let g = abs(effects_ray_view_depth(d) - z);
            if (g < gap) {
                gap = g;
                nearest = q;
            }
            if (g <= within && g < sunny_gap && (textureLoad(ray_mask, q, 0).a & (1u << 24u)) != 0u) {
                sunny_gap = g;
                sunny = q;
            }
        }
    }
    if (off_face <= 5e-5 * max(abs(frag.z), 1e-7)) {
        ray_pick_at = vec3<i32>(on_face, 1);
    } else if (sunny_gap <= within) {
        ray_pick_at = vec3<i32>(sunny, 1);
    } else {
        ray_pick_at = vec3<i32>(nearest, select(0, 1, gap <= within));
    }
    return ray_pick_at;
}

fn effects_ray_texel(frag: vec4<f32>) -> vec4<u32> {
    return textureLoad(ray_mask, effects_ray_pick(frag).xy, 0);
}

// Pixel `k` of the nine round the fragment's (0 .. 8, its own 4), read
// where it is wanted. Until 2026-12-24 the nine were read once and kept
// for the sun and every lamp (a private array): the shader held them
// through all the lighting, with the rays off too (the code is there
// wherever the video card has ray queries), and a cab's frame took about
// a quarter longer on a Radeon's graphics (docs/benchmark.md).
fn effects_ray_around_at(frag: vec4<f32>, k: i32) -> vec4<u32> {
    let size = vec2<i32>(textureDimensions(ray_mask));
    let p = clamp(vec2<i32>(frag.xy), vec2<i32>(0), size - 1);
    return textureLoad(ray_mask, clamp(p + vec2<i32>(k % 3 - 1, k / 3 - 1), vec2<i32>(0), size - 1), 0);
}

// A texel's light of lamp `key` (index + 1), -1 when it traced no ray to it.
fn effects_ray_lamp_in(t: vec4<u32>, key: u32) -> f32 {
    if ((t.g & 65535u) == key) { return f32((t.r >> 8u) & 255u) / 255.0; }
    if ((t.g >> 16u) == key) { return f32((t.r >> 16u) & 255u) / 255.0; }
    if ((t.b & 65535u) == key) { return f32(t.r >> 24u) / 255.0; }
    return -1.0;
}

// The fragment on a surface the rays were traced from, the sun's ray traced
// there (it faces the sun): the sun's shadow theirs (with the untraced
// cascades'). Facing away the ray pass leaves it to the lighting; foliage
// lit on both sides took its volume's shade from the maps (2026-11-30).
fn effects_ray_on_surface(frag: vec4<f32>) -> bool {
    if (effects.views.w < 0.5) { return false; }
    let pick = effects_ray_pick(frag);
    return pick.z == 1 && (textureLoad(ray_mask, pick.xy, 0).a & (1u << 24u)) != 0u;
}

// 1 lit, 0 something between the point and the sun. Off (views.w 0): 1.
fn effects_ray_shadow(world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    if (effects.views.w < 0.5) { return 1.0; }
    let pick = effects_ray_pick(frag);
    if (pick.z == 1) { return f32(textureLoad(ray_mask, pick.xy, 0).r & 255u) / 255.0; }
    var least = 255u;
    for (var k = 0; k < 9; k = k + 1) { least = min(least, effects_ray_around_at(frag, k).r & 255u); }
    return f32(least) / 255.0;
}

// The sun's colour through glass by rays (1, 1, 1: none, or white light).
fn effects_ray_sun_tint(frag: vec4<f32>) -> vec3<f32> {
    if (effects.views.w < 0.5) { return vec3<f32>(1.0); }
    let a = effects_ray_texel(frag).a;
    return vec3<f32>(f32(a & 255u), f32((a >> 8u) & 255u), f32((a >> 16u) & 255u)) / 255.0;
}

// Whether this pixel's rays went to lamp `index`, else one of the nine
// round it did.
fn effects_ray_has_lamp(index: u32, frag: vec4<f32>) -> bool {
    if (effects.views.w < 0.5) { return false; }
    let key = index + 1u;
    let pick = effects_ray_pick(frag);
    if (pick.z == 1 && effects_ray_lamp_in(textureLoad(ray_mask, pick.xy, 0), key) >= 0.0) { return true; }
    // Not among its three (another pixel's three differ a little): the
    // nine round it. Taken as unshadowed, a lamp one pixel dropped shone
    // through a grating in speckles (testers 2026-11-29).
    for (var k = 0; k < 9; k = k + 1) {
        if (effects_ray_lamp_in(effects_ray_around_at(frag, k), key) >= 0.0) { return true; }
    }
    return false;
}

// A lamp's light by rays (`index` in scene_lights): the mask's when the
// pixel traced this lamp (one of three, on its surface), else the darkest
// of the nine round it that traced it, else none known (1).
fn effects_ray_lamp(index: u32, frag: vec4<f32>) -> f32 {
    if (effects.views.w < 0.5) { return 1.0; }
    let key = index + 1u;
    let pick = effects_ray_pick(frag);
    if (pick.z == 1) {
        let lit = effects_ray_lamp_in(textureLoad(ray_mask, pick.xy, 0), key);
        if (lit >= 0.0) { return lit; }
    }
    var least = 2.0;
    for (var k = 0; k < 9; k = k + 1) {
        let lit = effects_ray_lamp_in(effects_ray_around_at(frag, k), key);
        if (lit >= 0.0) { least = min(least, lit); }
    }
    return select(1.0, least, least <= 1.0);
}

// A colour of lamp `key` (index + 1) for the debug view.
fn effects_ray_key_colour(key: u32) -> vec3<f32> {
    let h = fract(f32(key) * 0.61803399);
    return 0.5 + 0.5 * cos(6.2831853 * (h + vec3<f32>(0.0, 0.333, 0.667)));
}

// The debug views of the shadows by rays (the material check's 7 .. 9):
// 0 the sun (grey its light, through glass its tint; purple over where its
// ray was not traced, the surface facing away: the maps' shadow there);
// 1 the lamps (each traced one its colour, bright lit, dim in shadow;
// black none); 2 whose pixel the fragment took the mask of (green its
// own, yellow a neighbour's, red none: before the surface or a sliver).
fn effects_ray_debug(mode: u32, frag: vec4<f32>) -> vec3<f32> {
    if (effects.views.w < 0.5) { return vec3<f32>(0.3, 0.0, 0.0); }
    let pick = effects_ray_pick(frag);
    let t = textureLoad(ray_mask, pick.xy, 0);
    if (mode == 0u) {
        let tint = vec3<f32>(f32(t.a & 255u), f32((t.a >> 8u) & 255u), f32((t.a >> 16u) & 255u)) / 255.0;
        let sun = vec3<f32>(f32(t.r & 255u) / 255.0) * tint;
        return select(mix(sun, vec3<f32>(0.6, 0.0, 0.6), 0.5), sun, (t.a & (1u << 24u)) != 0u);
    }
    if (mode == 1u) {
        var shown = vec3<f32>(0.0);
        let keys = vec3<u32>(t.g & 65535u, t.g >> 16u, t.b & 65535u);
        for (var k = 0u; k < 3u; k = k + 1u) {
            if (keys[k] == 0u) { continue; }
            let lit = f32((t.r >> (8u * (k + 1u))) & 255u) / 255.0;
            shown = shown + effects_ray_key_colour(keys[k]) * (0.15 + 0.85 * lit);
        }
        return shown;
    }
    let size = vec2<i32>(textureDimensions(ray_mask));
    let own = clamp(vec2<i32>(frag.xy), vec2<i32>(0), size - 1);
    if (pick.z == 0) { return vec3<f32>(0.9, 0.1, 0.1); }
    return select(vec3<f32>(0.95, 0.85, 0.1), vec3<f32>(0.1, 0.8, 0.2), all(pick.xy == own));
}
