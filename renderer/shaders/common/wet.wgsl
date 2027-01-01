// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Wet surfaces (renderer/wet_places.hpp): what the rain does to a surface. How wet
// the place is, how smooth the water on it stands and its ripples come from
// the pass before (effects/wet_mask.wgsl), a value a pixel; here the surface
// takes them by what it is, the same rule for the models and the ground
// (after Lagarde, "Water drop 3b: Physically based wet surfaces", 2013). After
// common/effects_main and common/wet_place.

// How porous: the rougher the more; a metal not at all.
fn wet_porous(material: vec4<f32>) -> f32 { return clamp((material.x - 0.4) * 2.0, 0.0, 1.0) * (1.0 - material.y); }

struct WetSurface {
    base: vec3<f32>,
    material: vec4<f32>,
    n: vec3<f32>,
    sky: f32, // the share of the sky's reflection it keeps
};

// How much of a green a ground's colour (linear) is: grass, 0..1. A grey
// asphalt's greenish shade is none.
fn wet_green(base: vec3<f32>) -> f32 {
    return clamp((base.y - max(base.x, base.z)) / max(base.y, 1e-3) * 6.0 - 0.7, 0.0, 1.0);
}

// The surface `base`, `material` (SurfaceMaterial: roughness, metallic, F0,
// specular), `n` wet as `place` says. `relief`: the texture's brightness here
// over its mean round it: the stones' tops drawn on a flat face shine, the
// gaps between them do not (under 0 earth, which soaks it in). `leaf`: how much of a leaf or grass it is (0..1):
// water runs off it, it hardly darkens and holds no film nor puddle.
fn wet_surface(base: vec3<f32>, material: vec4<f32>, n: vec3<f32>, place: vec4<f32>, relief: f32, leaf: f32) -> WetSurface {
    var out = WetSurface(base, material, n, 1.0);
    // All of it on what lies open to the sky, less on a wall, none beneath.
    let wet = place.x * mix(smoothstep(-0.6, 0.0, n.y) * 0.45, 1.0, smoothstep(0.1, 0.7, n.y));
    // Water in the pores: the light goes round in them longer, so what is
    // dark and coloured grows darker and deeper; a smooth paint hardly, a
    // metal not at all.
    let porous = wet_porous(material);
    out.base = pow(max(base, vec3<f32>(0.0)), vec3<f32>(1.0 + mix(0.5, 0.1, leaf) * porous * wet)) * (1.0 - 0.15 * (1.0 - leaf) * porous * wet);
    if (leaf >= 1.0) { return out; }
    let film = wet * (1.0 - leaf);
    let both = u32(place.y * 255.0 + 0.5);
    let bed = f32(both & 7u) / 7.0;
    // On a bed the stones' tops stand out of a puddle, the water between them.
    let puddle = f32(both >> 3u) / 31.0 * smoothstep(0.96, 0.995, n.y) * (1.0 - leaf) * (1.0 - bed * smoothstep(1.15, 1.6, relief));
    out.material.x = mix(material.x, min(material.x, mix(0.34, 0.11, puddle)), film);
    out.material.z = mix(material.z, 0.02, puddle * film * (1.0 - material.y));
    out.material.w = mix(material.w, max(material.w, mix(clamp(mix(0.5 + 0.5 * relief, relief * max(relief, 0.0), bed), 0.0, 1.0), 1.0, puddle)), film);
    out.n = normalize(mix(n, vec3<f32>(place.z, 1.0, place.w), puddle));
    // On a bed each stone hides half the sky from the next (a lamp shines on
    // their tops all the same); not from the rails there.
    out.sky = 1.0 - 0.8 * film * bed * (1.0 - puddle) * porous;
    return out;
}
