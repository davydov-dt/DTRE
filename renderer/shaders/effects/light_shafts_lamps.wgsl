// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The lamps' and the signals' light in the air (lamp_air.hpp): each lamp a
// rectangle of the half-size image, added to the sun's shafts there. After
// light_shafts_common.
struct LampInAir {
    to_light: mat4x4<f32>,
    size: vec4<f32>,   // Light.size (common/light_shapes)
    colour: vec4<f32>, // rgb: its light at 1 m; w: its softening squared (m2)
    shape: vec4<f32>,  // x: its kind, y: where its edge starts to fade, z: its own reach, w: how far from it it is drawn
    place: vec4<f32>,  // xyz: the lamp
};
@group(0) @binding(3) var<storage, read> lamps_in_air: array<LampInAir>;
@group(1) @binding(0) var<uniform> effects: Effects;
@group(1) @binding(2) var shadow_sampler: sampler_comparison;
@group(1) @binding(7) var lamp_shadow_map: texture_depth_2d_array;

struct LampOut {
    @builtin(position) position: vec4<f32>,
    @location(0) @interpolate(flat) lamp: u32,
};

@vertex
fn vs_lamp(@builtin(vertex_index) index: u32, @builtin(instance_index) lamp: u32, @location(0) rect: vec4<f32>) -> LampOut {
    // Two triangles.
    var corners = array<vec2<f32>, 6>(vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 0.0), vec2<f32>(0.0, 1.0), vec2<f32>(0.0, 1.0), vec2<f32>(1.0, 0.0),
                                      vec2<f32>(1.0, 1.0));
    let at = corners[index];
    var out: LampOut;
    out.position = vec4<f32>(mix(rect.xy, rect.zw, at), 0.0, 1.0);
    out.lamp = lamp;
    return out;
}

// The sun's shafts as they are (the image the lamps are added to), with their
// distances: every other texel has the nearest thing's of its four pixels,
// the others the farthest's (fs_march), so a wire before a floodlight's glow
// keeps the little light on this side of it, and the sky beside it all of it.
@fragment
fn fs_copy(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    return textureLoad(input_image, vec2<i32>(position.xy), 0);
}

// How far along the ray the air starts: at the cab's wall when the eye is in
// a room (the lamps outside light no air in it).
fn out_of_room(eye: vec3<f32>, dir: vec3<f32>) -> f32 {
    if (shafts.eye.w <= 0.0) { return 0.0; }
    let o = (shafts.to_room * vec4<f32>(eye, 1.0)).xyz;
    let d = (shafts.to_room * vec4<f32>(dir, 0.0)).xyz;
    if (any(o < shafts.room_lower.xyz) || any(o > shafts.room_upper.xyz)) { return 0.0; }
    let wall = select(shafts.room_lower.xyz, shafts.room_upper.xyz, d > vec3<f32>(0.0));
    let t = (wall - o) / select(d, vec3<f32>(1e-6), abs(d) < vec3<f32>(1e-6));
    return max(min(min(abs(t.x), abs(t.y)), abs(t.z)), 0.0);
}

// The lamp's shadow map, if it has one (effects.lamp_shadow_keys), else -1.
fn lamp_slot(key: vec3<f32>) -> i32 {
    let count = min(u32(effects.lamp_shadow_params.x), 8u);
    for (var s = 0u; s < count; s = s + 1u) {
        if (distance(effects.lamp_shadow_keys[s].xyz, key) < 0.001) { return i32(s); }
    }
    return -1;
}

fn lamp_reaches(slot: i32, p: vec3<f32>) -> f32 {
    if (slot < 0) { return 1.0; }
    let s = u32(slot);
    let clip = effects.lamp_shadows[s] * vec4<f32>(p, 1.0);
    if (clip.w <= 0.0) { return 1.0; }
    let ndc = clip.xyz / clip.w;
    let uv = ndc.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
    if (any(uv < vec2<f32>(0.0)) || any(uv > vec2<f32>(1.0)) || ndc.z < 0.0 || ndc.z > 1.0) { return 1.0; }
    let lit = textureSampleCompareLevel(lamp_shadow_map, shadow_sampler, uv, s, ndc.z);
    return mix(1.0, lit, effects.lamp_shadow_keys[s].w);
}

// The stretch of the ray (light space, unit `d`) inside the lamp's cone:
// x its start, y its end within `span`; empty when y <= x.
fn in_cone(lamp: LampInAir, o: vec3<f32>, d: vec3<f32>, span: vec2<f32>) -> vec2<f32> {
    let kind = i32(lamp.shape.x);
    if (kind == 2) { return span; }
    let spread = select(lamp.size.xy, lamp.size.yy, kind == 1);
    let source = lamp.size.w / max(0.5 * (spread.x + spread.y), 1e-3);
    // In front of the lamp.
    var low = span.x;
    var high = span.y;
    if (abs(d.z) < 1e-5) {
        if (o.z <= 0.0) { return vec2<f32>(0.0, 0.0); }
    } else if (d.z > 0.0) {
        low = max(low, -o.z / d.z);
    } else {
        high = min(high, -o.z / d.z);
    }
    if (high <= low) { return vec2<f32>(0.0, 0.0); }
    // Within sqrt((x / sx)2 + (y / sy)2) = z + source: a t2 + 2 b t + c <= 0.
    let q = o.xy / spread;
    let r = d.xy / spread;
    let z = o.z + source;
    var a = dot(r, r) - d.z * d.z;
    if (abs(a) < 1e-5) { a = select(-1e-5, 1e-5, a >= 0.0); }
    let b = dot(q, r) - z * d.z;
    let c = dot(q, q) - z * z;
    let root = b * b - a * c;
    if (root <= 0.0) { return select(vec2<f32>(0.0, 0.0), vec2<f32>(low, high), a < 0.0); }
    let h = sqrt(root);
    let first = min((-b - h) / a, (-b + h) / a);
    let second = max((-b - h) / a, (-b + h) / a);
    if (a > 0.0) { return vec2<f32>(max(low, first), min(high, second)); }
    if (d.z > 0.0) { return vec2<f32>(max(low, second), high); }
    return vec2<f32>(low, min(high, first));
}

// How much of the lamp's light goes to a point of its space: its cone's (or
// its ball's) soft edge, as physical_light (common/light_shapes).
fn shape_at(lamp: LampInAir, p: vec3<f32>) -> f32 {
    let kind = i32(lamp.shape.x);
    var d = 0.0;
    if (kind == 1) {
        d = max(length(p.xy) - lamp.size.w, 0.0) / max(p.z * lamp.size.y, 1e-4);
    } else if (kind == 4) {
        let source = lamp.size.w / max(0.5 * (lamp.size.x + lamp.size.y), 1e-3);
        d = max(length(p.xy / lamp.size.xy) - source, 0.0) / max(p.z, 1e-4);
    } else {
        d = length(vec3<f32>(p.xy * lamp.size.z / lamp.size.xy, p.z)) / lamp.size.z;
    }
    return 1.0 - smoothstep(lamp.shape.y, 1.0, d);
}

// The light a lamp's air sends to the eye along the pixel's ray. The light
// falls off as the inverse square of the distance to the lamp, so the points
// are spread evenly by the angle the ray turns through round the lamp, not
// by length (equiangular: Kulla and Fajardo 2012): what is left changes
// smoothly, and eight points give it without noise. Sixteen, set apart from
// pixel to pixel, where the lamp has a shadow map to ask.
@fragment
fn fs_lamp(in: LampOut) -> @location(0) vec4<f32> {
    let lamp = lamps_in_air[in.lamp];
    let texel = vec2<i32>(in.position.xy);
    let end = textureLoad(input_image, texel, 0).a;
    let uv = (vec2<f32>(texel * 2) + vec2<f32>(1.0)) / shafts.sizes.zw;
    let eye = shafts.eye.xyz;
    let dir = normalize(world_at(uv, 1.0) - eye);
    let start = out_of_room(eye, dir);
    if (end <= start) { discard; }
    // The ray in the lamp's space, its lengths there (an object may be
    // scaled: `scale` of them a metre).
    let o = (lamp.to_light * vec4<f32>(eye, 1.0)).xyz;
    let way = (lamp.to_light * vec4<f32>(dir, 0.0)).xyz;
    let scale = max(length(way), 1e-6);
    let d = way / scale;
    let reach = min(lamp.shape.z, lamp.shape.w);
    let middle = -dot(o, d);
    let aside = dot(o, o) - middle * middle;
    if (aside >= reach * reach) { discard; }
    let chord = sqrt(reach * reach - aside);
    let span = in_cone(lamp, o, d, vec2<f32>(max(start * scale, middle - chord), min(end * scale, middle + chord)));
    if (span.y <= span.x) { discard; }
    let near = sqrt(max(aside, 0.0) + lamp.colour.w);
    let from_angle = atan((span.x - middle) / near);
    let to_angle = atan((span.y - middle) / near);
    let slot = lamp_slot(lamp.to_light[3].xyz);
    let points = select(8u, 16u, slot >= 0);
    let jitter = select(0.5, fract(52.9829189 * fract(dot(floor(in.position.xy), vec2<f32>(0.06711056, 0.00583715)))), slot >= 0);
    // The air's thickness: in all of it, and the mist's layer (common/mist).
    let everywhere = shafts.beam.z;
    var sum = 0.0;
    for (var i = 0u; i < min(points, 16u); i = i + 1u) {
        let angle = mix(from_angle, to_angle, (f32(i) + jitter) / f32(points));
        let t = middle + near * tan(angle);
        let p = o + d * t;
        let away = length(p);
        let far = away / lamp.shape.z;
        let seen = clamp(1.0 - (away * away) / (lamp.shape.w * lamp.shape.w), 0.0, 1.0);
        let window = clamp(1.0 - far * far * far * far, 0.0, 1.0) * seen;
        // Henyey-Greenstein's forward peak of a mist's drops (g 0.75) and a
        // little of an even scatter, times pi: the scene lights a surface with its colour
        // x the light (no 1 / pi), the air is weighed the same way.
        let turn = clamp(dot(p, -d) / max(away, 1e-4), -1.0, 1.0);
        let forward = 0.4375 / (12.566371 * pow(max(1.5625 - 1.5 * turn, 1e-4), 1.5));
        let phase = 3.14159265 * (0.75 * forward + 0.25 / 12.566371);
        let metres = t / scale;
        let rise = dir.y * metres * effects.mist.y;
        let here = everywhere + effects.mist.x * exp(-max(effects.mist.z + rise, 0.0));
        let on_the_way = (everywhere + effects.mist.x * mist_share(rise)) * metres + here * away / scale;
        sum = sum + here * shape_at(lamp, p) * window * window * phase * exp(-on_the_way) * lamp_reaches(slot, eye + dir * metres);
    }
    let light = lamp.colour.rgb * (shafts.beam.w * sum * (to_angle - from_angle) / (f32(points) * near * scale));
    return vec4<f32>(min(light, vec3<f32>(16.0)), 0.0);
}
