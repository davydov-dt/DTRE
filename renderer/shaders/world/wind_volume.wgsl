// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The air round the eye (renderer::snow_wind_volume, snow_wind.hpp): a
// 64 × 32 × 64 m volume of 1 m cells that wraps round as the eye moves
// (a cell kept in its texel while it stays in the volume; one coming in
// starts as the weather's air). Each frame:
//   setup      the weather's air (the wind near the ground slower, its gusts
//              and large eddies) pulls each cell's air towards it over 2 s;
//              below the shelters' map (the ground, roofs, buildings) the air
//              is still and solid; in a train's car it moves with the car,
//              and within 2 m of a moving car it is dragged along;
//   advect     the air carried by itself (semi-Lagrangian);
//   divergence how much flows out of each cell;
//   jacobi     the pressure that stops it (from the last frame's);
//   project    the air less the pressure's push: it flows round the cars
//              and the shelters, neither gathering nor thinning.
// The snow (weather_flow.wgsl) takes its air from the result.

struct Solve {
    low: vec4<i32>,       // the volume's lowest world cell (xyz)
    lmod: vec4<i32>,      // it modulo the cells (the texel it starts at); w the cars
    low_scene: vec4<f32>, // its lowest corner in the scene (xyz); w a cell (m)
    wind: vec4<f32>,      // xyz the weather's wind (m/s, at 10 m); w the step (s)
    large: vec4<f32>,     // xyz where the large eddies are carried to (m); w their speed
    gusts: vec4<f32>,     // xyz the gusts'; w how strong (0..1)
    cover: vec4<f32>,     // the shelters' map: xy its centre (scene x, z), z half its side (m), w texels a side (0: none)
    cover_dy: vec4<f32>,  // x: its heights to the scene's (m)
};

struct Car {
    to_local: mat4x4<f32>, // scene to the car's model
    low: vec4<f32>,        // its box in the model
    high: vec4<f32>,
    velocity: vec4<f32>,   // scene, m/s
};

const NX: i32 = 64;
const NY: i32 = 32;
const NZ: i32 = 64;

@group(0) @binding(0) var<uniform> s: Solve;
@group(0) @binding(1) var noise: texture_3d<f32>;
@group(0) @binding(2) var linear_repeat: sampler;
@group(0) @binding(3) var<storage, read> cover: array<f32>;
@group(0) @binding(4) var<storage, read> cars: array<Car>;
@group(0) @binding(5) var air_in: texture_3d<f32>;
@group(0) @binding(6) var air_out: texture_storage_3d<rgba16float, write>;
@group(0) @binding(7) var<storage, read_write> stamps: array<u32>;
@group(0) @binding(8) var<storage, read> pressure_in: array<f32>;
@group(0) @binding(9) var<storage, read_write> pressure_out: array<f32>;
@group(0) @binding(10) var<storage, read_write> divergence: array<f32>;

fn dims() -> vec3<i32> {
    return vec3<i32>(NX, NY, NZ);
}

// A texel's place in the volume (0 its lowest cell) and back.
fn local_of(t: vec3<i32>) -> vec3<i32> {
    return (t - s.lmod.xyz + dims()) % dims();
}

fn texel_of(o: vec3<i32>) -> vec3<i32> {
    return (s.lmod.xyz + o) % dims();
}

fn index_of(t: vec3<i32>) -> u32 {
    return u32(t.x + NX * (t.y + NY * t.z));
}

fn outside(o: vec3<i32>) -> bool {
    return any(o < vec3<i32>(0)) || any(o >= dims());
}

// The world cell a texel holds, as kept with it (0: none yet).
fn stamp_of(c: vec3<i32>) -> u32 {
    let u = bitcast<vec3<u32>>(c) & vec3<u32>(1023u);
    return (u.x | (u.y << 10u) | (u.z << 20u)) + 1u;
}

// The shelters' height under a point (scene x, z; none: far below).
fn shelter(p: vec2<f32>) -> f32 {
    let size = s.cover.w;
    if (size < 1.0) {
        return -1e9;
    }
    let uv = (p - s.cover.xy) / (2.0 * s.cover.z) + vec2<f32>(0.5);
    if (any(uv < vec2<f32>(0.0)) || any(uv >= vec2<f32>(1.0))) {
        return -1e9;
    }
    let t = vec2<u32>(uv * size);
    return cover[t.x + t.y * u32(size)] + s.cover_dy.x;
}

// The wind near the surface below as a part of the weather's (snow_wind.hpp).
fn near_ground(height: f32) -> f32 {
    let z = max(height, 0.0);
    return clamp(log((z + 0.03) / 0.03) / log((10.0 + 0.03) / 0.03), 0.0, 1.15);
}

// The weather's air at a point of the world (within the noise's 64 m), so
// high above the surface below: the wind in gusts, the large eddies.
fn weather_air(world: vec3<f32>, above: f32) -> vec3<f32> {
    let low = near_ground(above);
    let large = textureSampleLevel(noise, linear_repeat, (world - s.large.xyz) / 32.0, 0.0).xyz * 2.5;
    let gust = textureSampleLevel(noise, linear_repeat, (world - s.gusts.xyz) / 64.0 + vec3<f32>(0.5, 0.25, 0.75), 0.0).w;
    return s.wind.xyz * (1.0 + s.gusts.w * gust) * low + large * s.large.w * max(low, 0.5);
}

@compute @workgroup_size(4, 4, 4)
fn cs_setup(@builtin(global_invocation_id) id: vec3<u32>) {
    let t = vec3<i32>(id);
    if (any(t >= dims())) {
        return;
    }
    let o = local_of(t);
    let c = s.low.xyz + o;
    let index = index_of(t);
    let cell = s.low_scene.w;
    let centre = s.low_scene.xyz + (vec3<f32>(o) + vec3<f32>(0.5)) * cell;
    let world = (vec3<f32>((c % 64 + 64) % 64) + vec3<f32>(0.5)) * cell;
    let floor_y = shelter(centre.xz);
    let above = select(10.0, centre.y - floor_y, floor_y > -1e8);
    let weather = weather_air(world, above);
    let stamp = stamp_of(c);
    var v: vec3<f32>;
    if (stamps[index] != stamp) {
        // A cell just come into the volume: the weather's air, no pressure.
        stamps[index] = stamp;
        v = weather;
        pressure_out[index] = 0.0;
    } else {
        v = textureLoad(air_in, t, 0).xyz;
    }
    var solid = 0.0;
    if (centre.y < floor_y) {
        // Under a shelter (the ground, a roof, a building): still.
        v = vec3<f32>(0.0);
        solid = 1.0;
    } else {
        v = v + (weather - v) * (1.0 - exp(-s.wind.w / 2.0));
    }
    // The trains' cars: the air in one moves with it; near one moving, it is
    // dragged along (the air a train pulls after it).
    let n = min(u32(s.lmod.w), 32u);
    for (var k = 0u; k < n; k = k + 1u) {
        let car = cars[k];
        let local = (car.to_local * vec4<f32>(centre, 1.0)).xyz;
        let out = max(car.low.xyz - local, local - car.high.xyz);
        if (all(out <= vec3<f32>(0.0))) {
            v = car.velocity.xyz;
            solid = 2.0;
            break;
        }
        let d = length(max(out, vec3<f32>(0.0)));
        if (solid < 0.5 && d < 2.0 && dot(car.velocity.xyz, car.velocity.xyz) > 1.0) {
            let pull = (1.0 - d / 2.0) * (1.0 - exp(-s.wind.w / 0.3));
            v = mix(v, car.velocity.xyz * 0.6, pull);
        }
    }
    textureStore(air_out, t, vec4<f32>(v, solid));
}

// The air at a place of the volume (cells from its lowest corner), within it.
fn air_at(q: vec3<f32>) -> vec4<f32> {
    let inside = clamp(q, vec3<f32>(0.5), vec3<f32>(dims()) - vec3<f32>(0.5));
    return textureSampleLevel(air_in, linear_repeat, (inside + vec3<f32>(s.lmod.xyz)) / vec3<f32>(dims()), 0.0);
}

@compute @workgroup_size(4, 4, 4)
fn cs_advect(@builtin(global_invocation_id) id: vec3<u32>) {
    let t = vec3<i32>(id);
    if (any(t >= dims())) {
        return;
    }
    let a = textureLoad(air_in, t, 0);
    if (a.w > 0.5) {
        textureStore(air_out, t, a);
        return;
    }
    let o = local_of(t);
    let back = vec3<f32>(o) + vec3<f32>(0.5) - a.xyz * s.wind.w / s.low_scene.w;
    let b = air_at(back);
    // From inside a solid: this cell's own (no air out of the ground).
    textureStore(air_out, t, vec4<f32>(select(b.xyz, a.xyz, b.w > 0.5), 0.0));
}

// A neighbour's air (beyond the volume: as this cell's).
fn neighbour_air(o: vec3<i32>, own: vec4<f32>) -> vec4<f32> {
    if (outside(o)) {
        return own;
    }
    return textureLoad(air_in, texel_of(o), 0);
}

@compute @workgroup_size(4, 4, 4)
fn cs_divergence(@builtin(global_invocation_id) id: vec3<u32>) {
    let t = vec3<i32>(id);
    if (any(t >= dims())) {
        return;
    }
    let index = index_of(t);
    let a = textureLoad(air_in, t, 0);
    if (a.w > 0.5) {
        divergence[index] = 0.0;
        return;
    }
    let o = local_of(t);
    let dx = neighbour_air(o + vec3<i32>(1, 0, 0), a).x - neighbour_air(o - vec3<i32>(1, 0, 0), a).x;
    let dy = neighbour_air(o + vec3<i32>(0, 1, 0), a).y - neighbour_air(o - vec3<i32>(0, 1, 0), a).y;
    let dz = neighbour_air(o + vec3<i32>(0, 0, 1), a).z - neighbour_air(o - vec3<i32>(0, 0, 1), a).z;
    divergence[index] = 0.5 * (dx + dy + dz) / s.low_scene.w;
}

// A neighbour's pressure: beyond the volume none (the air flows freely in
// and out there), in a solid as this cell's (no flow into it).
fn neighbour_pressure(o: vec3<i32>, own: f32) -> f32 {
    if (outside(o)) {
        return 0.0;
    }
    let t = texel_of(o);
    if (textureLoad(air_in, t, 0).w > 0.5) {
        return own;
    }
    return pressure_in[index_of(t)];
}

@compute @workgroup_size(4, 4, 4)
fn cs_jacobi(@builtin(global_invocation_id) id: vec3<u32>) {
    let t = vec3<i32>(id);
    if (any(t >= dims())) {
        return;
    }
    let index = index_of(t);
    if (textureLoad(air_in, t, 0).w > 0.5) {
        pressure_out[index] = 0.0;
        return;
    }
    let o = local_of(t);
    let own = pressure_in[index];
    let around = neighbour_pressure(o + vec3<i32>(1, 0, 0), own) + neighbour_pressure(o - vec3<i32>(1, 0, 0), own)
        + neighbour_pressure(o + vec3<i32>(0, 1, 0), own) + neighbour_pressure(o - vec3<i32>(0, 1, 0), own)
        + neighbour_pressure(o + vec3<i32>(0, 0, 1), own) + neighbour_pressure(o - vec3<i32>(0, 0, 1), own);
    let cell = s.low_scene.w;
    pressure_out[index] = (around - divergence[index] * cell * cell) / 6.0;
}

@compute @workgroup_size(4, 4, 4)
fn cs_project(@builtin(global_invocation_id) id: vec3<u32>) {
    let t = vec3<i32>(id);
    if (any(t >= dims())) {
        return;
    }
    let a = textureLoad(air_in, t, 0);
    if (a.w > 0.5) {
        textureStore(air_out, t, a);
        return;
    }
    let o = local_of(t);
    let own = pressure_in[index_of(t)];
    let g = vec3<f32>(neighbour_pressure(o + vec3<i32>(1, 0, 0), own) - neighbour_pressure(o - vec3<i32>(1, 0, 0), own),
                      neighbour_pressure(o + vec3<i32>(0, 1, 0), own) - neighbour_pressure(o - vec3<i32>(0, 1, 0), own),
                      neighbour_pressure(o + vec3<i32>(0, 0, 1), own) - neighbour_pressure(o - vec3<i32>(0, 0, 1), own))
        * (0.5 / s.low_scene.w);
    textureStore(air_out, t, vec4<f32>(a.xyz - g, 0.0));
}
