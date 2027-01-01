// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The surface a ray meets (2026-12-08; docs/ray-tracing.md, "The surface a
// ray meets"): its triangle's normal and its material, by its entry in the
// cut-outs' table (effects/ray_common, ray_scene.hpp's entry_words):
// - the normals one a triangle, packed (octahedral), in its BLAS's own space,
//   turned into the world by its instance as the ray met it (a car moving,
//   a part turning: the TLAS's own transform);
// - the materials one a draw (a terrain tile's: one a patch, its triangles
//   in a row): the albedo and the light given of its own, linear, as the
//   main pass draws them before the exposure (the drawn texture's mean, its
//   holes left out, times its base colour; an unlit one's colour its own
//   light).
// Nothing of the geometry is kept twice: the BLAS has the vertices; the
// rays read a normal a triangle (4 bytes) and a material a draw (16).

@group(0) @binding(17) var<storage, read> hit_normals: array<u32>;
@group(0) @binding(18) var<storage, read> hit_materials: array<vec4<u32>>;

struct RaySurface {
    // x 1: its normal known; y 1: its material known.
    known: vec2<u32>,
    // Facing the way the ray came from (either side of a triangle); not
    // known: the way back.
    normal: vec3<f32>,
    albedo: vec3<f32>,
    emission: vec3<f32>,
};

fn hit_unpack_normal(v: u32) -> vec3<f32> {
    let e = unpack2x16snorm(v);
    var n = vec3<f32>(e, 1.0 - abs(e.x) - abs(e.y));
    let t = max(-n.z, 0.0);
    n.x = n.x + select(t, -t, n.x >= 0.0);
    n.y = n.y + select(t, -t, n.y >= 0.0);
    return n;
}

// What `meets` (ray_meets, a ray going `towards`) met: its surface.
fn ray_surface(meets: RayMeets, towards: vec3<f32>) -> RaySurface {
    var surface = RaySurface(vec2<u32>(0u), -towards, vec3<f32>(0.0), vec3<f32>(0.0));
    // Not read (`nohit` in --effects, SceneEffectSettings::ray_hit_surfaces).
    if ((effects.cache.w & 2u) != 0u) { return surface; }
    if (meets.at < 0.0 || meets.entry >= arrayLength(&cut_out_table)) { return surface; }
    let hit = cut_out_table[meets.entry].hit;
    if (hit.x != 0xFFFFFFFFu && hit.x + meets.primitive < arrayLength(&hit_normals)) {
        // The world from its own space: a normal by the inverse transpose,
        // the world-to-object's transpose (v * m is transpose(m) * v).
        let m = meets.to_object;
        let n = hit_unpack_normal(hit_normals[hit.x + meets.primitive]) * mat3x3<f32>(m[0], m[1], m[2]);
        let length2 = dot(n, n);
        if (length2 > 1e-12) {
            let unit = n * inverseSqrt(length2);
            surface.normal = select(unit, -unit, dot(unit, towards) > 0.0);
            surface.known.x = 1u;
        }
    }
    if (hit.y != 0xFFFFFFFFu) {
        let index = hit.y + select(0u, meets.primitive / max(hit.z, 1u), hit.z > 0u);
        if (index < arrayLength(&hit_materials)) {
            let packed = hit_materials[index];
            if ((packed.w & 1u) != 0u) {
                let a = unpack2x16float(packed.x);
                let b = unpack2x16float(packed.y);
                let c = unpack2x16float(packed.z);
                surface.albedo = vec3<f32>(a.x, a.y, b.x);
                surface.emission = vec3<f32>(b.y, c.x, c.y);
                surface.known.y = 1u;
            }
        }
    }
    return surface;
}

// The light an unlit surface gives (a lit window at night, a FullBright
// sign): its own and nothing else, known without its light seen or worked
// out; a = 1 then, else 0.
fn ray_surface_own_light(surface: RaySurface) -> vec4<f32> {
    let luma = vec3<f32>(0.2126, 0.7152, 0.0722);
    if (surface.known.y == 1u && dot(surface.albedo, luma) <= 0.0 && dot(surface.emission, luma) > 0.0) {
        return vec4<f32>(surface.emission, 1.0);
    }
    return vec4<f32>(0.0);
}
