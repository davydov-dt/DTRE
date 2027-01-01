// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openRTS's own terrain tiles (renderer/src/terrain_cdlod.hpp; docs/editor.md
// 3.2): their heights, a tile a layer of an R16Uint array, the nodes the
// selection drew and the vertices' morph. Shared by the colour pass
// (terrain/cdlod) and the depth passes (terrain/cdlod_depth); CDLOD_GROUP is
// their group's number, put in when the module is made.

struct CdlodTile {
    floor: f32,                // metres: a sample of 0
    step: f32,                 // metres a unit
    holes: i32,                // its first word in cdlod_holes; -1: none
    weights: i32,              // its first layer (of two) in cdlod_splat; -1: layer 0 all over
    neighbours: array<i32, 9>, // slots: rows north to south, columns west to east, 4 itself; -1: none
    layer_count: u32,
    normal_cells: u32,         // the normals' least step (cells): a converted tile's 4 (its heights were 8 m)
    patches_per_side: u32,     // MSTS's patches under the layers (16), 0: none
    palette: array<vec4<i32>, 2>, // the layers' materials in the palette, -1: none
    tiling: array<vec4<f32>, 2>,  // metres a repeat
    blend: array<vec4<f32>, 2>,   // height blending (m), 0: by the weights alone
};

struct CdlodNode {
    column: u32,     // the node's first cell (2 m) in the tile
    row: u32,
    step: u32,       // cells a grid step (2^level)
    slot: u32,
    morph_start: f32,
    morph_end: f32,
    patch_index: u32, // MSTS's patch drawn (its texture coordinates), 0xFFFFFFFF none
    ring: u32,        // the further lights' ring
};

@group(CDLOD_GROUP) @binding(0) var cdlod_heights: texture_2d_array<u32>;
@group(CDLOD_GROUP) @binding(1) var<storage, read> cdlod_tiles: array<CdlodTile>;
@group(CDLOD_GROUP) @binding(2) var<storage, read> cdlod_nodes: array<CdlodNode>;
@group(CDLOD_GROUP) @binding(4) var<storage, read> cdlod_holes: array<u32>;

// Sample (row, column) of a tile, past its edges its neighbours' (a
// missing one: the nearest of its own).
fn cdlod_height(slot: u32, row: i32, column: i32) -> f32 {
    var s = slot;
    var r = row;
    var c = column;
    var dx = 1;
    var dz = 1;
    if (c < 0) {
        dx = 0;
        c = c + 1024;
    } else if (c > 1024) {
        dx = 2;
        c = c - 1024;
    }
    if (r < 0) {
        dz = 0;
        r = r + 1024;
    } else if (r > 1024) {
        dz = 2;
        r = r - 1024;
    }
    if (dx != 1 || dz != 1) {
        let n = cdlod_tiles[slot].neighbours[dz * 3 + dx];
        if (n < 0) {
            r = clamp(row, 0, 1024);
            c = clamp(column, 0, 1024);
        } else {
            s = u32(n);
        }
    }
    let v = textureLoad(cdlod_heights, vec2<i32>(c, r), i32(s), 0).r;
    return cdlod_tiles[s].floor + cdlod_tiles[s].step * f32(v);
}

// The normal at a sample by the heights `cells` either way (x east, z north).
fn cdlod_normal(slot: u32, row: i32, column: i32, cells: i32) -> vec3<f32> {
    let span = f32(cells) * 4.0;
    let dh_dx = (cdlod_height(slot, row, column + cells) - cdlod_height(slot, row, column - cells)) / span;
    let dh_dz = (cdlod_height(slot, row - cells, column) - cdlod_height(slot, row + cells, column)) / span;
    return normalize(vec3<f32>(-dh_dx, 1.0, -dh_dz));
}

struct CdlodPlace {
    local: vec3<f32>,  // in the tile: x east, y up, z north from its middle
    normal: vec3<f32>, // not unit length (the morph mixes two)
    row: i32,          // the vertex's sample
    column: i32,
    morph: f32,        // 0 its own level .. 1 the coarser one's
};

// A grid vertex of a node: its sample, its height and normal morphed
// towards the next coarser level's by its distance from the eye (the
// tile's space); terrain_cdlod.hpp's cdlod_vertex the same on the CPU.
fn cdlod_place(grid: vec2<f32>, node: CdlodNode, eye: vec3<f32>) -> CdlodPlace {
    let g = vec2<i32>(grid + vec2<f32>(0.5));
    let s = i32(node.step);
    let column = i32(node.column) + g.x * s;
    let row = i32(node.row) + g.y * s;
    let slot = node.slot;
    let normal_cells = i32(cdlod_tiles[slot].normal_cells);
    let h = cdlod_height(slot, row, column);
    let x = f32(column) * 2.0 - 1024.0;
    let z = 1024.0 - f32(row) * 2.0;
    var k = 0.0;
    if (node.morph_end > node.morph_start) {
        k = clamp((distance(vec3<f32>(x, h, z), eye) - node.morph_start) / (node.morph_end - node.morph_start), 0.0, 1.0);
    }
    var height = h;
    var normal = cdlod_normal(slot, row, column, max(s, normal_cells));
    if (k > 0.0) {
        // The coarser level's triangles here: the ends of the coarse edge
        // or diagonal the vertex lies on (both its own on a coarse vertex).
        let odd_x = (g.x & 1) != 0;
        let odd_y = (g.y & 1) != 0;
        var a = vec2<i32>(row, column);
        var b = a;
        if (odd_x && !odd_y) {
            a = vec2<i32>(row, column - s);
            b = vec2<i32>(row, column + s);
        } else if (odd_y && !odd_x) {
            a = vec2<i32>(row - s, column);
            b = vec2<i32>(row + s, column);
        } else if (odd_x && odd_y) {
            // The coarse cell's diagonal by MSTS's checkerboard a level up.
            if ((((g.x - 1) / 2) + ((g.y - 1) / 2)) % 2 == 0) {
                a = vec2<i32>(row - s, column - s);
                b = vec2<i32>(row + s, column + s);
            } else {
                a = vec2<i32>(row - s, column + s);
                b = vec2<i32>(row + s, column - s);
            }
        }
        let coarse_cells = max(2 * s, normal_cells);
        let coarse_height = (cdlod_height(slot, a.x, a.y) + cdlod_height(slot, b.x, b.y)) * 0.5;
        let coarse_normal = (cdlod_normal(slot, a.x, a.y, coarse_cells) + cdlod_normal(slot, b.x, b.y, coarse_cells)) * 0.5;
        height = mix(h, coarse_height, k);
        normal = mix(normal, coarse_normal, k);
    }
    var place: CdlodPlace;
    place.local = vec3<f32>(x, height, z);
    place.normal = normal;
    place.row = row;
    place.column = column;
    place.morph = k;
    return place;
}

// A hole's cell (the tile's space, x east and z north).
fn cdlod_hole(slot: u32, local: vec2<f32>) -> bool {
    let first = cdlod_tiles[slot].holes;
    if (first < 0) {
        return false;
    }
    let column = clamp(i32(floor((local.x + 1024.0) * 0.5)), 0, 1023);
    let row = clamp(i32(floor((1024.0 - local.y) * 0.5)), 0, 1023);
    let bit = u32(row * 1024 + column);
    return ((cdlod_holes[u32(first) + bit / 32u] >> (bit % 32u)) & 1u) != 0u;
}
