// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Each cluster (a screen tile between two depths, as a view-space box) gets
// the lights whose spheres reach it and, a cone's (headlights, searchlights,
// lamps shining down), whose cone does: the brightest there, at most
// `clusters.w` (the setting, 4..64), by each light's light at the cluster's
// nearest point. Until 2026-11-17 the sphere alone: a cone's sphere is its
// whole reach round the lamp, so a headlight's 100 m came into every cluster
// near the train, and every pixel there tried it (the night's main pass,
// testers). Until 2026-12-04 the nearest to the eye first: a station's
// floodlights (reach 150-300 m) filled every cluster with 64, the far ones
// with lamps far from them (testers: 101 ms on an RX 580). Until 2026-12-25
// one box and one sphere round a whole cluster: lamps that reach no point of
// it took places on its list, and under a station's floodlights lamps that
// do were left out by the setting's limit, their light missing.
@group(0) @binding(0) var<uniform> effects: Effects;
// Four per light, view space: its sphere (centre, radius: the lamp and its
// reach); its cone's apex and reach from it (w < 0: no cone, the sphere
// alone); its axis and the tangent of its half angle; what it is weighed by
// (light_weight_params: the reference distance, the reach, its brightness,
// the fall-off).
@group(0) @binding(1) var<storage, read> spheres: array<vec4<f32>>;
@group(0) @binding(2) var<storage, read_write> counts: array<u32>;
@group(0) @binding(3) var<storage, read_write> indices: array<u32>;

// The lights kept so far, brightest first.
var<private> kept_light: array<u32, 64>;
var<private> kept_weight: array<f32, 64>;

// A light's light `distance` m from the lamp, as light_shapes.wgsl falls it
// off (its cone's edge left out): 0 RTS's, linear past the reference, in
// display space; 1 physical, the inverse square from the reference, at most
// 8 times; 2 photometric, the inverse square from 1 m. A floor, so a light
// whose shape reaches past its reach (a sphere's sides) still gets a place.
fn light_weight(p: vec4<f32>, distance: f32) -> f32 {
    let reference = p.x;
    let reach = p.y;
    let window = clamp(1.0 - pow(min(distance / reach, 1.0), 4.0), 0.0, 1.0);
    var lit = 0.0;
    if (p.w > 1.5) {
        lit = p.z / max(distance * distance, 0.01) * window * window;
    } else if (p.w > 0.5) {
        lit = p.z * min(reference * reference / max(distance * distance, 1e-6), 8.0) * window * window;
    } else {
        let f = clamp(1.0 - max(distance - reference, 0.0) / max(reach - reference, 1e-3), 0.0, 1.0);
        lit = pow(p.z * f, 2.2);
    }
    return max(lit, 1e-9);
}

// A cluster is tried in this many parts by depth (assign).
const parts: u32 = 4u;

@compute @workgroup_size(64)
fn assign(@builtin(global_invocation_id) id: vec3<u32>) {
    let grid = effects.clusters;
    let total = grid.x * grid.y * grid.z;
    let cluster = id.x;
    if (cluster >= total) { return; }
    let x = cluster % grid.x;
    let y = (cluster / grid.x) % grid.y;
    let z = cluster / (grid.x * grid.y);
    let near = exp((f32(z) - effects.cluster_params.w) / effects.cluster_params.z);
    let far = exp((f32(z + 1u) - effects.cluster_params.w) / effects.cluster_params.z);
    let x0 = min(f32(x) * effects.cluster_params.x * effects.screen.z, 1.0) * 2.0 - 1.0;
    let x1 = min(f32(x + 1u) * effects.cluster_params.x * effects.screen.z, 1.0) * 2.0 - 1.0;
    let y0 = 1.0 - min(f32(y + 1u) * effects.cluster_params.y * effects.screen.w, 1.0) * 2.0;
    let y1 = 1.0 - min(f32(y) * effects.cluster_params.y * effects.screen.w, 1.0) * 2.0;
    let tx = effects.ao.z * effects.ao.w;
    let ty = effects.ao.z;
    let xs = vec4<f32>(x0 * near, x1 * near, x0 * far, x1 * far) * tx;
    let ys = vec4<f32>(y0 * near, y1 * near, y0 * far, y1 * far) * ty;
    let lo = vec3<f32>(min(min(xs.x, xs.y), min(xs.z, xs.w)), min(min(ys.x, ys.y), min(ys.z, ys.w)), -far);
    let hi = vec3<f32>(max(max(xs.x, xs.y), max(xs.z, xs.w)), max(max(ys.x, ys.y), max(ys.z, ys.w)), -near);
    // The cluster in parts by depth: a tile off the view's middle runs
    // sideways with the depth, so one box round the whole slice is several
    // times as wide as the tile.
    var part_lo: array<vec3<f32>, parts>;
    var part_hi: array<vec3<f32>, parts>;
    for (var p = 0u; p < parts; p = p + 1u) {
        let a = mix(near, far, f32(p) / f32(parts));
        let b = mix(near, far, f32(p + 1u) / f32(parts));
        let px = vec4<f32>(x0 * a, x1 * a, x0 * b, x1 * b) * tx;
        let py = vec4<f32>(y0 * a, y1 * a, y0 * b, y1 * b) * ty;
        part_lo[p] = vec3<f32>(min(min(px.x, px.y), min(px.z, px.w)), min(min(py.x, py.y), min(py.z, py.w)), -b);
        part_hi[p] = vec3<f32>(max(max(px.x, px.y), max(px.z, px.w)), max(max(py.x, py.y), max(py.z, py.w)), -a);
    }
    var count = 0u;
    let cap = min(grid.w, 64u);
    let base = cluster * grid.w;
    for (var i = 0u; i < min(effects.flags.w, 512u); i = i + 1u) {
        let s = spheres[4u * i];
        let closest = clamp(s.xyz, lo, hi);
        let d = closest - s.xyz;
        if (dot(d, d) > s.w * s.w) { continue; }
        let apex = spheres[4u * i + 1u];
        let cone = spheres[4u * i + 2u];
        let cos_half = inverseSqrt(1.0 + cone.w * cone.w);
        var reached = false;
        for (var p = 0u; p < parts; p = p + 1u) {
            let off = clamp(s.xyz, part_lo[p], part_hi[p]) - s.xyz;
            if (dot(off, off) > s.w * s.w) { continue; }
            if (apex.w >= 0.0) {
                // The part's bounding sphere against the cone (Wronski, "Cull
                // that cone!"): its centre's distance to the cone's side, past
                // its reach, or behind its apex.
                let bound = 0.5 * length(part_hi[p] - part_lo[p]);
                let v = 0.5 * (part_lo[p] + part_hi[p]) - apex.xyz;
                let along = dot(v, cone.xyz);
                let side = sqrt(max(dot(v, v) - along * along, 0.0));
                if (side * cos_half - along * cone.w * cos_half > bound || along > apex.w + bound || along < -bound) { continue; }
            }
            reached = true;
            break;
        }
        if (!reached) { continue; }
        let weight = light_weight(spheres[4u * i + 3u], length(d));
        if (count == cap && weight <= kept_weight[cap - 1u]) { continue; }
        // In by its weight; full, the dimmest gives way.
        var k = select(count, cap - 1u, count == cap);
        for (var moved = 0u; moved < 64u; moved = moved + 1u) {
            if (k == 0u || kept_weight[k - 1u] >= weight) { break; }
            kept_light[k] = kept_light[k - 1u];
            kept_weight[k] = kept_weight[k - 1u];
            k = k - 1u;
        }
        kept_light[k] = i;
        kept_weight[k] = weight;
        if (count < cap) { count = count + 1u; }
    }
    for (var k = 0u; k < min(count, 64u); k = k + 1u) { indices[base + k] = kept_light[k]; }
    counts[cluster] = count;
}
