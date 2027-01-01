// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The mist's layer on the ground (renderer/mist.hpp), summed along a ray in
// closed form: no steps, no noise, nothing to flicker. After effects_struct,
// `effects` bound.

const mist_near: f32 = 90.0; // m (mist.hpp)
const mist_shares = vec3<f32>(0.24, 0.18, 0.12); // of the waves (mist_waves)

// The layer's share of its ground's thickness, on the mean along a ray from
// the eye `rise` layer heights up.
fn mist_share(rise: f32) -> f32 {
    let ends = vec2<f32>(effects.mist.z, effects.mist.z + rise);
    // Below a height, in layer heights: all of it under the base, thinning
    // by e over each above.
    let below = min(ends, vec2<f32>(0.0)) - exp(-max(ends, vec2<f32>(0.0)));
    return select((below.y - below.x) / rise, exp(-max(ends.x, 0.0)), abs(rise) < 1e-3);
}

// The colour the mist's layer scatters in, `sky` the horizon's behind it and
// `through` what it lets through. A thin mist shines with the whole sky's
// cold light: a bluish grey as bright as the horizon opposite the sun. The
// thicker it is, the more it takes the horizon's own colour behind it, warm
// towards a low sun: the far land sinks into the sky. (At first the
// horizon's all over: over a sunrise a slope in the shade 40 m off came out
// a brown dust.)
fn mist_colour(sky: vec3<f32>, ray: vec3<f32>, through: f32) -> vec3<f32> {
    let light = vec3<f32>(0.2126, 0.7152, 0.0722);
    let behind = dot(sky, light);
    let deep = (1.0 - through) * (1.0 - through);
    let opposite = min(dot(effects.fog_ring[11].xyz, light), behind);
    let cold = mix(opposite, behind, deep) * vec3<f32>(0.87, 1.0, 1.17);
    let to_sun = max(dot(ray.xz, effects.fog_sun.xy), 0.0) / max(length(ray), 1e-3);
    // effects.mist_z.w: how much of the sun is up. Before it the mist is cold towards
    // it too (warmed by the horizon alone a slope in the shade came out brown).
    return mix(cold, sky, min(deep * (0.6 + 4.0 * effects.mist_z.w * to_sun * to_sun * to_sun), 0.6));
}

// The optical depth of the mist between the eye and `ray` from it: the damp
// in all the air and the layer, its waves (exp(s t) sin(p + w t)) summed over
// the ray too. Near the eye it hardly shows and gathers from some 100 m on
// (mist_near): as thick at 30 m as at 300 it only soiled what stands near.
fn mist_depth(ray: vec3<f32>) -> f32 {
    if (effects.mist.x + effects.mist_x.w <= 0.0) { return 0.0; } // a clear day
    let rise = ray.y * effects.mist.y;
    let low = max(effects.mist.z, 0.0);
    let s = low - max(effects.mist.z + rise, 0.0);
    let w = effects.mist_x.xyz * ray.x + effects.mist_z.xyz * ray.z;
    let p = effects.mist_phase.xyz;
    let size = s * s + w * w;
    let along = (exp(s) * (s * sin(p + w) - w * cos(p + w)) - s * sin(p) + w * cos(p)) / max(size, vec3<f32>(1e-2));
    let waves = select(along, exp(0.5 * s) * sin(p + 0.5 * w), size < vec3<f32>(1e-2));
    let layer = effects.mist.x * max(mist_share(rise) + exp(-low) * dot(waves, mist_shares), 0.0);
    let distance = length(ray);
    let depth = (effects.mist_x.w + layer) * distance * distance / (distance + mist_near);
    // Never over effects.mist.w: a morning's far land stays seen.
    return depth * effects.mist.w / (depth + effects.mist.w);
}
