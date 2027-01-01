// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The light kept in the world (2026-12-08; docs/ray-tracing.md, "The light
// kept in the world"): a ray of the light thrown back (effects/ray_sky) that
// meets something takes the light its cell of the world has, not the last
// frame's screen alone. A lamp, a lit platform, the sunlit ballast go on
// lighting what is near them when they are off the screen or behind
// something (before, their light went out as the eye turned away).
//
// A hash of cells (after Binder et al. 2019, "Fast path space filtering by
// jittered spatial hashing", and Gautron 2020, "Real-time ray-traced ambient
// occlusion of complex scenes using spatial hashing"; written here from the
// papers, no engine's code):
// - a cell's size by its distance from the eye, 1.5 to 3 % of it (12.5 cm
//   to 64 m, in steps of two);
// - one a face: the surface's normal along an axis, either way (a car's wall
//   seen from inside and from outside two cells);
// - in the world by its route metres (the same cell however far the eye has
//   gone, cache_origin and cache_grid), or in a car's own space (its box,
//   renderer/moving_cars.hpp: the cab's, a train's running by, carried with
//   the car).
// A cell's light: the frame's pixels on it (effects/radiance_keep) where it
// is seen; where not, its own light worked out by its rays (the sun, the
// sky and what is round it, the lamps: effects/radiance_cache) times what it
// gave back of such light when it was seen, plus what it gave of its own (a
// lamp's glass, a lit window).
//
// cache_words: the cells' keys (a second hash; 0 a free cell), then each
// cell's sums of this frame's pixels on it, cache_sum_words a cell: r, g, b
// (times cache_light_scale), the pixels, the normal's x, y, z (times
// cache_normal_scale, as i32); then the frame's list (effects/radiance_cache):
// the workgroups its cells fill, the cells in it, the cells.

struct CacheCell {
    // rgb: the light it gives off (as the frame draws it, before the tone
    // curve); w: 0 none yet, else 1.
    light: vec4<f32>,
    // rgb: the light reaching it, found by its own rays; w: their frames
    // (up to 16, the average's length).
    irradiance: vec4<f32>,
    // rgb: how much of that light it gives back (its light seen over the
    // light reaching it, at most 1.5); w: 1 learned (seen), 0.5 its
    // material's (effects/ray_hit: made by a ray that met it, never seen),
    // else 0 (a grey as cache_origin.w).
    albedo: vec4<f32>,
    // rgb: the light it gives of its own (seen brighter than its light
    // explains); w: 1 learned, 0.5 its material's.
    emission: vec4<f32>,
    // xyz: the cell; w: its level (bits 0-3) and face (bits 4-6).
    home: vec4<i32>,
    // x: its space (0 the world, else its car's id); y: its normal
    // (octahedral, two 16-bit snorms); z: its point in the cell (three
    // 10-bit fractions); w: 0.
    info: vec4<u32>,
    // x: the frame it was last seen; y: last looked up; z: last worked out
    // by its rays; w: made.
    stamps: vec4<u32>,
};

// The trains' cars near the eye (MovingBox): low.w its id (bits), high.w
// its distance from the eye, nearest first.
struct CacheCar {
    to_local: mat4x4<f32>,
    to_previous: mat4x4<f32>,
    low: vec4<f32>,
    high: vec4<f32>,
};
struct CacheCars {
    count: u32,
    pad0: u32,
    pad1: u32,
    pad2: u32,
    boxes: array<CacheCar>,
};

@group(0) @binding(12) var<storage, read_write> cache_words: array<atomic<u32>>;
@group(0) @binding(13) var<storage, read_write> cache_cells: array<CacheCell>;
@group(0) @binding(14) var<storage, read> cache_cars: CacheCars;

const cache_probes = 8u;          // the cells a key may be in, one after another
const cache_sum_words = 8u;
const cache_light_scale = 4096.0;
const cache_normal_scale = 1024.0;
const cache_car_margin = 0.3;     // MovingCars::margin: the model's own box
const cache_luma = vec3<f32>(0.2126, 0.7152, 0.0722);

fn cache_count() -> u32 {
    return effects.cache.z + 1u;
}

// The frame's list in cache_words: its workgroups here, its length one
// further, its cells from two further on (SceneEffects: cache_list_words).
fn cache_list() -> u32 {
    return cache_count() * (1u + cache_sum_words);
}

// The PCG hash (Jarzynski and Olano 2020).
fn cache_mix(v: u32) -> u32 {
    let state = v * 747796405u + 2891336453u;
    let word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

fn cache_unit(v: u32) -> f32 {
    return f32(cache_mix(v) >> 8u) / 16777216.0;
}

// Where a point is kept: the world (space 0, the point as it is) or a car's
// own space (its id, the point and a world direction turned into it).
struct CachePlace {
    space: u32,
    point: vec3<f32>,
    turn: mat3x3<f32>,
};

fn cache_place(world: vec3<f32>) -> CachePlace {
    let far = distance(world, effects.eye.xyz);
    let count = min(cache_cars.count, arrayLength(&cache_cars.boxes));
    for (var i = 0u; i < count; i = i + 1u) {
        let car = cache_cars.boxes[i];
        // Nearest first: a car this much further than the point cannot hold it.
        if (car.high.w > far + 40.0) { break; }
        let local = (car.to_local * vec4<f32>(world, 1.0)).xyz;
        if (all(local >= car.low.xyz + vec3<f32>(cache_car_margin)) && all(local <= car.high.xyz - vec3<f32>(cache_car_margin))) {
            return CachePlace(bitcast<u32>(car.low.w), local, mat3x3<f32>(car.to_local[0].xyz, car.to_local[1].xyz, car.to_local[2].xyz));
        }
    }
    return CachePlace(0u, world, mat3x3<f32>(vec3<f32>(1.0, 0.0, 0.0), vec3<f32>(0.0, 1.0, 0.0), vec3<f32>(0.0, 0.0, 1.0)));
}

// The car (its box this frame) whose id is `space`, else -1.
fn cache_car_of(space: u32) -> i32 {
    let count = min(cache_cars.count, arrayLength(&cache_cars.boxes));
    for (var i = 0u; i < count; i = i + 1u) {
        if (bitcast<u32>(cache_cars.boxes[i].low.w) == space) { return i32(i); }
    }
    return -1;
}

// The level of a cell `far` metres from the eye: its size 12.5 cm times 2
// to it, 1.5 to 3 % of the distance (finer, the ground round the eye took
// more cells than there were).
fn cache_level(far: f32) -> u32 {
    return u32(clamp(floor(log2(max(far * 0.03, 0.125) / 0.125)), 0.0, 9.0));
}

fn cache_size_of(level: u32) -> f32 {
    return 0.125 * f32(1u << level);
}

// The face of a normal: its largest axis, either way (0 +x, 1 -x, 2 +y ...).
fn cache_face(n: vec3<f32>) -> u32 {
    let a = abs(n);
    if (a.x >= a.y && a.x >= a.z) { return select(1u, 0u, n.x >= 0.0); }
    if (a.y >= a.z) { return select(3u, 2u, n.y >= 0.0); }
    return select(5u, 4u, n.z >= 0.0);
}

// The cell holding `point` at `level`: a car's by its own metres; the
// world's by the route's (the effects' space moved by the origin, kept in
// 1024 m steps and the rest so the float stays small).
fn cache_cell(space: u32, point: vec3<f32>, level: u32) -> vec3<i32> {
    let size = cache_size_of(level);
    if (space != 0u) { return vec3<i32>(floor(point / size)); }
    return vec3<i32>(floor((point + effects.cache_origin.xyz) / size)) + effects.cache_grid.xyz * i32(8192u >> level);
}

// A cell's corner in its space (the world's: the effects' space now).
fn cache_corner(space: u32, cell: vec3<i32>, level: u32) -> vec3<f32> {
    let size = cache_size_of(level);
    if (space != 0u) { return vec3<f32>(cell) * size; }
    return vec3<f32>(cell - effects.cache_grid.xyz * i32(8192u >> level)) * size - effects.cache_origin.xyz;
}

// A cell's key: x where it is looked for first, y its check (never 0).
fn cache_key(space: u32, level: u32, face: u32, cell: vec3<i32>) -> vec2<u32> {
    let tag = (level | (face << 4u)) ^ (space * 2654435769u);
    let x = bitcast<u32>(cell.x);
    let y = bitcast<u32>(cell.y);
    let z = bitcast<u32>(cell.z);
    let first = cache_mix(cache_mix(cache_mix(cache_mix(tag) ^ x) ^ y) ^ z);
    let check = cache_mix(cache_mix(cache_mix(cache_mix(tag + 1759714724u) + x * 461845907u) + y * 3432918353u) + z);
    return vec2<u32>(first, max(check, 1u));
}

// The cell of `key`, else -1.
fn cache_find(key: vec2<u32>) -> i32 {
    let mask = effects.cache.z;
    for (var i = 0u; i < cache_probes; i = i + 1u) {
        let slot = (key.x + i) & mask;
        if (atomicLoad(&cache_words[slot]) == key.y) { return i32(slot); }
    }
    return -1;
}

// Frames a cell neither seen nor looked up is kept when another wants its
// place (all the places of a key taken).
const cache_stale_frames = 30u;

// The cell of `key`, taken if there is none: x the cell (-1: none free
// where it may be), y 1 taken now (its maker starts it, cache_start). No
// place free: the one of them unused longest, if not for cache_stale_frames.
fn cache_make(key: vec2<u32>) -> vec2<i32> {
    let mask = effects.cache.z;
    var free = -1;
    for (var i = 0u; i < cache_probes; i = i + 1u) {
        let slot = (key.x + i) & mask;
        let held = atomicLoad(&cache_words[slot]);
        if (held == key.y) { return vec2<i32>(i32(slot), 0); }
        if (held == 0u && free < 0) { free = i32(slot); }
    }
    if (free >= 0) {
        let taken = atomicCompareExchangeWeak(&cache_words[u32(free)], 0u, key.y);
        if (taken.exchanged) { return vec2<i32>(free, 1); }
        if (taken.old_value == key.y) { return vec2<i32>(free, 0); }
        return vec2<i32>(-1, 0);
    }
    let frame = effects.cache.y;
    var oldest = -1;
    var oldest_key = 0u;
    var idle = cache_stale_frames;
    for (var i = 0u; i < cache_probes; i = i + 1u) {
        let slot = (key.x + i) & mask;
        let stamps = cache_cells[slot].stamps;
        let unused = frame - max(stamps.x, max(stamps.y, stamps.w));
        if (unused > idle) {
            idle = unused;
            oldest = i32(slot);
            oldest_key = atomicLoad(&cache_words[slot]);
        }
    }
    if (oldest < 0 || oldest_key == 0u) { return vec2<i32>(-1, 0); }
    let taken = atomicCompareExchangeWeak(&cache_words[u32(oldest)], oldest_key, key.y);
    if (!taken.exchanged) { return vec2<i32>(-1, 0); }
    // The sums of its last owner's pixels dropped.
    let base = cache_count() + u32(oldest) * cache_sum_words;
    for (var k = 0u; k < 7u; k = k + 1u) { atomicStore(&cache_words[base + k], 0u); }
    return vec2<i32>(oldest, 1);
}

fn cache_pack_normal(n: vec3<f32>) -> u32 {
    let m = n / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    var e = m.xy;
    if (m.z < 0.0) {
        e = (vec2<f32>(1.0) - abs(m.yx)) * select(vec2<f32>(-1.0), vec2<f32>(1.0), m.xy >= vec2<f32>(0.0));
    }
    return pack2x16snorm(e);
}

fn cache_unpack_normal(v: u32) -> vec3<f32> {
    let e = unpack2x16snorm(v);
    var n = vec3<f32>(e, 1.0 - abs(e.x) - abs(e.y));
    let t = max(-n.z, 0.0);
    n.x = n.x + select(t, -t, n.x >= 0.0);
    n.y = n.y + select(t, -t, n.y >= 0.0);
    return normalize(n);
}

fn cache_pack_within(w: vec3<f32>) -> u32 {
    let q = vec3<u32>(clamp(w, vec3<f32>(0.0), vec3<f32>(1.0)) * 1023.0 + vec3<f32>(0.5));
    return q.x | (q.y << 10u) | (q.z << 20u);
}

fn cache_unpack_within(v: u32) -> vec3<f32> {
    return vec3<f32>(f32(v & 1023u), f32((v >> 10u) & 1023u), f32((v >> 20u) & 1023u)) / 1023.0;
}

// A cell just taken: nothing in it yet, its point and normal as its maker
// had them; its albedo and own light its material's where its maker knew
// it (`albedo.w` 1: a ray met it, effects/ray_hit), else a grey
// (cache_origin.w) and none till it is seen.
fn cache_start(slot: u32, space: u32, cell: vec3<i32>, level: u32, face: u32, within: vec3<f32>, normal: vec3<f32>,
               albedo: vec4<f32>, emission: vec3<f32>) {
    let grey = effects.cache_origin.w;
    let frame = effects.cache.y;
    let known = albedo.w > 0.5;
    let given = select(vec4<f32>(grey, grey, grey, 0.0), vec4<f32>(albedo.rgb, 0.5), known);
    let own = select(vec4<f32>(0.0), vec4<f32>(emission, 0.5), known);
    cache_cells[slot] = CacheCell(vec4<f32>(0.0), vec4<f32>(0.0), given, own,
                                  vec4<i32>(cell, i32(level | (face << 4u))),
                                  vec4<u32>(space, cache_pack_normal(normal), cache_pack_within(within), 0u),
                                  vec4<u32>(0u, frame, 0u, frame));
}

// The light the cells have for a ray going `towards` that meets `world`:
// rgb, a 1 found, 0 none. The ray's way back picks the faces looked at (the
// sides it can see, its three axes), a cell's own normal turned towards it.
// `shift` (0..1 each): where across its face the ray's cell is looked for
// (half a cell either way: the cells' edges blurred over the frames).
// `keep`: a cell looked at is kept (looked up this frame) and, none found,
// one is made to be worked out from the next frame on; the cells' own rays
// (effects/radiance_cache) only read, or the cells kept would grow from
// cell to cell.
fn cache_light(world: vec3<f32>, towards: vec3<f32>, shift: vec2<f32>, keep: bool) -> vec4<f32> {
    return cache_light_at(world, towards, shift, keep, vec3<f32>(0.0), vec4<f32>(0.0), vec3<f32>(0.0));
}

// cache_light with the surface the ray met (effects/ray_hit), where it is
// known: `normal` (0: not known; facing the ray) its face alone looked at,
// the one the frame's pixels on it go to (cache_add), and a cell made
// there faces it; `albedo` (w 1: known) and `emission` its material, a cell
// made there starts with them (and one not yet learned takes them).
fn cache_light_at(world: vec3<f32>, towards: vec3<f32>, shift: vec2<f32>, keep: bool, normal: vec3<f32>, albedo: vec4<f32>,
                  emission: vec3<f32>) -> vec4<f32> {
    if (effects.cache.x == 0u) { return vec4<f32>(0.0); }
    let place = cache_place(world);
    let known = dot(normal, normal) > 0.5;
    let back = select(normalize(place.turn * -towards), normalize(place.turn * normal), known);
    let own_face = cache_face(back);
    let level = cache_level(distance(world, effects.eye.xyz));
    let size = cache_size_of(level);
    let frame = effects.cache.y;
    var best = -1;
    var best_score = 0.0;
    var best_light = vec3<f32>(0.0);
    var strongest = 0u;
    var empty = false;   // a check's: found, nothing in it yet
    var turned = false;  // found, facing away
    for (var axis = 0u; axis < 3u; axis = axis + 1u) {
        let along = back[axis];
        if (abs(along) > abs(back[strongest])) { strongest = axis; }
        if (abs(along) < 0.2 || (known && axis != own_face / 2u)) { continue; }
        let face = axis * 2u + select(1u, 0u, along >= 0.0);
        var offset = vec3<f32>(0.0);
        offset[(axis + 1u) % 3u] = (shift.x - 0.5) * size;
        offset[(axis + 2u) % 3u] = (shift.y - 0.5) * size;
        let slot = cache_find(cache_key(place.space, level, face, cache_cell(place.space, place.point + offset, level)));
        if (slot < 0) { continue; }
        let at = u32(slot);
        // Its fields read one by one (the whole cell is 112 bytes).
        let light = cache_cells[at].light;
        // Not learned yet (seen too little): its material's from now on.
        if (keep && albedo.w > 0.5 && cache_cells[at].albedo.w <= 0.0) {
            cache_cells[at].albedo = vec4<f32>(albedo.rgb, 0.5);
            cache_cells[at].emission = vec4<f32>(emission, 0.5);
        }
        if (light.w <= 0.0) {
            empty = true;
            if (keep) { cache_cells[at].stamps.y = frame; }
            continue;
        }
        let facing = dot(cache_unpack_normal(cache_cells[at].info.y), back);
        if (facing < 0.05) {
            turned = true;
            continue;
        }
        // Seen lately first: its light is the frame's own.
        let score = facing * select(1.0, 2.0, frame - cache_cells[at].stamps.x < 60u);
        if (score > best_score) {
            best_score = score;
            best = slot;
            best_light = light.rgb;
        }
    }
    if (best >= 0) {
        // The one taken kept (written once a frame).
        if (keep && cache_cells[u32(best)].stamps.y != frame) { cache_cells[u32(best)].stamps.y = frame; }
        // A check (OPENRTS_CACHE_CHECK, effects.cache.w 1): the cells found
        // green, by their light's brightness.
        if ((effects.cache.w & 1u) == 1u && keep) { return vec4<f32>(0.0, 0.2 + dot(best_light, cache_luma) * 4.0, 0.0, 1.0); }
        return vec4<f32>(best_light, 1.0);
    }
    if (!keep) { return vec4<f32>(0.0); }
    // None: one made, its face the way back's largest axis, its normal that
    // way, worked out by its own rays from the next frame on.
    let face = strongest * 2u + select(1u, 0u, back[strongest] >= 0.0);
    let cell = cache_cell(place.space, place.point, level);
    let made = cache_make(cache_key(place.space, level, face, cell));
    if (made.y == 1) {
        let within = (place.point - cache_corner(place.space, cell, level)) / size;
        cache_start(u32(made.x), place.space, cell, level, face, within, back, albedo, emission);
    } else if (made.x >= 0) {
        cache_cells[u32(made.x)].stamps.y = frame;
    }
    // The check: blue found empty, yellow found facing away, red none and
    // no room for one, magenta made now.
    if ((effects.cache.w & 1u) == 1u) {
        if (empty) { return vec4<f32>(0.0, 0.0, 2.0, 1.0); }
        if (turned) { return vec4<f32>(2.0, 2.0, 0.0, 1.0); }
        if (made.x < 0) { return vec4<f32>(2.0, 0.0, 0.0, 1.0); }
        return vec4<f32>(2.0, 0.0, 2.0, 1.0);
    }
    return vec4<f32>(0.0);
}

// A pixel of the frame (effects/radiance_keep): its light (rgb, as drawn)
// into the cell it is on, the face by its normal. `salt` (0..1): the
// rounding of its light, so a dim light adds up right over the pixels.
fn cache_add(world: vec3<f32>, normal: vec3<f32>, light: vec3<f32>, salt: f32) {
    if (effects.cache.x == 0u) { return; }
    let place = cache_place(world);
    let n = normalize(place.turn * normal);
    let level = cache_level(distance(world, effects.eye.xyz));
    let face = cache_face(n);
    let cell = cache_cell(place.space, place.point, level);
    let made = cache_make(cache_key(place.space, level, face, cell));
    if (made.x < 0) { return; }
    let slot = u32(made.x);
    let within = (place.point - cache_corner(place.space, cell, level)) / cache_size_of(level);
    if (made.y == 1) {
        cache_start(slot, place.space, cell, level, face, within, n, vec4<f32>(0.0), vec3<f32>(0.0));
    } else {
        // Its point: one of its pixels' (any; the cell's rays start there).
        cache_cells[slot].info.z = cache_pack_within(within);
    }
    let base = cache_count() + slot * cache_sum_words;
    let c = max(light, vec3<f32>(0.0)) * cache_light_scale + vec3<f32>(salt);
    atomicAdd(&cache_words[base], u32(c.x));
    atomicAdd(&cache_words[base + 1u], u32(c.y));
    atomicAdd(&cache_words[base + 2u], u32(c.z));
    atomicAdd(&cache_words[base + 3u], 1u);
    let q = vec3<i32>(round(n * cache_normal_scale));
    atomicAdd(&cache_words[base + 4u], bitcast<u32>(q.x));
    atomicAdd(&cache_words[base + 5u], bitcast<u32>(q.y));
    atomicAdd(&cache_words[base + 6u], bitcast<u32>(q.z));
}
