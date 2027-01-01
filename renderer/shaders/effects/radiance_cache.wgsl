// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The light kept in the world, its cells kept up as each frame begins
// (effects/radiance_cache_common; docs/ray-tracing.md, "The light kept in
// the world"), before the light thrown back's rays (effects/ray_sky) read
// them:
// - cache_resolve: the last frame's pixels on a cell (effects/radiance_keep)
//   its light, its normal; what it gave back of the light its rays found
//   (its albedo) and gave of its own; a cell neither seen nor looked up for
//   long, or far off, let go; the cells whose turn it is into the frame's
//   list;
// - cache_update: each cell of that list (seen or looked up now) finds the
//   light reaching
//   it by its own rays (the sun, the sky or what a ray meets, a lamp; every
//   cache_update_every frames, a cell in turn), so a cell not seen keeps a
//   light as it is lit now: into a tunnel, under a lamp turned off, it goes
//   dark; one never seen gives back a grey's share.
//
// The list (2026-12-25): a cell's place in the table is its key's hash, so
// the few thousand worked out in a frame lie one here, one there among its
// 262 144 places. Dispatched over the table, a workgroup of 64 traced the
// rays of one or two and the rest of its lanes stood idle; from the list
// every lane has a cell.

// The lamps (the clustered list's, SceneEffects) and the sky's SH9
// (SkyLight; the main pass's sky_irradiance).
@group(0) @binding(15) var<storage, read> scene_lights: array<Light>;
@group(0) @binding(16) var<storage, read> sky_irradiance: array<vec4<f32>, 12>;

// Frames a cell neither seen nor looked up is kept.
const cache_keep_frames = 1800u;
// Metres from the eye a cell of the world is kept.
const cache_keep_far = 1500.0;
// A cell's rays every this many frames (a power of two; a new cell's at
// once), its light's average over cache_average of them.
const cache_update_every = 4u;
const cache_average = 8.0;

// The light the sky and the ground under it give a surface facing `n` (as
// the main pass, effects_sky_light); without openRTS's sky, RTS's ambient.
fn cache_sky(n: vec3<f32>) -> vec3<f32> {
    if (effects.sky_light.x < 0.5) { return effects.haze.xyz; }
    var light = sky_irradiance[0].xyz * 0.282095;
    light = light + (sky_irradiance[1].xyz * n.y + sky_irradiance[2].xyz * n.z + sky_irradiance[3].xyz * n.x) * (0.488603 * 2.0 / 3.0);
    light = light + (sky_irradiance[4].xyz * (1.092548 * n.x * n.y) + sky_irradiance[5].xyz * (1.092548 * n.y * n.z)
        + sky_irradiance[6].xyz * (0.315392 * (3.0 * n.z * n.z - 1.0)) + sky_irradiance[7].xyz * (1.092548 * n.x * n.z)
        + sky_irradiance[8].xyz * (0.546274 * (n.x * n.x - n.y * n.y))) * 0.25;
    return max(light, vec3<f32>(0.0)) * effects.sky_tune.x;
}

// An orthonormal basis around `n` (Duff et al. 2017): its columns across,
// along, n.
fn cache_basis(n: vec3<f32>) -> mat3x3<f32> {
    let s = select(-1.0, 1.0, n.z >= 0.0);
    let a = -1.0 / (s + n.z);
    let b = n.x * n.y * a;
    return mat3x3<f32>(vec3<f32>(1.0 + s * n.x * n.x * a, s * b, -s * n.x), vec3<f32>(b, s + n.y * n.y * a, -n.y), n);
}

fn cache_inverse(m: mat3x3<f32>) -> mat3x3<f32> {
    let r0 = cross(m[1], m[2]);
    let r1 = cross(m[2], m[0]);
    let r2 = cross(m[0], m[1]);
    return transpose(mat3x3<f32>(r0, r1, r2)) * (1.0 / dot(m[0], r0));
}

@compute @workgroup_size(64)
fn cache_resolve(@builtin(global_invocation_id) id: vec3<u32>) {
    let slot = id.x;
    if (slot >= cache_count()) { return; }
    if (atomicLoad(&cache_words[slot]) == 0u) { return; }
    if (!cache_resolved(slot)) { return; }
    // Worked out this frame: seen or looked up now, and its turn (a new
    // cell's at once).
    let frame = effects.cache.y;
    let stamps = cache_cells[slot].stamps;
    if (frame - stamps.x > cache_update_every && frame - stamps.y > cache_update_every) { return; }
    if (((slot + frame) & (cache_update_every - 1u)) != 0u && cache_cells[slot].irradiance.w > 0.0) { return; }
    let list = cache_list();
    let place = atomicAdd(&cache_words[list + 1u], 1u);
    // A workgroup more for every 64 cells.
    if ((place & 63u) == 0u) { atomicAdd(&cache_words[list], 1u); }
    atomicStore(&cache_words[list + 2u + place], slot);
}

// cache_resolve's work on the cell `slot` (not free): false once let go.
fn cache_resolved(slot: u32) -> bool {
    let frame = effects.cache.y;
    let base = cache_count() + slot * cache_sum_words;
    let pixels = atomicLoad(&cache_words[base + 3u]);
    if (pixels > 0u) {
        var cell = cache_cells[slot];
        let seen = vec3<f32>(f32(atomicLoad(&cache_words[base])), f32(atomicLoad(&cache_words[base + 1u])),
                             f32(atomicLoad(&cache_words[base + 2u]))) / (f32(pixels) * cache_light_scale);
        let summed = vec3<f32>(f32(bitcast<i32>(atomicLoad(&cache_words[base + 4u]))), f32(bitcast<i32>(atomicLoad(&cache_words[base + 5u]))),
                               f32(bitcast<i32>(atomicLoad(&cache_words[base + 6u]))));
        if (dot(summed, summed) > 1.0) { cell.info.y = cache_pack_normal(normalize(summed)); }
        cell.light = vec4<f32>(select(seen, mix(cell.light.rgb, seen, 0.5), cell.light.w > 0.0), 1.0);
        // What it gives back of the light its rays find (once they have a
        // few frames): at most 1.5 (the main pass's light is not the rays'
        // to the last, a glossy side shows the sky too); the rest its own.
        if (cell.irradiance.w >= 4.0) {
            let reaching = cell.irradiance.rgb;
            if (dot(reaching, cache_luma) > 1e-3) {
                let given = clamp(seen / max(reaching, vec3<f32>(1e-4)), vec3<f32>(0.0), vec3<f32>(1.5));
                cell.albedo = vec4<f32>(select(given, mix(cell.albedo.rgb, given, 0.2), cell.albedo.w > 0.0), 1.0);
            }
            let own = max(seen - cell.albedo.rgb * reaching, vec3<f32>(0.0));
            cell.emission = vec4<f32>(select(own, mix(cell.emission.rgb, own, 0.2), cell.emission.w > 0.0), 1.0);
        }
        cell.stamps.x = frame;
        cache_cells[slot] = cell;
        for (var k = 0u; k < 7u; k = k + 1u) { atomicStore(&cache_words[base + k], 0u); }
        return true;
    }
    let stamps = cache_cells[slot].stamps;
    var away = frame - max(stamps.x, max(stamps.y, stamps.w)) > cache_keep_frames;
    if (!away && cache_cells[slot].info.x == 0u) {
        let home = cache_cells[slot].home;
        away = distance(cache_corner(0u, home.xyz, u32(home.w) & 15u), effects.eye.xyz) > cache_keep_far;
    }
    if (!away) { return true; }
    // Let go: emptied first, then freed (a cell taken again starts afresh).
    cache_cells[slot] = CacheCell(vec4<f32>(0.0), vec4<f32>(0.0), vec4<f32>(0.0), vec4<f32>(0.0), vec4<i32>(0), vec4<u32>(0u), vec4<u32>(0u));
    for (var k = 0u; k < 7u; k = k + 1u) { atomicStore(&cache_words[base + k], 0u); }
    atomicStore(&cache_words[slot], 0u);
    return false;
}

@compute @workgroup_size(64)
fn cache_update(@builtin(global_invocation_id) id: vec3<u32>) {
    let list = cache_list();
    if (id.x >= atomicLoad(&cache_words[list + 1u])) { return; }
    let slot = atomicLoad(&cache_words[list + 2u + id.x]);
    let frame = effects.cache.y;
    var cell = cache_cells[slot];
    let level = u32(cell.home.w) & 15u;
    var point = cache_corner(cell.info.x, cell.home.xyz, level) + cache_unpack_within(cell.info.z) * cache_size_of(level);
    var n = cache_unpack_normal(cell.info.y);
    if (cell.info.x != 0u) {
        // A car's: where the car is now (none near the eye: left as it is).
        let car = cache_car_of(cell.info.x);
        if (car < 0) { return; }
        let m = cache_cars.boxes[u32(car)].to_local;
        let to_world = cache_inverse(mat3x3<f32>(m[0].xyz, m[1].xyz, m[2].xyz));
        point = to_world * (point - m[3].xyz);
        n = normalize(to_world * n);
    }
    let far = distance(point, effects.eye.xyz);
    let start = point + n * (0.02 + 0.002 * far);
    let distant = far > cut_out_reach;
    let seed = cache_mix(slot ^ cache_mix(frame));
    var reaching = vec3<f32>(0.0);
    // The sun.
    let facing_sun = dot(n, effects.sun.xyz);
    if (facing_sun > 0.0 && dot(effects.sun_colour.rgb, cache_luma) > 0.0) {
        reaching = reaching + effects.sun_colour.rgb * facing_sun * light_through(start, effects.sun.xyz, 500.0, distant, 0u);
    }
    // The sky, or what a ray (cosine-weighted) meets: that cell's light.
    let r0 = cache_unit(seed);
    let r1 = cache_unit(seed + 1u);
    let r = sqrt(r0);
    let a = 6.2831853 * r1;
    let towards = cache_basis(n) * vec3<f32>(cos(a) * r, sin(a) * r, sqrt(max(1.0 - r0, 0.0)));
    let meets = ray_meets(start, towards, effects.rays.z, distant, 0u, true, ray_mask_all);
    if (meets.at < 0.0) {
        reaching = reaching + cache_sky(n) * meets.through;
    } else {
        // The cell of the surface met (effects/ray_hit: its normal's face),
        // else an unlit surface's own light (a lit window off the screen).
        let surface = ray_surface(meets, towards);
        var met = cache_light_at(start + towards * meets.at, towards, vec2<f32>(cache_unit(seed + 2u), cache_unit(seed + 3u)), false,
                                 select(vec3<f32>(0.0), surface.normal, surface.known.x == 1u), vec4<f32>(0.0), vec3<f32>(0.0));
        if (met.a < 0.5) { met = ray_surface_own_light(surface); }
        reaching = reaching + met.rgb * meets.through;
    }
    // The lamps (each lamp's light as the physical falloff has it), one of
    // them by its share of the light picked for a ray: all of their light
    // times what that ray lets by (over the frames, each lamp's own).
    let lamps = min(effects.flags.w, arrayLength(&scene_lights));
    var lamp_light = vec3<f32>(0.0);
    var weights = 0.0;
    var picked = -1;
    for (var i = 0u; i < lamps; i = i + 1u) {
        let lamp = scene_lights[i];
        let reach = lamp.size[2] * (lamp.attenuation[1] + lamp.attenuation[2]);
        if (lamp.kind.y < 2.0 && distance(lamp.position, point) > reach + 1.0) { continue; }
        let strength = physical_light(lamp, vec4<f32>(point, 1.0), n);
        if (strength <= 0.0) { continue; }
        let colour = select(pow(max(lamp.diffuse.xyz, vec3<f32>(0.0)), vec3<f32>(2.2)), lamp.ambient.xyz, lamp.ambient.w > 0.5) * strength;
        lamp_light = lamp_light + colour;
        let weight = dot(colour, cache_luma);
        weights = weights + weight;
        if (weight > 0.0 && cache_unit(seed + 16u + i) * weights < weight) { picked = i32(i); }
    }
    if (picked >= 0) {
        let lamp = scene_lights[u32(picked)];
        let to_lamp = lamp.position - start;
        let d = length(to_lamp);
        var through = vec3<f32>(1.0);
        if (d > 0.1) { through = light_through(start, to_lamp / d, d - 0.05, distant, bitcast<u32>(lamp.kind.w)); }
        reaching = reaching + lamp_light * through;
    }
    // Averaged over up to cache_average of its turns.
    let frames = min(cell.irradiance.w, cache_average - 1.0);
    cell.irradiance = vec4<f32>(mix(reaching, cell.irradiance.rgb, frames / (frames + 1.0)), frames + 1.0);
    // Not seen this frame: its light as it is lit now.
    if (cell.stamps.x != frame) {
        let lit = cell.emission.rgb + cell.albedo.rgb * cell.irradiance.rgb;
        cell.light = vec4<f32>(select(lit, mix(cell.light.rgb, lit, 0.2), cell.light.w > 0.0), 1.0);
    }
    cell.stamps.z = frame;
    cache_cells[slot] = cell;
}
