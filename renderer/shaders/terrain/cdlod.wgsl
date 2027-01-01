// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openRTS's own terrain tiles, the colour pass (renderer/src/terrain_cdlod.hpp;
// docs/editor.md 3.2). After terrain/terrain and terrain/cdlod_heights (in
// group 3): group 0 the MSTS patch's material drawn (a converted tile's
// patch layer; a plain one where there is none), group 1 the tile's draw
// (offset.w unused; uv_rect.xyz the eye in the render space), group 2 the
// effects. The painted layers over the patches by their weights.

struct CdlodPatch {
    uv: vec4<f32>,   // u0, v0, du_dx, du_dz (MSTS's patch: 16 units a side)
    more: vec4<f32>, // dv_dx, dv_dz
};

// A material of the palette (three layers of cdlod_palette from 3 * its
// index: base colour with its height map in alpha, normal map, ORM).
struct CdlodLayer {
    factors: vec4<f32>, // roughness, metallic, a dielectric's F0, specular
    extra: vec4<f32>,   // normal strength, occlusion strength, 1 a normal map, 1 (a material file)
    relief: vec4<f32>,  // x: metres of its height map's whole range, y: 1 it has one
};

// The levels' debug view (--terrain-lod): a colour a level (2 m red,
// 4 m yellow, 8 m green, 16 m cyan, 32 m blue) blending into the next by
// the morph, the grid's cells outlined.
override lod_view: bool = false;

// A tile with holes: their cells discarded (a pipeline of its own: a
// discard anywhere in the shader costs the depth test before it).
override holes: bool = true;

@group(3) @binding(3) var<storage, read> cdlod_patches: array<CdlodPatch>;
@group(3) @binding(5) var cdlod_splat: texture_2d_array<f32>;
@group(3) @binding(6) var cdlod_palette: texture_2d_array<f32>;
@group(3) @binding(7) var<storage, read> cdlod_layers: array<CdlodLayer>;
@group(3) @binding(8) var cdlod_clamp: sampler;

// Layer i's weight here (0 where its palette entry is missing).
fn cdlod_layer_weight(slot: u32, i: u32, low: vec4<f32>, high: vec4<f32>) -> f32 {
    let entry = cdlod_tiles[slot].palette[i / 4u][i % 4u];
    let w = select(low[i % 4u], high[i % 4u], i >= 4u);
    return select(0.0, w, entry >= 0 && w > 0.0);
}

// A layer's relief (m) from its height map's texel.
fn cdlod_relief(entry: u32, alpha: f32) -> f32 {
    let layer = cdlod_layers[entry];
    return select(0.0, alpha * layer.relief.x, layer.relief.y > 0.5);
}

struct CdlodOut {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) colour: vec4<f32>,
    @location(2) fog: vec4<f32>,
    @location(3) world: vec4<f32>,
    @location(4) normal: vec3<f32>,
    @location(5) @interpolate(flat) ring: u32,
    @location(6) @interpolate(flat) slot: u32,
    @location(7) local: vec2<f32>, // the tile's space: x east, z north
    @location(8) @interpolate(flat) step: u32,
    @location(9) morph: f32,
};

@vertex
fn vs_cdlod(@location(0) grid: vec2<f32>, @builtin(instance_index) instance: u32) -> CdlodOut {
    let node = cdlod_nodes[instance];
    let place = cdlod_place(grid, node, draw.uv_rect.xyz - draw.offset.xyz);
    var out: CdlodOut;
    out.ring = min(node.ring, 9u);
    out.slot = node.slot;
    out.clip = draw.mvp * vec4<f32>(place.local, 1.0);
    out.world = vec4<f32>(place.local + draw.offset.xyz, 1.0);
    out.normal = place.normal;
    out.local = place.local.xz;
    out.step = node.step;
    out.morph = place.morph;
    // MSTS's patch's texture coordinates: j east, i south, 16 to its side.
    let pps = cdlod_tiles[node.slot].patches_per_side;
    if (node.patch_index != 0xFFFFFFFFu && pps > 0u) {
        let p = cdlod_patches[node.slot * 256u + node.patch_index];
        let size = 1024 / i32(pps);
        let pc = i32(node.patch_index % pps);
        let pr = i32(node.patch_index / pps);
        let j = f32(place.column - pc * size) * 16.0 / f32(size);
        let i = f32(place.row - pr * size) * 16.0 / f32(size);
        out.uv = vec2<f32>(p.uv.x + p.uv.z * j + p.uv.w * i, p.uv.y + p.more.x * j + p.more.y * i);
    }
    // RTS's light at the vertex and the fog, as vs_main.
    let n = normalize(place.normal);
    let factor = clamp(-dot(n, frame.light_direction.xyz) * 2.0, 0.0, 1.0);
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

@fragment
fn fs_cdlod(input: CdlodOut) -> @location(0) vec4<f32> {
    let slot = input.slot;
    // MSTS's patch (group 0) and the derivatives, in uniform control flow;
    // the texture LOD bias 0 but in the benchmark's "without texturing".
    let bias = frame.shading.y;
    let grad_scale = exp2(bias);
    let patch_texel = textureSampleBias(base_texture, terrain_sampler, input.uv, bias)
        * textureSampleBias(micro_texture, terrain_sampler, input.uv * 16.0, bias) * 2.0;
    // Debug view 1 (the base colour; the benchmark's simple pixel shader):
    // the patch's colour, no layers, maps or light.
    if (experimental && effects.views.x > 0.5 && effects.views.x < 1.5) {
        if (holes && cdlod_hole(slot, input.local)) {
            discard;
        }
        let shown = clamp(patch_texel.xyz, vec3<f32>(0.0), vec3<f32>(1.0));
        return vec4<f32>(select(shown, pow(shown, vec3<f32>(2.2)), frame.shading.z > 0.5), 1.0);
    }
    let patch_mapped = textureSampleBias(normal_texture, terrain_sampler, input.uv, bias).xyz;
    let patch_orm = textureSampleBias(orm_texture, terrain_sampler, input.uv, bias).xyz;
    let patch_bent = ground_normal(input.normal, input.world.xyz, input.uv, patch_mapped);
    // The layers' coordinates: metres east and south (images down the
    // south), a layer's divided by its tiling.
    let planar = vec2<f32>(input.local.x, -input.local.y);
    let dp1 = dpdx(input.world.xyz);
    let dp2 = dpdy(input.world.xyz);
    let duv1 = dpdx(planar);
    // The levels' debug view's cells (before anything not uniform).
    let lod_cell = (input.local + vec2<f32>(1024.0)) / (2.0 * f32(input.step));
    let lod_width = max(fwidth(lod_cell), vec2<f32>(1e-5));
    let duv2 = dpdy(planar);

    // The painted layers (a converted tile has none, only its patches): the
    // weights from the tile's maps (a cell a texel), else layer 0 all over.
    // With height blending a layer's surface is its relief raised by its
    // weight (a whole weight the greatest relief); the layers within
    // `sharpen` m of the highest show, each by its weight. No arrays (kept
    // in memory, not registers, they cost the pass a millisecond): a
    // layer's weight worked out where it is needed, its base sampled again.
    let count = min(cdlod_tiles[slot].layer_count, 8u);
    var colour = vec3<f32>(0.0);
    var mapped = vec3<f32>(0.0);
    var orm = vec3<f32>(0.0);
    var factors = vec4<f32>(0.0);
    var extra = vec4<f32>(0.0);
    var total = 0.0;
    var raw_total = 0.0;
    if (count > 0u) {
        var low = vec4<f32>(1.0, 0.0, 0.0, 0.0);
        var high = vec4<f32>(0.0);
        let weights = cdlod_tiles[slot].weights;
        if (weights >= 0) {
            let at = vec2<f32>((input.local.x + 1024.0) / 2048.0, (1024.0 - input.local.y) / 2048.0);
            low = textureSampleLevel(cdlod_splat, cdlod_clamp, at, weights, 0.0);
            high = textureSampleLevel(cdlod_splat, cdlod_clamp, at, weights + 1, 0.0);
        }
        var relief_range = 0.0;
        var sharpen = 0.0;
        for (var i = 0u; i < count; i = i + 1u) {
            let wi = cdlod_layer_weight(slot, i, low, high);
            if (wi > 0.0) {
                let entry = cdlod_tiles[slot].palette[i / 4u][i % 4u];
                relief_range = max(relief_range, cdlod_layers[u32(entry)].relief.x);
                sharpen = max(sharpen, cdlod_tiles[slot].blend[i / 4u][i % 4u]);
                raw_total = raw_total + wi;
            }
        }
        // The highest surface, for height blending.
        var highest = -1e9;
        if (sharpen > 0.0) {
            for (var i = 0u; i < count; i = i + 1u) {
                let wi = cdlod_layer_weight(slot, i, low, high);
                if (wi > 0.0) {
                    let entry = cdlod_tiles[slot].palette[i / 4u][i % 4u];
                    let tiling = max(cdlod_tiles[slot].tiling[i / 4u][i % 4u], 0.01);
                    let base = textureSampleGrad(cdlod_palette, terrain_sampler, planar / tiling, entry * 3, duv1 * grad_scale / tiling, duv2 * grad_scale / tiling);
                    highest = max(highest, cdlod_relief(u32(entry), base.w) + wi * relief_range);
                }
            }
        }
        for (var i = 0u; i < count; i = i + 1u) {
            let wi = cdlod_layer_weight(slot, i, low, high);
            if (wi > 0.0) {
                let entry = cdlod_tiles[slot].palette[i / 4u][i % 4u];
                let tiling = max(cdlod_tiles[slot].tiling[i / 4u][i % 4u], 0.01);
                let layer = cdlod_layers[u32(entry)];
                let base = textureSampleGrad(cdlod_palette, terrain_sampler, planar / tiling, entry * 3, duv1 * grad_scale / tiling, duv2 * grad_scale / tiling);
                var weight = wi;
                if (sharpen > 0.0) {
                    weight = wi * max(cdlod_relief(u32(entry), base.w) + wi * relief_range - highest + sharpen, 0.0);
                }
                if (weight > 0.0) {
                    let n = textureSampleGrad(cdlod_palette, terrain_sampler, planar / tiling, entry * 3 + 1, duv1 * grad_scale / tiling, duv2 * grad_scale / tiling).xyz;
                    let o = textureSampleGrad(cdlod_palette, terrain_sampler, planar / tiling, entry * 3 + 2, duv1 * grad_scale / tiling, duv2 * grad_scale / tiling).xyz;
                    var m = n * 2.0 - vec3<f32>(1.0);
                    m = vec3<f32>(m.xy * select(0.0, layer.extra.x, layer.extra.z > 0.5), m.z);
                    colour = colour + base.xyz * weight;
                    mapped = mapped + m * weight;
                    orm = orm + o * weight;
                    factors = factors + layer.factors * weight;
                    extra = extra + layer.extra * weight;
                    total = total + weight;
                }
            }
        }
        if (total > 0.0) {
            let share = 1.0 / total;
            colour = colour * share;
            mapped = mapped * share;
            orm = orm * share;
            factors = factors * share;
            extra = extra * share;
        }
    }
    let layer_bent = bend_normal_d(input.normal, dp1, dp2, duv1, duv2, mapped * 0.5 + vec3<f32>(0.5), 1.0, total > 0.0);

    // The layers over MSTS's patches by how much they cover; without
    // patches the layers alone (grey with neither).
    var cover = 1.0;
    if (cdlod_tiles[slot].patches_per_side > 0u) {
        cover = clamp(raw_total, 0.0, 1.0);
    } else if (total <= 0.0) {
        colour = vec3<f32>(0.35);
        orm = vec3<f32>(1.0);
        factors = vec4<f32>(1.0, 0.0, 0.04, 0.0);
        extra = vec4<f32>(0.0);
    }
    let texel = vec4<f32>(mix(patch_texel.xyz, colour, cover), 1.0);
    let bent = normalize(mix(patch_bent, layer_bent, cover));
    let surface_orm = mix(patch_orm, orm, cover);
    let surface_factors = mix(ground.factors, factors, cover);
    let surface_extra = mix(ground.extra, extra, cover);
    if (holes && cdlod_hole(slot, input.local)) {
        discard;
    }
    if (lod_view) {
        let palette = array<vec3<f32>, 6>(vec3<f32>(0.9, 0.15, 0.1), vec3<f32>(0.95, 0.8, 0.1), vec3<f32>(0.2, 0.8, 0.2),
                                          vec3<f32>(0.1, 0.75, 0.85), vec3<f32>(0.2, 0.3, 0.95), vec3<f32>(0.2, 0.3, 0.95));
        let level = min(firstTrailingBit(input.step), 4u);
        var shown = mix(palette[level], palette[level + 1u], clamp(input.morph, 0.0, 1.0));
        // The cells' edges (a grid step is 2 m times the step).
        let to_edge = min(fract(lod_cell), vec2<f32>(1.0) - fract(lod_cell)) / lod_width;
        shown = shown * mix(0.35, 1.0, clamp(min(to_edge.x, to_edge.y), 0.0, 1.0));
        let lit = shown * (0.55 + 0.45 * clamp(dot(normalize(input.normal), vec3<f32>(0.3, 0.9, 0.3)), 0.0, 1.0));
        return vec4<f32>(select(lit, pow(lit, vec3<f32>(2.2)), experimental), 1.0);
    }

    var as_ground: VertexOut;
    as_ground.clip = input.clip;
    as_ground.uv = input.uv;
    as_ground.colour = input.colour;
    as_ground.fog = input.fog;
    as_ground.world = input.world;
    as_ground.normal = bent;
    as_ground.ring = input.ring;
    if (experimental) {
        return ground_experimental(as_ground, texel, bent, surface_orm, surface_factors, surface_extra);
    }
    as_ground.normal = input.normal;
    return ground_rts(as_ground, texel);
}
