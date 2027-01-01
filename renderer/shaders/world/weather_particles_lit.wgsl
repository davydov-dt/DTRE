// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openRTS's rain and snow in the experimental path's linear HDR frame
// (WeatherParticleRenderer::render with SceneEffects' bind group), after
// common/light_shapes, common/effects_struct and world/weather_particles:
// lit as the surfaces are, in their units (docs/weather.md, "Lit as the
// surfaces are"):
//  - the sky's and the ground's light from the sky's probe (SH9, PBR stage
//    2), all ways round (a flake has no side facing up), through the flake's
//    phase function's bands; RTS's night light where that is more, as the
//    surfaces take it; the old sky light without the probe; the snow lying
//    below as bright as it is (flake_snow_below);
//  - the sun's light (with the sun up) as the surfaces take it, through the clouds' shadow and
//    one look into the sun's shadow maps, by the flake's phase function: half
//    a white sphere's diffuse light, half ice's forward scattering
//    (Henyey-Greenstein, g 0.6), so a flake between the eye and the sun
//    glows instead of showing dark against the sky, and on average shows
//    what a white diffuser does;
//  - the lamps (the nearest few that reach the box of falling snow) by the
//    surfaces' light shapes and fall-off (photometric inverse square, RTS's
//    shapes), linear, unclamped, weaker by day as theirs, by the same phase;
//  - the air between as on the surfaces (aerial perspective, or RTS's fog):
//    the far flakes melt into the haze.
// The lit look's flakes have sizes, shapes, a turn, tumbling and flutter of
// their own (make(..., true)); a flake smaller than a pixel and a half is
// drawn that big, fainter as the area it covers.

@group(1) @binding(0) var<uniform> effects: Effects;
@group(1) @binding(1) var shadow_map: texture_depth_2d_array;
@group(1) @binding(2) var shadow_sampler: sampler_comparison;
@group(1) @binding(8) var cloud_shadow_map: texture_2d<f32>;
@group(1) @binding(9) var cloud_sampler: sampler;
@group(1) @binding(13) var<storage, read> sky_irradiance: array<vec4<f32>, 12>;
// The falling flakes' light lit once each before the scene (vs_light,
// fs_light: WeatherParticleRenderer::light), for vs_baked: a texel a flake.
@group(2) @binding(0) var baked_light: texture_2d<f32>;

struct LitOut {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) @interpolate(flat, first) alpha: f32,
    @location(2) @interpolate(flat, first) kind: f32,
    // The light it sends to the eye (linear, its brightness in it): the
    // lamps'; the sun's before its shadow.
    @location(3) @interpolate(flat, first) lamps: vec3<f32>,
    @location(4) @interpolate(flat, first) sun: vec3<f32>,
    // The air between: rgb what it adds, a what it lets through.
    @location(5) @interpolate(flat, first) haze: vec4<f32>,
    // xyz where it is, w its brightness (the sky's light is taken per pixel).
    @location(6) @interpolate(flat, first) at: vec4<f32>,
    @location(7) @interpolate(flat, first) look: vec4<f32>,
    @location(8) @interpolate(flat, first) span: vec4<f32>,
    @location(9) @interpolate(flat, first) detail: f32,
    // The share of the light behind it it lets through (Made's clear).
    @location(10) @interpolate(flat, first) clear: f32,
};

const pi: f32 = 3.14159265;

fn to_linear(c: vec3<f32>) -> vec3<f32> {
    return pow(max(c, vec3<f32>(0.0)), vec3<f32>(2.2));
}

// What a flake sends towards `to_eye` lit from `to_light` (unit vectors
// from it), as a part of what a white Lambert surface facing that light
// shows: half a white Lambert sphere's light (2/3 with the light behind the
// eye, none straight through), half ice's forward scattering by
// Henyey-Greenstein (g 0.6) times pi; each averages 1/4 over all ways, as a
// white diffuser does. Looking towards the light: 1.25; across: 0.16; with
// it behind the eye: 0.35. The sphere's (sqrt(1 - c^2) + (pi - acos c) c)
// * 2/(3 pi) as its quadratic through its ends and its slope at c = 0
// (within 0.005), HG's power by a square root: per vertex, for each lamp.
fn flake_phase(to_light: vec3<f32>, to_eye: vec3<f32>) -> f32 {
    let c = clamp(dot(to_light, to_eye), -1.0, 1.0);
    let sphere = 0.2122066 + c * (0.3333333 + c * 0.1211268);
    let x = max(1.36 + 1.2 * c, 1e-4); // 1 + g^2 + 2 g c, g 0.6
    let ice = 0.16 * inverseSqrt(x) / x; // (1 - g^2) / (4 x^1.5)
    return mix(sphere, ice, 0.5);
}

// The sky's light near the eye: as open as the sky is round it (a tunnel,
// SceneEffects' openness), as the surfaces near the eye take it.
fn flake_openness(p: vec3<f32>) -> f32 {
    let near = 1.0 - smoothstep(150.0, 400.0, distance(p, effects.eye.xyz));
    return mix(1.0, effects.sky_light.z, near);
}

// The sky's and the ground's light a flake sends to the eye (`to_eye` from
// it): the probe's SH9 seen through the phase function's bands (its Legendre
// moments: 1; half the sphere's -4/9 and ice's 0.6, 0.078; half the
// sphere's 1/16 and ice's 0.36, 0.211), looking back along the eye's ray;
// RTS's night light where that is more (the surfaces' night_light, a
// hemisphere's mean); without the probe the old sky light (experimental.wgsl).
fn flake_sky(to_eye: vec3<f32>, p: vec3<f32>) -> vec3<f32> {
    let luma = vec3<f32>(0.2126, 0.7152, 0.0722);
    let sun_strength = clamp(dot(effects.sun_colour.xyz, luma), 0.0, 1.0);
    if (effects.sky_light.x > 0.5) {
        let n = -to_eye;
        var sky = sky_irradiance[0].xyz * 0.282095;
        sky = sky + (sky_irradiance[1].xyz * n.y + sky_irradiance[2].xyz * n.z + sky_irradiance[3].xyz * n.x) * (0.488603 * 0.0778);
        sky = sky + (sky_irradiance[4].xyz * (1.092548 * n.x * n.y) + sky_irradiance[5].xyz * (1.092548 * n.y * n.z)
            + sky_irradiance[6].xyz * (0.315392 * (3.0 * n.z * n.z - 1.0)) + sky_irradiance[7].xyz * (1.092548 * n.x * n.z)
            + sky_irradiance[8].xyz * (0.546274 * (n.x * n.x - n.y * n.y))) * 0.2113;
        sky = max(sky, vec3<f32>(0.0)) * effects.sky_tune.x;
        let night = effects.haze.xyz * u.lit.z * (1.0 - sun_strength) * 0.775;
        return max(sky, night) * flake_openness(p);
    }
    return effects.haze.xyz * (1.0 - 0.65 * sun_strength) * 0.775 * mix(1.0, u.lit.z, 1.0 - sun_strength);
}

// The sun's direct light only with the sun up: RTS's tables give it before
// sunrise too (a surface facing up takes none then, the flakes took it all:
// yellow specks at dawn); in full from some 3 degrees up (a wall facing it
// takes it all from there; the shadows' maps the rest).
fn sun_up() -> f32 {
    let up = clamp(effects.sun.y / 0.05, 0.0, 1.0);
    return up * up * (3.0 - 2.0 * up);
}

// The snow lying below as a flake at `p` sees it, beyond the probe's ground
// (its reflectance the ground bounce's, some 0.2: a snowfield is 0.8): the
// lower half of the flake's light (its phase function's share there is a
// half within 6 %) from snow as bright as the sky and the sun above make
// it, less the probe's ground there already. Without it the flakes in a
// snowfield stood grey against the trees, darker than the snow lying.
fn flake_snow_below(p: vec3<f32>) -> vec3<f32> {
    if (effects.sky_light.x < 0.5 || u.lying.x <= 0.0) {
        return vec3<f32>(0.0);
    }
    // The SH9's light on a white surface facing up and one facing down.
    let even = sky_irradiance[0].xyz * 0.282095 - (sky_irradiance[6].xyz * 0.315392 + sky_irradiance[8].xyz * 0.546274) * 0.25;
    let odd = sky_irradiance[1].xyz * 0.325735;
    let below = max(even - odd, vec3<f32>(0.0)) * effects.sky_tune.x;
    return max(flake_lying_snow() - below, vec3<f32>(0.0)) * (0.5 * u.lying.x) * flake_openness(p);
}

// The snow lying as bright as the sky and the sun above make it (the
// probe's light on a white surface facing up, by its reflectance).
fn flake_lying_snow() -> vec3<f32> {
    let even = sky_irradiance[0].xyz * 0.282095 - (sky_irradiance[6].xyz * 0.315392 + sky_irradiance[8].xyz * 0.546274) * 0.25;
    let odd = sky_irradiance[1].xyz * 0.325735;
    let above = max(even + odd, vec3<f32>(0.0)) * effects.sky_tune.x;
    let sun = effects.sun_colour.xyz * max(effects.sun.y, 0.0) * effects.cloud_edge.z * sun_up();
    return u.lying.y * (above + sun);
}

// What a flake's plates let through from behind it (lit_colour): the sky's
// probe straight behind it (its radiance, all its bands), the snow lying
// when the eye looks down through it; RTS's night light where that is
// more, as flake_sky. A flake against a sky brighter than the light it
// takes (an overcast's bright horizon over darker snow: it stood grey there,
// "like ash") shows that sky through it in part, as a real one does.
fn flake_window(to_eye: vec3<f32>, p: vec3<f32>) -> vec3<f32> {
    let luma = vec3<f32>(0.2126, 0.7152, 0.0722);
    let sun_strength = clamp(dot(effects.sun_colour.xyz, luma), 0.0, 1.0);
    if (effects.sky_light.x > 0.5) {
        let n = -to_eye;
        var behind = sky_irradiance[0].xyz * 0.282095;
        behind = behind + (sky_irradiance[1].xyz * n.y + sky_irradiance[2].xyz * n.z + sky_irradiance[3].xyz * n.x) * 0.488603;
        behind = behind + sky_irradiance[4].xyz * (1.092548 * n.x * n.y) + sky_irradiance[5].xyz * (1.092548 * n.y * n.z)
            + sky_irradiance[6].xyz * (0.315392 * (3.0 * n.z * n.z - 1.0)) + sky_irradiance[7].xyz * (1.092548 * n.x * n.z)
            + sky_irradiance[8].xyz * (0.546274 * (n.x * n.x - n.y * n.y));
        behind = max(behind, vec3<f32>(0.0)) * effects.sky_tune.x;
        if (u.lying.x > 0.0) {
            behind = mix(behind, flake_lying_snow(), smoothstep(0.0, -0.1, n.y) * u.lying.x);
        }
        let night = effects.haze.xyz * u.lit.z * (1.0 - sun_strength) * 0.775;
        return max(behind, night) * flake_openness(p);
    }
    return effects.haze.xyz * (1.0 - 0.65 * sun_strength) * 0.775 * mix(1.0, u.lit.z, 1.0 - sun_strength);
}

// The sun's light reaching a point of the air: the clouds' shadow
// (effects_cloud_shadow's) and one look into the cab's map or the
// cascade of its depth (no filter: the flakes move).
fn flake_sun_reaches(p: vec3<f32>) -> f32 {
    var lit = effects.cloud_edge.z;
    let strength = effects.cloud_sun.w;
    if (strength > 0.0) {
        let sun = effects.cloud_sun.xyz;
        let d = p - effects.eye.xyz;
        let q = d.xz + sun.xz * ((effects.cloud_area.w - d.y) / max(sun.y, 0.05));
        let uv = (q - effects.cloud_area.xy) / (2.0 * effects.cloud_area.z) + vec2<f32>(0.5);
        let open = smoothstep(effects.cloud_edge.x, effects.cloud_edge.y, textureSampleLevel(cloud_shadow_map, cloud_sampler, uv, 0.0).r);
        lit = effects.cloud_edge.z - strength * (1.0 - open);
    }
    let count = min(u32(effects.shadow.x), 4u);
    if (count == 0u) {
        return lit;
    }
    if (effects.focus_params.x > 0.0) {
        let c = effects.focus * vec4<f32>(p, 1.0);
        if (all(abs(c.xy) < vec2<f32>(1.0 - effects.focus_params.z)) && c.z >= 0.0 && c.z <= 1.0) {
            let uv = c.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
            let shade = textureSampleCompareLevel(shadow_map, shadow_sampler, uv, u32(effects.focus_params.x) - 1u, c.z);
            return lit * mix(1.0, shade, effects.shadow.y);
        }
    }
    let depth = dot(p - effects.eye.xyz, effects.forward.xyz);
    for (var i = 0u; i < count; i = i + 1u) {
        if (depth < effects.splits[i]) {
            let c = effects.cascades[i] * vec4<f32>(p, 1.0);
            let uv = c.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
            if (any(uv < vec2<f32>(0.0)) || any(uv > vec2<f32>(1.0)) || c.z > 1.0 || c.z < 0.0) {
                return lit;
            }
            let shade = textureSampleCompareLevel(shadow_map, shadow_sampler, uv, i, c.z);
            return lit * mix(1.0, shade, effects.shadow.y);
        }
    }
    return lit;
}

// The lamps' light a flake at `p` sends to the eye: each as it lights a
// surface facing it (the surfaces' lamp_light: physical or photometric
// fall-off, else RTS's shape in display space), by the phase function;
// and the snow lying under the flake lit by it as the flake is, facing up,
// to the flake's lower half (flake_snow_below's, for the lamps: without it
// the flakes stood grey over the lit snow under a lamp). Per vertex: what
// can be is skipped before the lamp is read whole.
fn flake_lamps(p: vec3<f32>, to_eye: vec3<f32>) -> vec3<f32> {
    var sum = vec3<f32>(0.0);
    let count = min(u32(u.lamp_count.x), 8u);
    let physical = u.lit.y > 0.5;
    let world = vec4<f32>(p, 1.0);
    let night = 1.0 - effects.lamps.x;
    let below = 0.5 * u.lying.y * u.lying.x;
    for (var k = 0u; k < count; k = k + 1u) {
        // Its strength by day (effects_lamp_by_day's): by day, only those
        // lit by day.
        let flags = i32(u.lights[k].kind.x);
        let by_day = select(night, 1.0, (flags & 128) != 0);
        if (by_day <= 0.0) {
            continue;
        }
        let way = u.lights[k].position - p;
        let far = length(way);
        if (far <= 1e-4) {
            continue;
        }
        let photometric = u.lights[k].ambient.w > 0.5;
        // Beyond its reach (physical_light's, in the lamp's space, rigid or
        // uniformly scaled): none, before the lamp is read whole.
        if ((physical || photometric)
            && far * length(u.lights[k].translation[0].xyz) >= u.lights[k].size.z * (u.lights[k].attenuation.y + u.lights[k].attenuation.z)) {
            continue;
        }
        var light = u.lights[k];
        // The surfaces' facing term (flag 32 off) is 1 for a flake, which
        // faces each lamp: left out, as its second product by the matrix.
        if ((flags & 32) == 0) {
            light.kind.x = light.kind.x + 32.0;
        }
        let to_lamp = way / far;
        var value = vec3<f32>(0.0);
        if (physical || photometric) {
            let s = physical_light(light, world, to_lamp);
            if (s > 0.0) {
                value = select(to_linear(light.diffuse.xyz), light.ambient.xyz, photometric) * s;
            }
        } else {
            let f = light_factor(light, world, to_lamp);
            if (f > 0.0) {
                value = to_linear(light.diffuse.xyz * f);
            }
        }
        if (any(value > vec3<f32>(0.0))) {
            sum = sum + value * by_day * (flake_phase(to_lamp, to_eye) + below * max(to_lamp.y, 0.0));
        }
    }
    return sum;
}

// The horizon behind `ray` (effects_fog_ring's).
fn flake_fog_ring(ray: vec3<f32>, fallback: vec3<f32>) -> vec3<f32> {
    let way = effects.fog_sun.xy;
    let size = length(ray.xz);
    if (dot(way, way) < 0.5 || size < 1e-3) {
        return fallback;
    }
    let s = sqrt(acos(clamp(dot(ray.xz / size, way), -1.0, 1.0)) / 3.14159265) * 11.0;
    let i = min(u32(s), 10u);
    return mix(effects.fog_ring[i].xyz, effects.fog_ring[i + 1u].xyz, clamp(s - f32(i), 0.0, 1.0));
}

// The air between the eye and `p`: rgb the light it adds, a the share of
// the flake's own it lets through. The surfaces' aerial perspective
// (effects_aerial's, its land's end too), else RTS's fog in linear light.
fn flake_haze(p: vec3<f32>) -> vec4<f32> {
    let ray = p - effects.eye.xyz;
    let distance = length(ray);
    if (distance <= 0.0) {
        return vec4<f32>(0.0, 0.0, 0.0, 1.0);
    }
    if (effects.flags.z != 0u) {
        let k = effects.aerial.y;
        var optical = effects.aerial.x * distance;
        let rise = ray.y * k;
        if (abs(rise) > 1e-4) {
            optical = optical * (1.0 - exp(-rise)) / rise;
        }
        let layer = mist_depth(ray);
        let through = exp(-optical);
        let cos_theta = dot(ray / distance, effects.sun.xyz);
        let g = effects.aerial.z;
        let x = max(1.0 + g * g - 2.0 * g * cos_theta, 1e-4);
        let phase = (1.0 - g * g) * inverseSqrt(x) / (12.566371 * x);
        var inscatter = effects.haze.xyz + effects.sun_colour.xyz * phase * effects.aerial.w;
        let sky = flake_fog_ring(ray, effects.horizon.xyz);
        if (effects.fog_sun.x != 0.0 || effects.fog_sun.y != 0.0) {
            inscatter = sky;
        }
        var edge = 0.0;
        if (effects.horizon.w > 0.0) {
            edge = smoothstep(0.75 * effects.horizon.w, effects.horizon.w, distance) * clamp(effects.haze.w, 0.0, 1.0);
        }
        let mist = exp(-layer);
        let hazy = inscatter * (1.0 - through) * mist + mist_colour(inscatter, ray, mist) * (1.0 - mist);
        return vec4<f32>(hazy * (1.0 - edge) + sky * edge, through * mist * (1.0 - edge));
    }
    if (effects.horizon.w <= 0.0) {
        return vec4<f32>(0.0, 0.0, 0.0, 1.0);
    }
    let fog = clamp(effects.haze.w * distance / effects.horizon.w, 0.0, 1.0);
    return vec4<f32>(flake_fog_ring(ray, effects.horizon.xyz) * fog, 1.0 - fog);
}

fn lit_out(made: Made) -> LitOut {
    var out: LitOut;
    out.clip = made.clip;
    out.uv = made.uv;
    out.alpha = made.alpha;
    out.kind = made.kind;
    out.look = made.look;
    out.span = made.span;
    out.detail = made.detail;
    out.clear = made.clear;
    out.haze = vec4<f32>(0.0, 0.0, 0.0, 1.0);
    return out;
}

// The light a particle takes where it is (made): the sun's, the lamps',
// the air's; the sky's and the shadow's per pixel after (lit_colour).
fn lit_light(made: Made) -> LitOut {
    var out = lit_out(made);
    let p = made.p;
    let to_eye = normalize(u.eye.xyz - p);
    out.at = vec4<f32>(p, made.tone);
    // What its plates let through is not scattered (lit_colour's window).
    let scattered = made.tone * (1.0 - made.clear);
    out.sun = effects.sun_colour.xyz * flake_phase(effects.sun.xyz, to_eye) * scattered * sun_up();
    out.lamps = flake_lamps(p, to_eye) * scattered;
    out.haze = flake_haze(p);
    return out;
}

// Each particle lit at its vertices: the drifting snow's and the thrown
// up's always, the falling's when light() did not light them this frame.
@vertex
fn vs_lit(@builtin(vertex_index) vertex: u32) -> LitOut {
    let made = make(vertex, true);
    // The flat values are each triangle's first vertex's: corner 0 of both
    // (render() draws a quad's corners 0 1 2, 0 2 5). The light is taken
    // there alone.
    if (made.alpha <= 0.0 || vertex % 6u != 0u) {
        return lit_out(made);
    }
    return lit_light(made);
}

// Whether a flake at `p` may be seen this frame: in the view with a tenth
// and a metre round it (a streak's length, a big flake's size), or within
// two metres of the eye.
fn may_be_seen(p: vec3<f32>) -> bool {
    if (distance(p, u.eye.xyz) < 2.0) {
        return true;
    }
    let c = u.view_projection * vec4<f32>(p, 1.0);
    let across = u.eye_vel.w / max(u.params.z, 1e-3); // projection[0][0]
    return c.w > 0.0 && abs(c.x) <= c.w * 1.1 + across && abs(c.y) <= c.w * 1.1 + u.eye_vel.w;
}

// The falling flakes lit once each (light()): a point a flake that may be
// seen into its texel of the light's texture, its whole light there
// (lit_colour); the rest left unlit (vs_baked hides them).
@vertex
fn vs_light(@builtin(vertex_index) i: u32) -> LitOut {
    let made = make(i * 6u, true);
    if (made.alpha <= 0.0 || !may_be_seen(made.p)) {
        var none = lit_out(made);
        none.clip = vec4<f32>(2.0, 2.0, 0.0, 1.0);
        return none;
    }
    var out = lit_light(made);
    let width = u32(u.baked.x);
    out.clip = vec4<f32>((f32(i % width) + 0.5) / u.baked.x * 2.0 - 1.0, 1.0 - (f32(i / width) + 0.5) / u.baked.y * 2.0, 0.0, 1.0);
    return out;
}

// The falling flakes drawn with the light light() gave them (a 1: lit;
// none: out of sight, not drawn).
@vertex
fn vs_baked(@builtin(vertex_index) vertex: u32) -> LitOut {
    let made = make(vertex, true);
    if (made.alpha <= 0.0) {
        return lit_out(made);
    }
    let i = vertex / 6u;
    let width = u32(u.baked.x);
    let light = textureLoad(baked_light, vec2<u32>(i % width, i / width), 0);
    if (light.a < 0.5) {
        return lit_out(hidden());
    }
    var out = lit_out(made);
    out.lamps = light.rgb;
    return out;
}

// The mask's (render_mask): the same particles, no light.
@vertex
fn vs_lit_mask(@builtin(vertex_index) vertex: u32) -> LitOut {
    return lit_out(make(vertex, true));
}

// A flake's own shape at `q` (in its radii from its middle; a streak's
// middle part taken as its head): turned, mirrored and narrowed as it
// tumbles (look), an outline of two or three broad lobes and five to seven
// small ones from its seed, soft at its edge, thinner at its rim: an
// irregular clump of crystals rather than a disc.
fn flake_shape(q: vec2<f32>, look: vec4<f32>) -> f32 {
    var t = vec2<f32>(look.x * q.x - look.y * q.y, look.y * q.x + look.x * q.y);
    t.x = select(t.x, -t.x, look.z < 0.0);
    t.y = t.y / max(abs(look.z), 0.3);
    let r = length(t);
    if (r >= 1.0) {
        return 0.0;
    }
    let s = fract(look.w * vec4<f32>(1.0, 13.0, 171.0, 2203.0));
    let k1 = 2.0 + floor(s.x * 2.0);
    let k2 = 5.0 + floor(s.y * 3.0);
    let a1 = 0.06 + 0.1 * s.z;
    let a2 = 0.04 + 0.06 * s.w;
    let angle = atan2(t.y, t.x);
    let outline = (1.0 + a1 * cos(k1 * angle + 6.2831853 * s.w) + a2 * cos(k2 * angle + 6.2831853 * s.y)) / (1.0 + a1 + a2);
    let inner = r / outline;
    let body = 1.0 - smoothstep(0.7, 1.0, inner);
    return body * (0.8 + 0.2 * (1.0 - inner * inner));
}

// How much of the pixel it covers (particle_alpha's, the falling flakes
// their own shapes when big enough).
fn lit_alpha(input: LitOut) -> f32 {
    if (input.kind > 1.5) {
        let r = length(input.uv);
        let soft = 1.0 - smoothstep(0.0, 1.0, r);
        return soft * soft * input.alpha;
    }
    if (input.kind > 0.5) {
        let soft = 1.0 - smoothstep(0.35, 1.0, length(input.uv));
        if (input.detail < 0.0) {
            return soft * 0.9 * input.alpha;
        }
        // The soft dot covers as much as the shapes do on average (a third
        // of its square), so a flake growing into its shape keeps its weight.
        var a = soft * 0.9;
        if (input.detail > 0.0) {
            let y = (input.uv.y * 0.5 + 0.5) * input.span.x;
            let q = vec2<f32>(input.uv.x * input.span.w, y - clamp(y, input.span.y, input.span.z));
            a = mix(soft, flake_shape(q, input.look), input.detail);
        }
        return a * input.alpha;
    }
    let across = 1.0 - abs(input.uv.x);
    let along = 1.0 - abs(input.uv.y);
    return across * smoothstep(0.0, 0.35, along) * 0.55 * input.alpha;
}

// What a particle (lit_light) sends to the eye with the air between: the
// sky's light, the snow's below and the sun's shadow added.
fn lit_colour(input: LitOut) -> vec3<f32> {
    let p = input.at.xyz;
    let to_eye = normalize(u.eye.xyz - p);
    // Scattered (its brightness in it) and let through from behind.
    var light = input.lamps + (flake_sky(to_eye, p) + flake_snow_below(p)) * (input.at.w * (1.0 - input.clear));
    if (input.clear > 0.0) {
        light = light + flake_window(to_eye, p) * input.clear;
    }
    if (any(input.sun > vec3<f32>(0.0))) {
        light = light + input.sun * flake_sun_reaches(p);
    }
    return light * input.haze.w + input.haze.xyz;
}

@fragment
fn fs_lit(input: LitOut) -> @location(0) vec4<f32> {
    let a = lit_alpha(input);
    if (a <= 0.002) {
        discard;
    }
    return vec4<f32>(lit_colour(input) * a, a);
}

@fragment
fn fs_light(input: LitOut) -> @location(0) vec4<f32> {
    return vec4<f32>(lit_colour(input), 1.0);
}

@fragment
fn fs_baked(input: LitOut) -> @location(0) vec4<f32> {
    let a = lit_alpha(input);
    if (a <= 0.002) {
        discard;
    }
    return vec4<f32>(input.lamps * a, a);
}

@fragment
fn fs_mask_lit(input: LitOut) -> @location(0) vec4<f32> {
    let a = lit_alpha(input);
    if (a <= 0.002) {
        discard;
    }
    return vec4<f32>(clamp(a * 2.5, 0.0, 1.0));
}

