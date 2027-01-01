// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Snow in the wind's eddies (renderer::snow_eddies): each flake's place and
// speed kept (two vec4 a flake: place, w 1 flying, 2 caught; speed), moved
// each frame by the air where it is. The air: the weather's wind in gusts
// that travel with it, and eddies of some 8 m and 2 m (eddy_noise: the curl
// of noises, so the air neither gathers nor thins and the flakes do not
// clump), carried by the wind and slowly changing; each flake catches up
// with it at its own pace and tumbles a little on its own. The box round
// the eye wraps as it moves, as for the flakes made from the clock.
//
// With the air round the eye (renderer::snow_wind_volume, snow_wind.hpp):
// the volume's air near the eye (it flows round the trains' cars and is
// still under shelters, wind_volume.wgsl), the wind slower near the
// surface below; a flake that lands on the ground or a roof, falls under
// a shelter or into a car is caught and shown nowhere until it comes in
// again at the box's top. Two more kinds:
//   cs_drift  the lying snow blown along the ground (drifting snow): grains
//             hopping along the surface within a metre or two of it;
//   cs_powder the snow thrown up from under the trains' bogies and by a
//             leading car's front: grains and soft puffs in a ring, carried
//             by the same air, settling, gone after a few seconds.

struct Flow {
    eye: vec4<f32>,         // xyz the eye, w the step (s)
    wind: vec4<f32>,        // xyz the wind (m/s), w the clock (s)
    box: vec4<f32>,         // xyz half the box, w the flakes' count
    shift: vec4<f32>,       // xyz how far the scene's origin moved since the last step
    large: vec4<f32>,       // xyz where the large eddies are carried to (m), w their speed (m/s)
    small: vec4<f32>,       // the small ones'
    gusts: vec4<f32>,       // xyz the gusts', w how strong (0..1)
    origin: vec4<f32>,      // xyz the scene's origin in the world, within 64 m
    volume: vec4<f32>,      // the air round the eye: xyz its lowest corner (scene), w a cell (m; 0: none)
    volume_lmod: vec4<f32>, // xyz its lowest cell modulo the cells
    cover: vec4<f32>,       // the shelters: xy the centre (scene x, z), z half the side (m), w texels a side (0: none)
    ground: vec4<f32>,      // x the shelters' heights to the scene's; y the drifting snow's strength; z its grains; w where they start
    powder: vec4<f32>,      // the snow thrown up: x the ring's first new grain, y how many new, z emitters, w the ring's size
    seed: vec4<f32>,        // x this step's number
};
@group(0) @binding(0) var<uniform> f: Flow;
@group(0) @binding(1) var<storage, read_write> flakes: array<vec4<f32>>;
@group(0) @binding(2) var noise: texture_3d<f32>;
@group(0) @binding(3) var noise_sampler: sampler;
@group(0) @binding(4) var air_volume: texture_3d<f32>;
@group(0) @binding(5) var<storage, read> cover: array<f32>;
// A grain thrown up: place xyz, w its age (s); speed xyz, w its life (s);
// look: x its size (m), y its strength, z 1 a puff, w the rails' height
// under its emitter (scene): its ground under a roof or a bridge.
struct Grain {
    place: vec4<f32>,
    speed: vec4<f32>,
    look: vec4<f32>,
};
@group(0) @binding(6) var<storage, read_write> grains: array<Grain>;
// A bogie or a plough: place xyz, w its new grains' running total;
// velocity xyz (the car's), w its strength; across xyz, w 1 a plough.
struct Emitter {
    place: vec4<f32>,
    velocity: vec4<f32>,
    across: vec4<f32>,
};
@group(0) @binding(7) var<storage, read> emitters: array<Emitter>;

// The same as the drawing's (weather_particles.wgsl): a flake's own numbers.
fn hash(n: u32) -> vec4<f32> {
    var x = n * 747796405u + 2891336453u;
    var r: vec4<f32>;
    for (var k = 0u; k < 4u; k = k + 1u) {
        x = (x ^ (x >> 16u)) * 2246822519u;
        x = (x ^ (x >> 13u)) * 3266489917u;
        x = x ^ (x >> 16u);
        r[k] = f32(x & 0xFFFFFFu) / 16777216.0;
    }
    return r;
}

// The noise's eddies are stored at 1/2.5 (8 bits, -1..1): their mean square 1 back.
const eddy_scale: f32 = 2.5;
const cells = vec3<f32>(64.0, 32.0, 64.0);

// The shelters' height under a point (scene x, z; none: far below).
fn shelter(p: vec2<f32>) -> f32 {
    let size = f.cover.w;
    if (size < 1.0) {
        return -1e9;
    }
    let uv = (p - f.cover.xy) / (2.0 * f.cover.z) + vec2<f32>(0.5);
    if (any(uv < vec2<f32>(0.0)) || any(uv >= vec2<f32>(1.0))) {
        return -1e9;
    }
    let t = vec2<u32>(uv * size);
    return cover[t.x + t.y * u32(size)] + f.ground.x;
}

// The wind near the surface below as a part of the weather's (snow_wind.hpp).
fn near_ground(height: f32) -> f32 {
    let z = max(height, 0.0);
    return clamp(log((z + 0.03) / 0.03) / log((10.0 + 0.03) / 0.03), 0.0, 1.15);
}

struct Air {
    v: vec3<f32>,
    solid: f32, // 1: under a shelter, 2: in a car (the volume's)
};

// The air at a place, so high above the surface below: the weather's (its
// wind slower near the surface, gusts, eddies), near the eye the volume's.
fn air_at(p: vec3<f32>, above: f32) -> Air {
    let world = p + f.origin.xyz;
    let low = near_ground(above);
    let large = textureSampleLevel(noise, noise_sampler, (world - f.large.xyz) / 32.0, 0.0).xyz * eddy_scale;
    let small = textureSampleLevel(noise, noise_sampler, (world - f.small.xyz) / 8.0 + vec3<f32>(0.37, 0.71, 0.13), 0.0).xyz * eddy_scale;
    let gust = textureSampleLevel(noise, noise_sampler, (world - f.gusts.xyz) / 64.0 + vec3<f32>(0.5, 0.25, 0.75), 0.0).w;
    var v = f.wind.xyz * (1.0 + f.gusts.w * gust) * low + large * f.large.w * max(low, 0.5);
    var solid = 0.0;
    if (f.volume.w > 0.0) {
        let q = (p - f.volume.xyz) / f.volume.w;
        // Whole inside, fading over the three cells next to its edges.
        let edge = min(q, cells - q);
        let weight = clamp((min(min(edge.x, edge.y), edge.z) - 0.5) / 3.0, 0.0, 1.0);
        if (weight > 0.0) {
            let a = textureSampleLevel(air_volume, noise_sampler, (clamp(q, vec3<f32>(0.5), cells - vec3<f32>(0.5)) + f.volume_lmod.xyz) / cells, 0.0);
            v = mix(v, a.xyz, weight);
            solid = a.w * weight;
        }
    }
    return Air(v + small * f.small.w * max(low, 0.5), solid);
}

fn above_shelter(p: vec3<f32>) -> f32 {
    let floor_y = shelter(p.xz);
    return select(10.0, p.y - floor_y, floor_y > -1e8);
}

@compute @workgroup_size(64)
fn cs_main(@builtin(global_invocation_id) id: vec3<u32>) {
    let i = id.x;
    if (i >= u32(f.box.w)) {
        return;
    }
    let h = hash(i);
    let h2 = hash(i + 7919u);
    let box = f.box.xyz * 2.0;
    let fall = 0.7 + 0.7 * h.w;
    var place = flakes[2u * i];
    var speed = flakes[2u * i + 1u].xyz;
    if (place.w < 0.5) {
        // New: anywhere in the box, already with the wind.
        place = vec4<f32>(f.eye.xyz + (h.xyz - vec3<f32>(0.5)) * box, 1.0);
        speed = f.wind.xyz - vec3<f32>(0.0, fall, 0.0);
    }
    var p = place.xyz - f.shift.xyz;
    let dt = f.eye.w;

    // The air here.
    let air = air_at(p, above_shelter(p));

    // Its own tumbling (as the flakes made from the clock), a little.
    let t = f.wind.w;
    let ph = h2.xyz * 6.2831853;
    let wx = 0.9 + h2.w;
    let wz = 0.7 + h2.w * 0.8;
    let sway = (0.25 + 0.3 * h2.z) * 0.6;
    let tumble = vec3<f32>(cos(t * wx + ph.x) * wx, 0.0, -sin(t * wz + ph.y) * wz) * sway;

    // Catching up with the air: a light flake fast, a heavier one slower.
    let wanted = air.v + tumble - vec3<f32>(0.0, fall, 0.0);
    let pace = 0.15 + 0.3 * h2.x;
    speed = speed + (wanted - speed) * (1.0 - exp(-dt / pace));
    p = p + speed * dt;

    // Out of the box: in again on its other side; in again at the top, a
    // caught one flies again.
    let before = p;
    p = f.eye.xyz + (fract((p - f.eye.xyz) / box + vec3<f32>(0.5)) - vec3<f32>(0.5)) * box;
    var state = place.w;
    if (p.y - before.y > box.y * 0.5) {
        state = 1.0;
    }
    // Landed (the ground, a roof), under a shelter or in a train's car: caught.
    if (state < 1.5 && (p.y < shelter(p.xz) || air.solid > 0.5)) {
        state = 2.0;
    }
    flakes[2u * i] = vec4<f32>(p, state);
    flakes[2u * i + 1u] = vec4<f32>(speed, 0.0);
}

@compute @workgroup_size(64)
fn cs_drift(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= u32(f.ground.z)) {
        return;
    }
    let i = u32(f.ground.w) + id.x;
    let h = hash(i * 3u + 17u);
    let box = f.box.xyz * 2.0;
    var place = flakes[2u * i];
    var speed = flakes[2u * i + 1u].xyz;
    var p = place.xyz - f.shift.xyz;
    if (place.w < 0.5) {
        // New: anywhere in the box, on the surface there.
        p = vec3<f32>(f.eye.x + (h.x - 0.5) * box.x, f.eye.y - 2.0, f.eye.z + (h.z - 0.5) * box.z);
        let g = shelter(p.xz);
        if (g > -1e8) {
            p.y = g + h.y * 0.3;
        }
        speed = vec3<f32>(0.0);
    }
    let dt = f.eye.w;
    var floor_y = shelter(p.xz);
    if (floor_y < -1e8) {
        floor_y = f.eye.y - 2.0;
    }
    let air = air_at(p, p.y - floor_y);
    // Along the air near the snow at once; up and down slowly, falling back.
    speed = vec3<f32>(speed.x + (air.v.x - speed.x) * (1.0 - exp(-dt / 0.1)), speed.y + (air.v.y * 1.5 - 0.6 - speed.y) * (1.0 - exp(-dt / 0.4)),
                      speed.z + (air.v.z - speed.z) * (1.0 - exp(-dt / 0.1)));
    p = p + speed * dt;
    let under = shelter(p.xz);
    if (under > -1e8) {
        floor_y = under;
    }
    if (p.y < floor_y + 0.01) {
        // A hop: thrown up again by the wind along the snow, higher in a stronger one.
        let kick = hash(i + u32(f.seed.x) * 7919u);
        p.y = floor_y + 0.01;
        speed.y = (0.2 + 1.2 * kick.x) * clamp(length(air.v.xz) / 5.0, 0.0, 1.5);
    }
    // Within a metre or two of the surface.
    if (p.y > floor_y + 0.4 + 1.6 * f.ground.y) {
        speed.y = min(speed.y, -0.3);
    }
    // Out of the box: in again on its other side, on the surface there.
    let before = p.xz;
    p = vec3<f32>(f.eye.x + (fract((p.x - f.eye.x) / box.x + 0.5) - 0.5) * box.x, p.y,
                  f.eye.z + (fract((p.z - f.eye.z) / box.z + 0.5) - 0.5) * box.z);
    if (any(p.xz != before)) {
        let g = shelter(p.xz);
        if (g > -1e8) {
            p.y = g + h.y * 0.3;
        }
    }
    // In a train's car: shown nowhere while there.
    flakes[2u * i] = vec4<f32>(p, select(1.0, 2.0, air.solid > 1.5));
    flakes[2u * i + 1u] = vec4<f32>(speed, 0.0);
}

@compute @workgroup_size(64)
fn cs_powder(@builtin(global_invocation_id) id: vec3<u32>) {
    let size = u32(f.powder.w);
    let i = id.x;
    if (i >= size) {
        return;
    }
    var g = grains[i];
    let dt = f.eye.w;
    let fresh = (i + size - u32(f.powder.x)) % size;
    if (fresh < u32(f.powder.y)) {
        // New this step: from the emitter whose running total passes it.
        let count = min(u32(f.powder.z), 64u);
        var e = 0u;
        for (var k = 0u; k < count; k = k + 1u) {
            if (f32(fresh) < emitters[k].place.w) {
                e = k;
                break;
            }
        }
        let emitter = emitters[e];
        let r = hash(i * 2654435761u + u32(f.seed.x) * 40503u);
        let r2 = hash(i + u32(f.seed.x) * 7919u + 13u);
        let puff = r.w < 0.25;
        let car = emitter.velocity.xyz;
        let strength = emitter.velocity.w;
        let across = emitter.across.xyz;
        let pace = length(car);
        let ahead = select(vec3<f32>(0.0), car / max(pace, 1e-3), pace > 0.1);
        let side = select(-1.0, 1.0, r.x >= 0.5);
        let at = emitter.place.xyz + across * (r.x - 0.5) * 2.6 + ahead * (r.y - 0.5) * 1.6 + vec3<f32>(0.0, r.z * 0.4, 0.0);
        var v: vec3<f32>;
        if (emitter.across.w > 0.5) {
            // A plough: thrown aside and up ahead of the car.
            v = car * (0.7 + 0.3 * r2.x) + across * side * (1.5 + 4.0 * r2.y) * strength + vec3<f32>(0.0, (1.0 + 3.0 * r2.z) * strength, 0.0);
        } else {
            // From under a bogie: pulled along by the car, up and aside
            // (a puff higher: the wake lifts the cloud to the windows).
            let up = select(0.4 + 2.2 * r2.y, 1.0 + 3.0 * r2.y, puff) * strength;
            v = car * (0.25 + 0.5 * r2.x) + across * (r.x - 0.5) * 3.0 + vec3<f32>(0.0, up, 0.0);
        }
        let life = select(1.0 + 2.0 * r2.z, 1.2 + 1.2 * r2.z, puff);
        let grain_size = select(0.004 + 0.008 * r2.w, 0.3 + 0.4 * r2.w, puff);
        g = Grain(vec4<f32>(at, 0.0), vec4<f32>(v, life), vec4<f32>(grain_size, strength, select(0.0, 1.0, puff), emitter.place.y));
    } else if (g.place.w >= g.speed.w) {
        // None, or gone.
        return;
    } else {
        var p = g.place.xyz - f.shift.xyz;
        var v = g.speed.xyz;
        var life = g.speed.w;
        let age = g.place.w + dt;
        // Its ground: the shelters' map near the rails' height (the ground
        // beside them, a platform), the rails' under a roof or a bridge.
        let rails = g.look.w - f.shift.y;
        let top = shelter(p.xz);
        let floor_y = select(rails, top, top > -1e8 && top < rails + 1.5);
        let air = air_at(p, p.y - floor_y);
        let puff = g.look.z > 0.5;
        // A puff goes with the air along, keeps rising a while (the wake's
        // turbulence) and sinks slowly; a grain lags and settles.
        let pace = select(0.25, 0.12, puff);
        let pace_up = select(0.25, 0.7, puff);
        let fall = select(0.6, 0.05, puff);
        let k = 1.0 - exp(-dt / pace);
        let k_up = 1.0 - exp(-dt / pace_up);
        v = vec3<f32>(v.x + (air.v.x - v.x) * k, v.y + (air.v.y - fall - v.y) * k_up, v.z + (air.v.z - v.z) * k);
        p = p + v * dt;
        if (p.y < floor_y) {
            // Down on the snow: it slides a little and is gone.
            p.y = floor_y;
            v = vec3<f32>(v.x * 0.5, 0.0, v.z * 0.5);
            if (!puff) {
                life = min(life, age + 0.3);
            }
        }
        if (air.solid > 1.5) {
            // Into a car.
            life = age;
        }
        g = Grain(vec4<f32>(p, age), vec4<f32>(v, life), vec4<f32>(g.look.xyz, rails));
    }
    grains[i] = g;
}
