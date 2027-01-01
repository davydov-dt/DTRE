// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Port of RTS terrain.vert/frag, the additional light sources included.
struct Draw {
    mvp: mat4x4<f32>,
    offset: vec4<f32>,
    uv_rect: vec4<f32>,
    uv_mode: vec4<f32>,
};

struct Frame {
    light_diffuse: vec4<f32>,
    light_ambient: vec4<f32>,
    light_direction: vec4<f32>,
    fog_colour: vec4<f32>,
    fog_distance: vec4<f32>,
    lights: array<Light, 90>, // nine a ring
    ring_counts: array<vec4<i32>, 3>,
    shading: vec4<f32>, // x: the experimental path's night ambient factor, y: the ground's texture LOD bias (the benchmark's "without texturing", else 0), z: 1 the frame is linear, w: 1 PBR
    fog_sun: vec4<f32>,             // xy: the sun's way along the ground (0: no ring), zw: the eye's x, z
    fog_ring: array<vec4<f32>, 12>, // the horizon's colour at each fog_ring_angle (fog_ring.hpp)
    surface: vec4<f32>,             // the ground: roughness, metallic, a dielectric's F0, specular factor (SurfaceMaterial)
};

// The experimental path (openRTS's shading, as the models': linear light,
// lamps added) and the HDR frame (no soft clip, the tone pass does it).
override experimental: bool = false;
override hdr_output: bool = false;

@group(0) @binding(0) var base_texture: texture_2d<f32>;
@group(0) @binding(1) var micro_texture: texture_2d<f32>;
@group(0) @binding(2) var terrain_sampler: sampler;
// The ground texture's material (openRTS, docs/pbr-materials.md): its
// normal map, ORM map and numbers; a flat map, a white one and no file
// without one.
struct TerrainMaterial {
    factors: vec4<f32>, // roughness, metallic, a dielectric's F0, specular
    extra: vec4<f32>,   // normal strength, occlusion strength, 1 a normal map, 1 a material file
};
@group(0) @binding(3) var normal_texture: texture_2d<f32>;
@group(0) @binding(4) var orm_texture: texture_2d<f32>;
@group(0) @binding(5) var<uniform> ground: TerrainMaterial;
@group(1) @binding(0) var<uniform> draw: Draw;
@group(1) @binding(1) var<uniform> frame: Frame;

struct VertexIn {
    @location(0) position: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) uv: vec2<f32>,
    // The patch's ring of further lights, passed as the draw's first instance.
    @builtin(instance_index) ring: u32,
};

struct VertexOut {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) colour: vec4<f32>,
    @location(2) fog: vec4<f32>,
    @location(3) world: vec4<f32>,
    @location(4) normal: vec3<f32>,
    @location(5) @interpolate(flat) ring: u32,
};

fn ring_count(ring: u32) -> i32 {
    return min(frame.ring_counts[ring / 4u][ring % 4u], 9);
}

@vertex
fn vs_main(input: VertexIn) -> VertexOut {
    var out: VertexOut;
    out.ring = min(input.ring, 9u);
    out.clip = draw.mvp * vec4<f32>(input.position, 1.0);
    out.uv = draw.uv_rect.xy + input.uv * draw.uv_rect.zw;
    out.world = vec4<f32>(input.position + draw.offset.xyz, 1.0);
    out.normal = input.normal;

    let factor = clamp(-dot(input.normal, frame.light_direction.xyz) * 2.0, 0.0, 1.0);
    let diffuse = max(frame.light_diffuse * factor, vec4<f32>(0.0));
    let ambient = max(frame.light_ambient, vec4<f32>(0.0));
    out.colour = max(diffuse, ambient);

    let fog_start = frame.fog_distance.x;
    let fog_end = frame.fog_distance.y;
    if (fog_end <= 0.0) {
        out.fog = vec4<f32>(0.0);
    } else if (fog_end > fog_start) {
        let amount = clamp(frame.fog_colour.w * ((out.clip.w - fog_start) / (fog_end - fog_start)), 0.0, 1.0);
        out.fog = vec4<f32>(fog_ring_colour(out.world.xyz, frame.fog_colour.xyz), amount);
    } else {
        out.fog = vec4<f32>(fog_ring_colour(out.world.xyz, frame.fog_colour.xyz), frame.fog_colour.w);
    }
    return out;
}

// openRTS's grass (docs/grass.md): a blade a instance, 15 vertices (three
// quads and the tip), bent by its lean and the wind, coloured by the ground
// under its root (the fragment shader samples the ground texture at its
// uv). The draw's uv_mode: the clock (s), the reach (m), 1 to grow only on
// green ground (no .rtst), the wind's strength; uv_rect.x: the lamps' ring.
struct GrassIn {
    @location(6) place: vec4<f32>,  // xyz in the tile, w the height
    @location(7) ground: vec4<f32>, // uv, seed (its whole part: the share's place, 0..1023), width
    @builtin(vertex_index) corner: u32,
};

@vertex
fn vs_grass(input: GrassIn) -> VertexOut {
    var out: VertexOut;
    out.ring = min(u32(draw.uv_rect.x), 9u);
    let seed = fract(input.ground.z);
    let place = (floor(input.ground.z) + 0.5) / 1024.0;
    var height = input.place.w;
    // The ground under it, blurred (a texel alone gives a speckle): the
    // blade's colour, and no grass on ballast, sand, tarmac or snow.
    let ground = textureSampleLevel(base_texture, terrain_sampler, input.ground.xy, 5.0).rgb;
    if (draw.uv_mode.z > 0.5) {
        // Green to olive (g at least 0.88 r, over b; linear light, the
        // textures are sRGB): not grey ballast or tarmac, brown soil, sand,
        // nor snow.
        let bright = max(max(ground.r, ground.g), ground.b);
        // Soft: shorter as the ground turns less green (no hard edge).
        let olive = smoothstep(0.86, 0.95, ground.g / max(ground.r, 1e-3));
        let over_blue = smoothstep(0.008, 0.03, ground.g - ground.b);
        height = height * olive * over_blue * (1.0 - smoothstep(0.6, 0.75, bright));
    }
    // Shorter towards the edge of its reach.
    let root_world = input.place.xyz + draw.offset.xyz;
    let away = length(root_world.xz - frame.fog_sun.zw);
    height = height * (1.0 - smoothstep(draw.uv_mode.y * 0.75, draw.uv_mode.y, away));
    // Thinner with distance (terrain_grass.hpp, grass_share): every tuft
    // within a fifth of the reach, then a share as 1/distance; a tuft past
    // its share shrinks away (no pop), the kept ones wider so the ground
    // stays as covered (a far blade was thinner than a pixel).
    let near = max(draw.uv_mode.y * 0.2, 1.0);
    let share = select(near / max(away, 1e-3), 1.0, away <= near);
    height = height * (1.0 - smoothstep(share * 0.8, share, place));
    let widen = inverseSqrt(share);

    // A tuft: three blades from one root fanning out (45 vertices), each 15:
    // two quads and the pointed tip. A flower (width < 0): a thin stem and,
    // in place of the other two blades, two crossed petal quads at its top.
    let flower = input.ground.w < 0.0;
    let blade = input.corner / 15u;
    let c = input.corner % 15u;
    var level = 0.0;
    var side = 0.0;
    var up = 0.0;
    var k = 0u;
    if (c >= 12u) {
        level = select(3.0, 4.0, c == 14u);
        side = select(-1.0, 1.0, c == 13u);
        if (c == 14u) { side = 0.0; }
    } else {
        let quad = f32(c / 6u);
        k = c % 6u;
        // two triangles: (0,-) (0,+) (1,-) ; (1,-) (0,+) (1,+)
        up = select(0.0, 1.0, k == 2u || k == 3u || k == 5u);
        level = quad * 1.5 + up * 1.5; // 0, 1.5, 3 over the two quads
        side = select(-1.0, 1.0, k == 1u || k == 4u || k == 5u);
    }
    let fb = f32(blade);
    let jitter = fract(seed * (17.3 + fb * 9.1));
    let angle = seed * 6.2831853 + fb * 2.094 + (jitter - 0.5) * 0.9;
    let facing = vec3<f32>(cos(angle), 0.0, sin(angle));
    let across = vec3<f32>(-facing.z, 0.0, facing.x);
    let blade_height = height * select(0.55 + 0.45 * jitter, 1.0, blade == 0u);
    let t = clamp(level / 4.0, 0.0, 1.0);
    // Lean out of the tuft, and the wind: more at the top.
    let time = draw.uv_mode.x;
    let gust = sin(time * 1.3 + root_world.x * 0.11 + root_world.z * 0.07) * 0.5
             + sin(time * 2.9 + root_world.x * 0.31 - root_world.z * 0.23 + seed * 6.0) * 0.25;
    let wind = vec3<f32>(0.8, 0.0, 0.6) * gust * draw.uv_mode.w;
    let lean = select(0.2 + 0.45 * jitter, 0.08, flower);
    let bend = (facing * lean + wind) * t * t * blade_height;
    let width = abs(input.ground.w) * widen * (1.0 - t * 0.9);
    let root = input.place.xyz + facing * 0.015;
    var local = root + vec3<f32>(0.0, t * blade_height, 0.0) + bend + across * side * width;
    out.normal = normalize(mix(facing, vec3<f32>(0.0, 1.0, 0.0), 0.6));
    var petal = false;
    if (flower && blade > 0u) {
        // The petals: crossed quads round the stem's top (the tip collapsed).
        // A flat star of five petals round the stem's top, nearly level:
        // blade 1 the petals 0..2, blade 2 the petals 3..4 (a triangle each,
        // three corners: the middle, two at the petal's tip either side),
        // none where the stem is cut (the ground's test, the reach's edge).
        let top = input.place.xyz + vec3<f32>(0.0, height, 0.0) + (vec3<f32>(0.08, 0.0, 0.0) + wind) * height;
        let r = (0.03 + 0.015 * fract(seed * 3.7)) * smoothstep(0.08, 0.2, height);
        let tri = c / 3u;
        let corner = c % 3u;
        let petal_index = select(tri, tri + 3u, blade == 2u);
        local = top;
        if (tri < 3u && petal_index < 5u && corner > 0u) {
            let a = seed * 6.2831853 + f32(petal_index) * 1.2566371 + select(-0.38, 0.38, corner == 2u);
            local = top + vec3<f32>(cos(a), 0.12, sin(a)) * r;
        }
        out.normal = vec3<f32>(0.0, 1.0, 0.0);
        petal = true;
    }
    out.clip = draw.mvp * vec4<f32>(local, 1.0);
    out.uv = input.ground.xy;
    out.world = vec4<f32>(local + draw.offset.xyz, 1.0);

    // Its colour (fs_grass): the ground's, a little greener, a blade a bit
    // apart from the next, darker at the root among the others; a flower's
    // petals white, yellow, blue or red.
    let luma = dot(ground, vec3<f32>(0.3, 0.55, 0.15));
    let greener = mix(ground, vec3<f32>(luma * 0.85, luma * 1.12, luma * 0.55), 0.45);
    // Lighter and a little yellower to the tip (it stood out too little
    // from the ground, 2026-12-20), the root still in the others' shade.
    let tone = 0.85 + 0.3 * jitter;
    let tip = mix(vec3<f32>(1.0), vec3<f32>(1.12, 1.06, 0.72), t * (0.3 + 0.4 * fract(seed * 5.3)));
    out.colour = vec4<f32>(greener * tone * tip * (0.65 + 0.6 * t), 1.0);
    if (petal) {
        let pick = u32(fract(seed * 13.7) * 4.0);
        var tint = vec3<f32>(0.92, 0.92, 0.88);
        if (pick == 1u) { tint = vec3<f32>(0.95, 0.82, 0.18); }
        if (pick == 2u) { tint = vec3<f32>(0.45, 0.5, 0.9); }
        if (pick == 3u) { tint = vec3<f32>(0.85, 0.2, 0.18); }
        out.colour = vec4<f32>(tint, 1.0);
    }

    let fog_start = frame.fog_distance.x;
    let fog_end = frame.fog_distance.y;
    if (fog_end <= 0.0) {
        out.fog = vec4<f32>(0.0);
    } else if (fog_end > fog_start) {
        let amount = clamp(frame.fog_colour.w * ((out.clip.w - fog_start) / (fog_end - fog_start)), 0.0, 1.0);
        out.fog = vec4<f32>(fog_ring_colour(out.world.xyz, frame.fog_colour.xyz), amount);
    } else {
        out.fog = vec4<f32>(fog_ring_colour(out.world.xyz, frame.fog_colour.xyz), frame.fog_colour.w);
    }
    return out;
}

// The grass's colour is its vertices' (vs_grass), lit as the ground is.
@fragment
fn fs_grass(input: VertexOut) -> @location(0) vec4<f32> {
    // Debug view 1 (the base colour; the benchmark's simple pixel shader).
    if (effects.views.x > 0.5 && effects.views.x < 1.5) {
        let shown = clamp(input.colour.xyz, vec3<f32>(0.0), vec3<f32>(1.0));
        return vec4<f32>(select(shown, pow(shown, vec3<f32>(2.2)), frame.shading.z > 0.5), 1.0);
    }
    return shade_experimental(input, vec4<f32>(input.colour.xyz, 1.0), normalize(input.normal), vec3<f32>(1.0, 0.85, 0.0));
}

// Water layers (RTS water.vert): lit with the normal up; UVs per patch, or
// following the camera (world_water_layer_sky_reflection, 0x4A2144).
struct WaterIn {
    @location(0) position: vec3<f32>,
    @location(1) patch_corner: vec2<f32>,
    @location(2) corner: vec2<f32>,
    @builtin(instance_index) ring: u32,
};

@vertex
fn vs_water(input: WaterIn) -> VertexOut {
    var out: VertexOut;
    out.ring = min(input.ring, 9u);
    out.clip = draw.mvp * vec4<f32>(input.position, 1.0);
    if (draw.uv_mode.x > 0.5) {
        let size = draw.uv_mode.w;
        let start = vec2<f32>((input.patch_corner.x + draw.offset.x - draw.uv_mode.y) / size,
                              (draw.uv_mode.z - input.patch_corner.y - draw.offset.z) / size);
        out.uv = start + draw.uv_rect.xy + input.corner * draw.uv_rect.zw;
    } else {
        out.uv = draw.uv_rect.xy + input.corner * draw.uv_rect.zw;
    }
    out.world = vec4<f32>(input.position + draw.offset.xyz, 1.0);
    out.normal = vec3<f32>(0.0, 1.0, 0.0);
    let factor = clamp(-dot(out.normal, frame.light_direction.xyz) * 2.0, 0.0, 1.0);
    out.colour = max(max(frame.light_diffuse * factor, vec4<f32>(0.0)), max(frame.light_ambient, vec4<f32>(0.0)));
    let fog_start = frame.fog_distance.x;
    let fog_end = frame.fog_distance.y;
    if (fog_end <= 0.0) {
        out.fog = vec4<f32>(0.0);
    } else if (fog_end > fog_start) {
        let amount = clamp(frame.fog_colour.w * ((out.clip.w - fog_start) / (fog_end - fog_start)), 0.0, 1.0);
        out.fog = vec4<f32>(fog_ring_colour(out.world.xyz, frame.fog_colour.xyz), amount);
    } else {
        out.fog = vec4<f32>(fog_ring_colour(out.world.xyz, frame.fog_colour.xyz), frame.fog_colour.w);
    }
    return out;
}

fn to_linear(c: vec3<f32>) -> vec3<f32> {
    return pow(max(c, vec3<f32>(0.0)), vec3<f32>(2.2));
}

fn to_display(c: vec3<f32>) -> vec3<f32> {
    return pow(max(c, vec3<f32>(0.0)), vec3<f32>(1.0 / 2.2));
}

// Linear up to the knee, then an exponential roll-off towards 1 (as the models').
fn shoulder(c: vec3<f32>) -> vec3<f32> {
    let knee = 0.6;
    let room = 1.0 - knee;
    let over = max(c - vec3<f32>(knee), vec3<f32>(0.0));
    let rolled = vec3<f32>(knee) + room * (vec3<f32>(1.0) - exp(-over / room));
    return select(c, rolled, c > vec3<f32>(knee));
}

// The experimental path, as the models' (model_renderer.cpp): sky ambient
// (less of it the stronger the sun, darker towards the ground), Lambert sun,
// the further lights added, all in linear light (each light's falloff taken
// in display space, as RTS's).
fn lamp_light(light: Light, world: vec4<f32>, n: vec3<f32>, physical: bool) -> vec3<f32> {
    // A photometric lamp (ambient.w, photometric.hpp) is physical always.
    if (physical || light.ambient.w > 0.5) {
        let strength = physical_light(light, world, n);
        if (strength > 0.0 && light.ambient.w > 0.5) {
            return light.ambient.xyz * strength; // photometric: linear already
        }
        if (strength > 0.0) {
            return to_linear(light.diffuse.xyz) * strength;
        }
        return vec3<f32>(0.0);
    }
    let factor = light_factor(light, world, n);
    if (factor > 0.0) {
        return to_linear(light.diffuse.xyz * factor);
    }
    return vec3<f32>(0.0);
}

// The ground's normal bent by its map: the frame from the screen's
// derivatives of the place and the texture coordinates (the terrain has no
// tangents); the map's green up the image (v down in RTS's coordinates).
fn ground_normal(normal: vec3<f32>, world: vec3<f32>, uv: vec2<f32>, mapped: vec3<f32>) -> vec3<f32> {
    return bend_normal(normal, world, uv, mapped, ground.extra.x, ground.extra.z > 0.5);
}

// The same with the map's strength given, and whether there is a map (the
// own tiles' layers blend their maps first, terrain/cdlod).
fn bend_normal(normal: vec3<f32>, world: vec3<f32>, uv: vec2<f32>, mapped: vec3<f32>, strength: f32, has_map: bool) -> vec3<f32> {
    return bend_normal_d(normal, dpdx(world), dpdy(world), dpdx(uv), dpdy(uv), mapped, strength, has_map);
}

// The same from the derivatives taken before (outside uniform control flow).
fn bend_normal_d(normal: vec3<f32>, dp1: vec3<f32>, dp2: vec3<f32>, duv1: vec2<f32>, duv2: vec2<f32>, mapped: vec3<f32>, strength: f32,
                 has_map: bool) -> vec3<f32> {
    let n = normalize(normal);
    if (!has_map) {
        return n;
    }
    let dp2perp = cross(dp2, n);
    let dp1perp = cross(n, dp1);
    let t = dp2perp * duv1.x + dp1perp * duv2.x;
    let b = dp2perp * duv1.y + dp1perp * duv2.y;
    let scale = max(dot(t, t), dot(b, b));
    if (scale <= 1e-20) {
        return n;
    }
    let inverse = inverseSqrt(scale);
    var m = mapped * 2.0 - vec3<f32>(1.0);
    m = vec3<f32>(m.xy * strength, m.z);
    return normalize(t * inverse * m.x - b * inverse * m.y + n * max(m.z, 0.0));
}

fn shade_experimental(input: VertexOut, texel: vec4<f32>, bent: vec3<f32>, orm: vec3<f32>) -> vec4<f32> {
    return shade_material(input, texel, bent, orm, ground.factors, ground.extra);
}

// The experimental path with the material's numbers given (TerrainMaterial's
// factors and extra: the bound ground's, or the own tiles' layers blended).
fn shade_material(input: VertexOut, texel: vec4<f32>, bent: vec3<f32>, orm: vec3<f32>, factors: vec4<f32>, extra: vec4<f32>) -> vec4<f32> {
    var base = to_linear(texel.xyz);
    let sun_colour = to_linear(frame.light_diffuse.xyz);
    let sky_colour = to_linear(frame.light_ambient.xyz);
    var n = bent;
    // The material's own surface, else the ground's (frame.surface).
    var surface_material = frame.surface;
    if (extra.w > 0.5) {
        surface_material = vec4<f32>(clamp(factors.x * orm.y, 0.03, 1.0), clamp(factors.y * orm.z, 0.0, 1.0),
                                     factors.z, factors.w);
    }
    // Wet (common/wet): the bare earth, the roads and the stones drawn on it;
    // its grass hardly.
    if (effects.wet.x > 0.5) {
        let place = wet_place(input.clip);
        if (place.x > 0.0) {
            // The earth soaks it in: a tenth of the gloss.
            let wet = wet_surface(base, surface_material, n, place, -0.8, wet_green(base));
            base = wet.base;
            surface_material = wet.material;
            n = wet.n;
        }
    }
    let occluded = mix(1.0, orm.x, extra.y);
    let to_sun = -normalize(frame.light_direction.xyz);
    let facing = max(dot(n, to_sun), 0.0);
    let sun_strength = clamp(dot(sun_colour, vec3<f32>(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    // The sun's shadow and the ambient occlusion (SceneEffects).
    let shadow = effects_shadow(input.world.xyz, n, input.clip) * effects_ray_sun_tint(input.clip);
    let ambient = sky_colour * (1.0 - 0.65 * sun_strength) * mix(0.55, 1.0, n.y * 0.5 + 0.5)
        * mix(1.0, frame.shading.x, 1.0 - sun_strength) * effects_sky_occlusion(input.clip) * occluded;
    // Physically based light (frame.shading.w, frame_pbr(); PBR stage 1):
    // the sun and the lamps by the BRDF (shaders/common/pbr.wgsl), the ground as
    // frame.surface makes it (terrain_surface_material: as yet Lambert
    // alone); the sky light Lambert on the albedo.
    let pbr = frame.shading.w > 0.5;
    let surface = pbr_surface(base, n, normalize(effects.eye.xyz - input.world.xyz), surface_material);
    let reflects = surface_material.w > 0.0;
    // The sky's own light (PBR stage 2, as the models'): Lambert by the
    // sky's SH9, at least the environment's at night, near the eye as open
    // as the sky round it; the reflection by the split sum.
    let sky_light = pbr && effects.sky_light.x > 0.5;
    let night_light = sky_colour * frame.shading.x * (1.0 - sun_strength);
    let openness = effects_sky_openness(input.world.xyz);
    var lamps = vec3<f32>(0.0);
    var lamps_out = vec3<f32>(0.0); // PBR: what the lamps send to the eye
    let physical = frame.fog_distance.w > 0.5; // physical_light_falloff()
    if (effects.flags.x != 0u) {
        let cluster = effects_cluster(input.clip, input.world.xyz);
        let count = min(min(cluster_counts[cluster], effects.clusters.w), 64u);
        let first = cluster * effects.clusters.w;
        for (var i = 0u; i < count; i = i + 1u) {
            let index = cluster_lights[first + i];
            if (light_misses(scene_lights[index].position, scene_lights[index].opening, scene_lights[index].direction,
                             scene_lights[index].ahead, input.world.xyz)) { continue; }
            let light = lamp_light(scene_lights[index], input.world, n, physical);
            if (any(light > vec3<f32>(0.0))) {
                let lit = light * effects_lamp_shadow(index, input.world.xyz, n, input.clip) * effects_lamp_by_day(scene_lights[index]);
                lamps = lamps + lit;
                if (pbr) {
                    let way = pbr_lamp_way(scene_lights[index], input.world);
                    let rts_shape = !physical && scene_lights[index].ambient.w <= 0.5;
                    lamps_out = lamps_out
                        + pbr_lit_share(surface, way, lit, pbr_lamp_share(scene_lights[index], n, way, rts_shape), reflects);
                }
            }
        }
    } else {
        let lights = ring_count(input.ring);
        for (var i = 0; i < lights; i = i + 1) {
            let ring_light = frame.lights[input.ring * 9u + u32(i)];
            let light = lamp_light(ring_light, input.world, n, physical);
            if (any(light > vec3<f32>(0.0))) {
                let lit = light * effects_lamp_shadow_of(ring_light, input.world.xyz, n, input.clip) * effects_lamp_by_day(ring_light);
                lamps = lamps + lit;
                if (pbr) {
                    let way = pbr_lamp_way(ring_light, input.world);
                    let rts_shape = !physical && ring_light.ambient.w <= 0.5;
                    lamps_out = lamps_out + pbr_lit_share(surface, way, lit, pbr_lamp_share(ring_light, n, way, rts_shape), reflects);
                }
            }
        }
    }
    // Weaker by day: each by effects_lamp_by_day.
    // The light thrown back by rays (effects/ray_sky, effects_bounce): the
    // lamps', the sun's and the sky's light on what the rays meet; below the
    // sky's where the ground they meet is darker than its probe's, never
    // below none.
    let ray_thrown = effects_bounce(input.clip);
    var colour = base * (max(ambient + ray_thrown, vec3<f32>(0.0)) + sun_colour * facing * shadow + lamps);
    if (pbr) {
        var sky_ambient = ambient;
        var sky = PbrSkyReflection(vec3<f32>(0.0), vec3<f32>(0.0));
        if (sky_light) {
            let occlusion = effects_sky_occlusion_facing(input.clip, n) * occluded;
            sky_ambient = max(effects_sky_light(n), night_light * mix(0.55, 1.0, n.y * 0.5 + 0.5)) * openness * occlusion;
            if (reflects) {
                sky = pbr_sky_reflection(surface, effects_sky_occlusion(input.clip) * occluded, night_light);
                sky.light = sky.light * openness;
            }
        }
        colour = surface.diffuse * max(sky_ambient + ray_thrown, vec3<f32>(0.0)) * (vec3<f32>(1.0) - sky.taken) + sky.light
            + pbr_lit(surface, to_sun, sun_colour * facing * shadow, reflects)
            + lamps_out * pow(1.0 + effects.wet.y * pow(dot(lamps_out, lamps_out), 2.0), -0.2); // held back in water, as the models'
    }
    if (effects.flags.z != 0u) {
        colour = effects_aerial(colour, input.world.xyz);
    }
    if (effects.flags.y == 2u) {
        // The occlusion itself (--effects show-ao), shown alike in either encoding.
        let ao = vec3<f32>(effects_sky_occlusion(input.clip));
        return vec4<f32>(select(ao, pow(ao, vec3<f32>(2.2)), frame.shading.z > 0.5), texel.w);
    }
    // The linear HDR frame (frame_encoding()): the light as computed.
    if (frame.shading.z > 0.5) {
        var light = max(colour, vec3<f32>(0.0));
        if (effects.flags.z == 0u && input.fog.w > 0.0) {
            light = mix(light, to_linear(input.fog.xyz), input.fog.w);
        }
        return vec4<f32>(light, texel.w);
    }
    var display = to_display(select(shoulder(colour), max(colour, vec3<f32>(0.0)), hdr_output));
    if (effects.flags.z == 0u && input.fog.w > 0.0) {
        display = mix(display, input.fog.xyz, input.fog.w);
    }
    return vec4<f32>(display, texel.w);
}

@fragment
fn fs_main(input: VertexOut) -> @location(0) vec4<f32> {
    // The texture LOD bias: 0 but in the benchmark's "without texturing".
    let bias = frame.shading.y;
    let texel = textureSampleBias(base_texture, terrain_sampler, input.uv, bias)
        * textureSampleBias(micro_texture, terrain_sampler, input.uv * 16.0, bias) * 2.0;
    // Debug view 1 (the base colour; the benchmark's simple pixel shader):
    // the maps not read, no light.
    if (experimental && effects.views.x > 0.5 && effects.views.x < 1.5) {
        if (texel.w <= 0.0) {
            return vec4<f32>(0.0);
        }
        let shown = clamp(texel.xyz, vec3<f32>(0.0), vec3<f32>(1.0));
        return vec4<f32>(select(shown, pow(shown, vec3<f32>(2.2)), frame.shading.z > 0.5), texel.w);
    }
    // The material's maps (sampled here, in uniform control flow).
    let mapped = textureSampleBias(normal_texture, terrain_sampler, input.uv, bias).xyz;
    let orm = textureSampleBias(orm_texture, terrain_sampler, input.uv, bias).xyz;
    let bent = ground_normal(input.normal, input.world.xyz, input.uv, mapped);
    if (experimental) {
        return ground_experimental(input, texel, bent, orm, ground.factors, ground.extra);
    }
    return ground_rts(input, texel);
}

// The experimental path's ground with its debug views (fs_main, the own
// tiles' fs_cdlod).
fn ground_experimental(input: VertexOut, texel: vec4<f32>, bent: vec3<f32>, orm: vec3<f32>, factors: vec4<f32>, extra: vec4<f32>) -> vec4<f32> {
    if (texel.w <= 0.0) {
        return vec4<f32>(0.0);
    }
    if (effects.views.x > 6.5 && effects.views.x < 9.5) {
        // Debug views of the shadows by rays (common/ray_shadow).
        let shown = clamp(effects_ray_debug(u32(effects.views.x + 0.5) - 7u, input.clip), vec3<f32>(0.0), vec3<f32>(1.0));
        return vec4<f32>(select(shown, pow(shown, vec3<f32>(2.2)), frame.shading.z > 0.5), texel.w);
    }
    // Debug view 14 (the reflections by rays): the ground traces none.
    if (effects.views.x > 13.5) {
        return vec4<f32>(0.02, 0.0, 0.02, texel.w);
    }
    // Debug view 10 (the editor's "lighting only"): a mid grey ground.
    if (effects.views.x > 9.5) {
        return shade_material(input, vec4<f32>(vec3<f32>(0.46), texel.w), bent, orm, factors, extra);
    }
    return shade_material(input, texel, bent, orm, factors, extra);
}

// RTS's path: the vertices' light, the further lights the strongest, fog.
fn ground_rts(input: VertexOut, texel: vec4<f32>) -> vec4<f32> {
    var color = vec4<f32>(0.0);
    if (texel.w > 0.0) {
        // The further lights as RTS adds them to models: the strongest wins.
        var light_colour = vec4<f32>(0.0);
        let normal = normalize(input.normal);
        let lights = ring_count(input.ring);
        for (var i = 0; i < lights; i = i + 1) {
            let light = frame.lights[input.ring * 9u + u32(i)];
            let factor = light_factor(light, input.world, normal);
            if (factor < 0.0) { continue; }
            light_colour = max(light_colour, light.diffuse * factor);
        }
        color = texel * max(input.colour, light_colour);
        if (input.fog.w > 0.0) {
            color = vec4<f32>(((1.0 - input.fog.w) * color + input.fog.w * input.fog).xyz, color.w);
        }
    }
    // A linear frame: RTS's display colour as linear light.
    if (frame.shading.z > 0.5) {
        color = vec4<f32>(pow(max(color.xyz, vec3<f32>(0.0)), vec3<f32>(2.2)), color.w);
    }
    return color;
}
