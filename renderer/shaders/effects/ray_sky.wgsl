// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The sky and the light thrown back, by rays (the light by rays' first two
// steps): from each pixel of the camera's pre-pass depth, rays into the
// hemisphere over its surface, cosine-weighted (as light falls on it).
// Each pixel of a 5 x 5 block takes another of 25 radius bands
// (effects.rays.y rays a pixel, 25 of them a block: the blur's box,
// effects/ray_sky_blur, takes them all, as the sun's points in
// effects/ray_shadow), turned and moved within its band by the frame
// (effects.rays.w, effects.sky_history.z) and by the pixel (a hash, white
// noise): the frames averaged (effects/ray_sky_keep) take them all ways, and
// what one frame's rays miss is noise from pixel to pixel the denoiser
// (effects/ray_sky_denoise) takes away. Turned alike over the frame, they
// missed alike: a small bright thing's light thrown back in spokes, a thin
// thing's shade in stripes. Turned by interleaved gradient noise (Jimenez
// 2014) until 2026-12-06: its pattern, through the blur's box, made
// diagonal stripes that ran over a surface frame by frame, and a surface
// just come into view (a fast turn) showed them till the frames had
// averaged them out (testers 2026-12-06: the light "in waves" for a third
// of a second); white noise has no pattern to run, the denoiser takes it
// away at once, and the frames averaged come out the same.
//
// The sky: of the rays going up, the light they let by within effects.rays.z
// metres (light_through: glass lets it by, its colour's brightness) is the
// share of the sky the surface sees. A ray down meets the ground, whose
// light the sky's (its lower half) has already.
//
// The light thrown back (effects.light.x): where a ray meets something, that
// point's light as the last frame had it (effects/radiance_keep: the lamps,
// the sun, the sky, the cab's lamps on it, all lit as drawn), where the last
// frame saw it (the point that far from its eye; a point of the car the eye
// rides in moved with it, effects.previous_riding). With the light kept in
// the world (effects.cache.x, effects/radiance_cache_common) its cell's
// light where the last frame did not see that very face (kept_face). The
// cells first for all until 2026-12-25: a cell is 1.5 to 3 % of the distance
// wide (a metre at 40 m), and a rail or a platform's edge a hand away lit the
// ballast as bright as the brightest thing in its cell. A ray up: its light, in
// place of the sky's there. A ray down: its light, less the ground's the
// sky's light has (the blur takes that off), so a platform under its lamps
// lights a car's side at night, the ground in a car's shade lights it less.
//
// Written for the blur, sums of this pixel's rays:
//   sky_raw: r the sky's light let by (rays up), g the rays up, b the rays
//     down that met something the last frame saw, a the rays down that met
//     something (seen or not; faded as the light);
//   thrown_up: rgb the light of the rays up that met something the last
//     frame saw, a those rays;
//   thrown_down: rgb the light of the rays down that met something the last
//     frame saw, a the rays up that met something (seen or not: the seen
//     ones' light stands for the rest).
// Past sky_far metres none (the sky 1, no light thrown back): the distance
// keeps GTAO's and the sky's openness.

@group(0) @binding(3) var sky_raw: texture_storage_2d<rgba16float, write>;
@group(0) @binding(4) var thrown_up: texture_storage_2d<rgba16float, write>;
@group(0) @binding(5) var thrown_down: texture_storage_2d<rgba16float, write>;
@group(0) @binding(6) var kept_light: texture_2d<f32>;
// The surface's normal for the denoiser (effects/ray_sky_denoise; 0: none, the
// sky or past sky_far).
@group(0) @binding(11) var guide: texture_storage_2d<rgba8snorm, write>;
// The scene, the depth, the cut-outs and ray_meets: effects/ray_common.

const sky_far = 400.0;
const sky_fade = 300.0;

// An orthonormal basis around `n` (Duff et al. 2017, without a branch's
// seam): its columns across, along, n.
fn basis_of(n: vec3<f32>) -> mat3x3<f32> {
    let s = select(-1.0, 1.0, n.z >= 0.0);
    let a = -1.0 / (s + n.z);
    let b = n.x * n.y * a;
    return mat3x3<f32>(vec3<f32>(1.0 + s * n.x * n.x * a, s * b, -s * n.x), vec3<f32>(b, s + n.y * n.y * a, -n.y), n);
}

// The PCG hash (Jarzynski and Olano 2020, "Hash Functions for GPU
// Rendering").
fn pcg_hash(v: u32) -> u32 {
    let state = v * 747796405u + 2891336453u;
    let word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// White noise 0..1 at pixel `p` (`salt`: another one there).
fn white_noise(p: vec2<i32>, salt: u32) -> f32 {
    return f32(pcg_hash(pcg_hash(pcg_hash(u32(p.x)) + u32(p.y)) + salt) >> 8u) / 16777216.0;
}

// The last frame's light at `point` (as it was then) where it saw it
// there: rgb, a 1 seen on a train (effects/radiance_keep), 2 seen elsewhere,
// 0 not seen.
fn kept_where(point: vec3<f32>) -> vec4<f32> {
    let clip = effects.previous_clip * vec4<f32>(point, 1.0);
    if (clip.w <= 0.0) { return vec4<f32>(0.0); }
    let ndc = clip.xy / clip.w;
    if (any(abs(ndc) > vec2<f32>(1.0))) { return vec4<f32>(0.0); }
    let size = vec2<i32>(textureDimensions(kept_light));
    let uv = vec2<f32>(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    let texel = textureLoad(kept_light, clamp(vec2<i32>(uv * vec2<f32>(size)), vec2<i32>(0), size - 1), 0);
    let far = distance(point, effects.previous_eye.xyz);
    if (texel.a == 0.0 || abs(abs(texel.a) - far) > 0.03 * far + 0.08) { return vec4<f32>(0.0); }
    return vec4<f32>(texel.rgb, select(2.0, 1.0, texel.a < 0.0));
}

// The last frame's light at `point`: rgb, a 1 seen. Where it was if it rides
// with the eye (the cab, its car) when a train's was there, else where it
// was if it stood still. Tried still first, a point of the cab passed for
// still while the step a frame was short (its desk and walls along the way:
// the same surface, a little further on): at 120 fps the light was read off
// the wrong place, a screen's glow on the desk patchy, a panel lit by its
// own gauges; at 30 the step was too long to pass (testers 2026-12-03).
fn kept_at(point: vec3<f32>) -> vec4<f32> {
    let riding = kept_where((effects.previous_riding * vec4<f32>(point, 1.0)).xyz);
    if (riding.a > 0.5 && riding.a < 1.5) { return vec4<f32>(riding.rgb, 1.0); }
    let still = kept_where(point);
    if (still.a > 0.5) { return vec4<f32>(still.rgb, 1.0); }
    return vec4<f32>(riding.rgb, select(0.0, 1.0, riding.a > 0.5));
}

// The last frame's light at `point`, of the very face there (its normal):
// rgb, a 1 where the eye saw it - the face towards it, the frame's point
// within a pixel or two along it (kept_where's 3 % let by what lay behind a
// post, a car's far side); else a 0.
fn kept_face_where(point: vec3<f32>, normal: vec3<f32>, trains: bool) -> vec4<f32> {
    let to_eye = effects.previous_eye.xyz - point;
    let far = length(to_eye);
    let slant = dot(normal, to_eye) / far;
    if (slant < 0.05) { return vec4<f32>(0.0); }
    let clip = effects.previous_clip * vec4<f32>(point, 1.0);
    if (clip.w <= 0.0) { return vec4<f32>(0.0); }
    let ndc = clip.xy / clip.w;
    if (any(abs(ndc) > vec2<f32>(1.0))) { return vec4<f32>(0.0); }
    let size = vec2<i32>(textureDimensions(kept_light));
    let uv = vec2<f32>(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    let texel = textureLoad(kept_light, clamp(vec2<i32>(uv * vec2<f32>(size)), vec2<i32>(0), size - 1), 0);
    // Two of its texels, along the face.
    let along = far * 4.0 * abs(effects.inv_projection[1][1]) / f32(size.y) / max(slant, 0.1);
    if (texel.a == 0.0 || (texel.a < 0.0) != trains || abs(abs(texel.a) - far) > 0.02 + 0.0005 * far + along) { return vec4<f32>(0.0); }
    return vec4<f32>(texel.rgb, 1.0);
}

// A train's point where the car the eye rides in had it, else where it stood
// (kept_at's order).
fn kept_face(point: vec3<f32>, normal: vec3<f32>) -> vec4<f32> {
    let riding = kept_face_where((effects.previous_riding * vec4<f32>(point, 1.0)).xyz, normal, true);
    if (riding.a > 0.5) { return riding; }
    return kept_face_where(point, normal, false);
}

@compute @workgroup_size(8, 8)
fn ray_sky(@builtin(global_invocation_id) id: vec3<u32>) {
    // The rays' grid (sky_raw): the frame's pixels or every second one on
    // each axis (effects.light.y, SceneEffectSettings::ray_sky_half); its
    // pixel `p` stands for the frame's `f`, its 2 x 2 block's top left.
    let dims = textureDimensions(sky_raw);
    if (id.x >= dims.x || id.y >= dims.y) { return; }
    let p = vec2<i32>(id.xy);
    let full = vec2<i32>(textureDimensions(scene_depth));
    let f = min(p * max(i32(effects.light.y + 0.5), 1), full - vec2<i32>(1));
    let size = vec2<f32>(full);
    let d = textureLoad(scene_depth, f, 0);
    // The sky itself: cleared to the far plane.
    let none = vec4<f32>(0.0);
    if (d == 0.0 || d == 1.0) {
        textureStore(sky_raw, p, vec4<f32>(1.0, 1.0, 0.0, 0.0));
        textureStore(thrown_up, p, none);
        textureStore(thrown_down, p, none);
        textureStore(guide, p, none);
        return;
    }
    let world = world_at(f, size);
    let far = distance(world, effects.eye.xyz);
    if (far >= sky_far) {
        textureStore(sky_raw, p, vec4<f32>(1.0, 1.0, 0.0, 0.0));
        textureStore(thrown_up, p, none);
        textureStore(thrown_down, p, none);
        textureStore(guide, p, none);
        return;
    }
    let to_eye = normalize(effects.eye.xyz - world);
    // A thin thing (a wire, a rail's edge, a post far off): on an axis both
    // neighbours well behind it. Its normal from them is none; it faces the
    // eye instead (its rays went along it, into its own tube: the wires were
    // dark).
    let last = full - 1;
    let behind = 1.0 + 0.05;
    let thin_x = distance(world_at(min(f + vec2<i32>(1, 0), last), size), effects.eye.xyz) > far * behind
        && distance(world_at(max(f - vec2<i32>(1, 0), vec2<i32>(0)), size), effects.eye.xyz) > far * behind;
    let thin_y = distance(world_at(min(f + vec2<i32>(0, 1), last), size), effects.eye.xyz) > far * behind
        && distance(world_at(max(f - vec2<i32>(0, 1), vec2<i32>(0)), size), effects.eye.xyz) > far * behind;
    let n = select(surface_normal(f, world, size), to_eye, thin_x || thin_y);
    // Off the surface as the shadows' rays (effects/ray_shadow).
    let pixel = far * 2.0 * abs(effects.inv_projection[1][1]) / size.y;
    let lift = 0.02 + pixel;
    let base = world + n * lift + to_eye * (0.25 * pixel);
    let around = basis_of(n);
    let thrown = effects.light.x > 0.5;

    // Pixel p's place in its 5 x 5 block, as the sun's points: any block
    // has all 25, any 5 of a row or a column every radius band; another each
    // frame (7 on: all 25 in as many frames), so a pixel's own frames
    // averaged have every band too.
    let x = u32(p.x) % 5u;
    let y = u32(p.y) % 5u;
    let i = (5u * ((x + 2u * y) % 5u) + y + 7u * (effects.cache.y % 25u)) % 25u;
    let count = max(u32(effects.rays.y), 1u);
    let total = f32(25u * count);
    // This pixel's own turn and place within its bands, beside the frame's.
    let own_turn = white_noise(p, 0u);
    let own_place = white_noise(p, 1u);
    var seen = 0.0;
    var up = 0.0;
    var up_light = vec3<f32>(0.0);
    var up_seen = 0.0;
    var up_met = 0.0;
    var down_light = vec3<f32>(0.0);
    var down_seen = 0.0;
    var down_met = 0.0;
    for (var k = 0u; k < count; k = k + 1u) {
        // Points of a golden-angle spiral, even over the disc, lifted onto
        // the hemisphere: cosine-weighted directions (Malley).
        let j = f32(i + 25u * k);
        let r = sqrt((j + fract(effects.sky_history.z + own_place)) / total);
        let a = 6.2831853 * (effects.rays.w + own_turn) + 2.3999632 * j;
        let towards = around * vec3<f32>(cos(a) * r, sin(a) * r, sqrt(max(1.0 - r * r, 0.0)));
        let going_up = towards.y > 0.0;
        // Without the light thrown back a ray down has nothing to find.
        if (!going_up && !thrown) { continue; }
        let meets = ray_meets(base, towards, effects.rays.z, far > cut_out_reach, 0u, thrown, ray_mask_shadows);
        if (going_up) {
            up = up + 1.0;
            if (meets.at < 0.0) { seen = seen + dot(meets.through, vec3<f32>(0.2126, 0.7152, 0.0722)); }
        }
        if (!thrown || meets.at < 0.0) { continue; }
        // The last frame's where the eye saw this very face (effects/ray_hit
        // knows its normal); else the light kept in the world
        // (effects/radiance_cache_common: what is off the screen or hidden
        // too; the cell of the surface met, its normal's face, made with its
        // material); else the last frame's near there; else an unlit
        // surface's own light.
        let hit = base + towards * meets.at;
        let surface = ray_surface(meets, towards);
        var met = vec4<f32>(0.0);
        if (surface.known.x == 1u) { met = kept_face(hit, surface.normal); }
        if (met.a < 0.5) {
            met = cache_light_at(hit, towards, vec2<f32>(white_noise(p, 2u + 2u * k), white_noise(p, 3u + 2u * k)), true,
                                 select(vec3<f32>(0.0), surface.normal, surface.known.x == 1u),
                                 vec4<f32>(surface.albedo, f32(surface.known.y)), surface.emission);
        }
        if (met.a < 0.5) { met = kept_at(hit); }
        if (met.a < 0.5) { met = ray_surface_own_light(surface); }
        if (going_up) {
            up_met = up_met + 1.0;
            up_light = up_light + met.rgb * meets.through;
            up_seen = up_seen + met.a;
        } else {
            down_met = down_met + 1.0;
            if (met.a > 0.5) {
                down_seen = down_seen + 1.0;
                down_light = down_light + met.rgb * meets.through;
            }
        }
    }
    // Faded out towards sky_far: the sky 1, nothing thrown back.
    let keep = 1.0 - smoothstep(sky_fade, sky_far, far);
    textureStore(sky_raw, p, vec4<f32>(mix(up, seen, keep), up, down_seen, down_met * keep));
    textureStore(thrown_up, p, vec4<f32>(up_light * keep, up_seen));
    textureStore(thrown_down, p, vec4<f32>(down_light, up_met));
    textureStore(guide, p, vec4<f32>(n, 0.0));
}
