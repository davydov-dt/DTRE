// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Reflections by rays (2026-12-10; docs/ray-tracing.md, "Reflections by
// rays"): what a glossy surface reflects, traced from each pixel of the
// camera's pre-pass, in place of the sky's probe alone.
//
// The surface (`surfaces`, written by the pre-pass: model/depth.wgsl's
// fs_surfaces*): its normal, roughness and how much it reflects. A pixel
// that reflects (rougher than effects.reflect.y, further than
// reflect_far, or reflecting nothing: none traced) takes one ray a frame,
// its way picked from the visible normals of its roughness (Heitz 2018,
// "Sampling the GGX Distribution of Visible Normals"; written from the
// paper), another each frame (white noise, the PCG hash): the frames
// averaged (effects/ray_reflect_keep) and the edge-aware filter
// (effects/ray_reflect_denoise) make the lobe's blur of it.
//
// The ray goes on the screen first (screen-space reflections): along its
// line on the screen through this frame's pre-pass depth, until it passes
// behind a surface by less than that surface is thick (it met it), leaves
// the screen or passes behind something further (what is behind is not on
// the screen). A surface met takes the light the last frame had there
// (`reflect_source`, keep_frame's frame at its size, where it saw that
// point), else its cell's in the light kept in the world. Not met that way
// (off the screen, hidden, the last frame did not see it), the ray goes
// through the scene (ray_meets, the nearest thing): what it meets takes the
// last frame's light, else its cell's, else its own light (a lit window),
// else its material's albedo in the sky's light. Nothing met within
// effects.reflect.z metres: the sky, which the main pass takes from its
// probe the way the surface reflects most.
//
// Written: rgb the light met (through any glass), a the share of the
// reflection it stands for (1 met; a ray to the sky: what the glass on its
// way takes; the main pass takes the probe for the rest), -1 none traced.

@group(0) @binding(3) var reflect_raw: texture_storage_2d<rgba16float, write>;
@group(0) @binding(4) var surfaces: texture_2d<f32>;
@group(0) @binding(5) var reflect_source: texture_2d<f32>;
// The scene, the depth, the cut-outs and ray_meets: effects/ray_common; the
// cells: effects/radiance_cache_common; the surface met: effects/ray_hit.

// Past this far from the eye no reflection is traced (a glossy surface's
// reflection there a few pixels).
const reflect_far = 250.0;
const reflect_luma = vec3<f32>(0.2126, 0.7152, 0.0722);
// The steps on the screen at most, and their binary search's.
const reflect_steps = 48u;
const reflect_refine = 5u;

// The PCG hash (Jarzynski and Olano 2020).
fn reflect_hash(v: u32) -> u32 {
    let state = v * 747796405u + 2891336453u;
    let word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// White noise 0..1 at pixel `p`, another for each `salt`.
fn reflect_noise(p: vec2<i32>, salt: u32) -> f32 {
    return f32(reflect_hash(reflect_hash(reflect_hash(u32(p.x)) + u32(p.y)) + salt) >> 8u) / 16777216.0;
}

// A normal packed octahedrally (model/depth.wgsl's surface_pack_normal).
fn reflect_unpack_normal(e: vec2<f32>) -> vec3<f32> {
    var n = vec3<f32>(e, 1.0 - abs(e.x) - abs(e.y));
    let t = max(-n.z, 0.0);
    n.x = n.x + select(t, -t, n.x >= 0.0);
    n.y = n.y + select(t, -t, n.y >= 0.0);
    return normalize(n);
}

// An orthonormal basis around `n` (Duff et al. 2017): its columns across,
// along, n.
fn reflect_basis(n: vec3<f32>) -> mat3x3<f32> {
    let s = select(-1.0, 1.0, n.z >= 0.0);
    let a = -1.0 / (s + n.z);
    let b = n.x * n.y * a;
    return mat3x3<f32>(vec3<f32>(1.0 + s * n.x * n.x * a, s * b, -s * n.x), vec3<f32>(b, s + n.y * n.y * a, -n.y), n);
}

// A normal of the microfacets the eye sees (`v` towards the eye, in the
// surface's space: z its normal), by GGX of `alpha` (Heitz 2018, section 4).
fn reflect_visible_normal(v: vec3<f32>, alpha: f32, u: vec2<f32>) -> vec3<f32> {
    let vh = normalize(vec3<f32>(alpha * v.x, alpha * v.y, v.z));
    let across2 = vh.x * vh.x + vh.y * vh.y;
    let t1 = select(vec3<f32>(1.0, 0.0, 0.0), vec3<f32>(-vh.y, vh.x, 0.0) * inverseSqrt(across2), across2 > 1e-10);
    let t2 = cross(vh, t1);
    let r = sqrt(u.x);
    let phi = 6.2831853 * u.y;
    let p1 = r * cos(phi);
    let s = 0.5 * (1.0 + vh.z);
    let p2 = (1.0 - s) * sqrt(max(1.0 - p1 * p1, 0.0)) + s * r * sin(phi);
    let nh = p1 * t1 + p2 * t2 + sqrt(max(1.0 - p1 * p1 - p2 * p2, 0.0)) * vh;
    return normalize(vec3<f32>(alpha * nh.x, alpha * nh.y, max(nh.z, 0.0)));
}

// The distance along the eye's forward of a pre-pass depth (reversed Z).
fn reflect_view_depth(d: f32) -> f32 {
    let z = effects.inv_projection[2].z * d + effects.inv_projection[3].z;
    let w = effects.inv_projection[2].w * d + effects.inv_projection[3].w;
    return abs(z / w);
}

// A point's place on the screen, in pixels.
fn reflect_pixel_of(clip: vec4<f32>, size: vec2<f32>) -> vec2<f32> {
    let ndc = clip.xy / clip.w;
    return vec2<f32>(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * size;
}

// The last frame's light at `point` (reflect_source: the frame drawn, a its
// point's distance from the eye, less than 0 a train's) where it saw that
// point: rgb, a 1 seen on a train, 2 elsewhere, 0 not seen.
fn reflect_kept_where(point: vec3<f32>) -> vec4<f32> {
    let clip = effects.previous_clip * vec4<f32>(point, 1.0);
    if (clip.w <= 0.0) { return vec4<f32>(0.0); }
    let ndc = clip.xy / clip.w;
    if (any(abs(ndc) > vec2<f32>(1.0))) { return vec4<f32>(0.0); }
    let size = vec2<i32>(textureDimensions(reflect_source));
    let uv = vec2<f32>(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    let texel = textureLoad(reflect_source, clamp(vec2<i32>(uv * vec2<f32>(size)), vec2<i32>(0), size - 1), 0);
    let far = distance(point, effects.previous_eye.xyz);
    if (texel.a == 0.0 || abs(abs(texel.a) - far) > 0.02 * far + 0.05) { return vec4<f32>(0.0); }
    return vec4<f32>(texel.rgb, select(2.0, 1.0, texel.a < 0.0));
}

// The last frame's light at `point`: rgb, a 1 seen. A point of the car the
// eye rides in where the car took it, else where it stood (as
// effects/ray_sky's kept_at).
fn reflect_kept_at(point: vec3<f32>) -> vec4<f32> {
    if (effects.reflect_frames.w < 0.5) { return vec4<f32>(0.0); }
    let riding = reflect_kept_where((effects.previous_riding * vec4<f32>(point, 1.0)).xyz);
    if (riding.a > 0.5 && riding.a < 1.5) { return vec4<f32>(riding.rgb, 1.0); }
    let still = reflect_kept_where(point);
    if (still.a > 0.5) { return vec4<f32>(still.rgb, 1.0); }
    return vec4<f32>(riding.rgb, select(0.0, 1.0, riding.a > 0.5));
}

// Along the screen from `origin` going `towards`: x, y the pixel met, z 1
// met, 0 not (off the screen, behind something, too short a way).
fn reflect_on_screen(origin: vec3<f32>, towards: vec3<f32>, size: vec2<f32>, jitter: f32) -> vec3<i32> {
    let none = vec3<i32>(0);
    var length = effects.reflect.z;
    // No further than the near plane's side of the eye.
    let depth0 = dot(origin - effects.eye.xyz, effects.forward.xyz);
    let rate = dot(towards, effects.forward.xyz);
    let near = effects.eye.w * 2.0;
    if (rate < 0.0) { length = min(length, (depth0 - near) / -rate); }
    if (length <= 0.01) { return none; }
    let c0 = effects.world_clip * vec4<f32>(origin, 1.0);
    let c1 = effects.world_clip * vec4<f32>(origin + towards * length, 1.0);
    if (c0.w <= 0.0 || c1.w <= 0.0) { return none; }
    let s0 = reflect_pixel_of(c0, size);
    let s1 = reflect_pixel_of(c1, size);
    let k0 = 1.0 / c0.w;
    let k1 = 1.0 / c1.w;
    let delta = s1 - s0;
    // The line cut at the screen's edge.
    var end = 1.0;
    for (var a = 0; a < 2; a = a + 1) {
        if (delta[a] > 1e-4) { end = min(end, (size[a] - 0.5 - s0[a]) / delta[a]); }
        if (delta[a] < -1e-4) { end = min(end, (0.5 - s0[a]) / delta[a]); }
    }
    let pixels = sqrt(dot(delta, delta)) * end;
    if (end <= 0.0 || pixels < 2.0) { return none; }
    let steps = u32(clamp(pixels / 3.0, 8.0, f32(reflect_steps)));
    let step = end / f32(steps);
    // From a pixel and a half off (its own surface), the first step's
    // place by the noise.
    var t = min(1.5 / pixels * end + step * jitter, end);
    var before = 0.0;
    var before_w = c0.w;
    for (var i = 0u; i < steps; i = i + 1u) {
        let s = s0 + delta * t;
        let q = clamp(vec2<i32>(s), vec2<i32>(0), vec2<i32>(size) - 1);
        let ray_w = 1.0 / mix(k0, k1, t);
        let d = textureLoad(scene_depth, q, 0);
        if (d != 0.0 && d != 1.0) {
            let scene_w = reflect_view_depth(d);
            if (ray_w > scene_w) {
                // As thick as the step went in depth, at least a little.
                let thick = max(0.1, 0.015 * scene_w) + abs(ray_w - before_w);
                if (ray_w - scene_w > thick) { return none; }
                // Between the last step before it and this one.
                var low = before;
                var high = t;
                for (var k = 0u; k < reflect_refine; k = k + 1u) {
                    let middle = 0.5 * (low + high);
                    let qm = clamp(vec2<i32>(s0 + delta * middle), vec2<i32>(0), vec2<i32>(size) - 1);
                    let dm = textureLoad(scene_depth, qm, 0);
                    let behind = dm != 0.0 && dm != 1.0 && 1.0 / mix(k0, k1, middle) > reflect_view_depth(dm);
                    low = select(middle, low, behind);
                    high = select(high, middle, behind);
                }
                let met = clamp(vec2<i32>(s0 + delta * high), vec2<i32>(0), vec2<i32>(size) - 1);
                return vec3<i32>(met, 1);
            }
        }
        before = t;
        before_w = ray_w;
        t = t + step;
        if (t > end) { break; }
    }
    return none;
}

// The light where a ray met a surface at `hit` (its normal facing the ray
// `normal`, 0 not known; its material `surface` if met by the scene): the
// last frame's, else its cell's; a 0 none known.
fn reflect_light_at(hit: vec3<f32>, towards: vec3<f32>, normal: vec3<f32>, albedo: vec4<f32>, emission: vec3<f32>,
                    shift: vec2<f32>) -> vec4<f32> {
    let kept = reflect_kept_at(hit);
    if (kept.a > 0.5) { return kept; }
    return cache_light_at(hit, towards, shift, true, normal, albedo, emission);
}

@compute @workgroup_size(8, 8)
fn ray_reflect(@builtin(global_invocation_id) id: vec3<u32>) {
    let dims = textureDimensions(scene_depth);
    if (id.x >= dims.x || id.y >= dims.y) { return; }
    let p = vec2<i32>(id.xy);
    let size = vec2<f32>(dims);
    let none = vec4<f32>(0.0, 0.0, 0.0, -1.0);
    let d = textureLoad(scene_depth, p, 0);
    let surface = textureLoad(surfaces, p, 0);
    if (d == 0.0 || d == 1.0 || surface.w <= 0.0 || surface.z > effects.reflect.y) {
        textureStore(reflect_raw, p, none);
        return;
    }
    let world = world_at(p, size);
    let far = distance(world, effects.eye.xyz);
    if (far >= reflect_far) {
        textureStore(reflect_raw, p, none);
        return;
    }
    let to_eye = normalize(effects.eye.xyz - world);
    var n = reflect_unpack_normal(surface.xy);
    // Either side of a two-sided surface: the side seen.
    if (dot(n, to_eye) < 0.0) { n = -n; }
    let salt = u32(effects.reflect_frames.y) * 4u;
    // The way: the mirror's, or a visible normal's of the roughness (its
    // furthest fifth left out: the rare long ways the frames would take
    // longest to average).
    let roughness = max(surface.z, 0.0);
    var towards = reflect(-to_eye, n);
    if (roughness > 0.03) {
        let around = reflect_basis(n);
        let v_local = transpose(around) * to_eye;
        let alpha = roughness * roughness;
        let u = vec2<f32>(reflect_noise(p, salt) * 0.8, reflect_noise(p, salt + 1u));
        let h = around * reflect_visible_normal(v_local, alpha, u);
        let sampled = reflect(-to_eye, h);
        if (dot(sampled, n) > 0.01) { towards = normalize(sampled); }
    }
    // Off the surface as the sky's rays (effects/ray_sky).
    let pixel = far * 2.0 * abs(effects.inv_projection[1][1]) / size.y;
    let origin = world + n * (0.02 + pixel) + to_eye * (0.25 * pixel);
    let shift = vec2<f32>(reflect_noise(p, salt + 2u), reflect_noise(p, salt + 3u));

    // On the screen first.
    let screen = reflect_on_screen(origin, towards, size, reflect_noise(p, salt + 5u));
    if (screen.z == 1) {
        let q = screen.xy;
        let hit = world_at(q, size);
        let met_surface = textureLoad(surfaces, q, 0);
        var hit_normal = vec3<f32>(0.0);
        if (dot(met_surface.xy, met_surface.xy) > 0.0) {
            hit_normal = reflect_unpack_normal(met_surface.xy);
            if (dot(hit_normal, towards) > 0.0) { hit_normal = -hit_normal; }
        }
        let met = reflect_light_at(hit, towards, hit_normal, vec4<f32>(0.0), vec3<f32>(0.0), shift);
        if (met.a > 0.5) {
            textureStore(reflect_raw, p, vec4<f32>(met.rgb, 1.0));
            return;
        }
    }

    // Through the scene.
    let meets = ray_meets(origin, towards, effects.reflect.z, far > cut_out_reach, 0u, true, ray_mask_all);
    if (meets.at < 0.0) {
        // The sky: the probe's, less what the glass on the way takes.
        textureStore(reflect_raw, p, vec4<f32>(0.0, 0.0, 0.0, 1.0 - dot(meets.through, reflect_luma)));
        return;
    }
    let hit = origin + towards * meets.at;
    let met_surface = ray_surface(meets, towards);
    var met = reflect_light_at(hit, towards, select(vec3<f32>(0.0), met_surface.normal, met_surface.known.x == 1u),
                               vec4<f32>(met_surface.albedo, f32(met_surface.known.y)), met_surface.emission, shift);
    if (met.a < 0.5) { met = ray_surface_own_light(met_surface); }
    if (met.a < 0.5) {
        // Nothing known of its light yet (a cell is made for the next
        // frames): its material's albedo in the sky's light, else a grey's.
        let albedo = select(vec3<f32>(effects.cache_origin.w), met_surface.albedo, met_surface.known.y == 1u);
        met = vec4<f32>(albedo * effects.haze.xyz + met_surface.emission, 1.0);
    }
    textureStore(reflect_raw, p, vec4<f32>(met.rgb * meets.through, 1.0));
}
