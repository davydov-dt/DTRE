// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openRTS's own terrain tiles in the depth passes (renderer/src/terrain_cdlod.hpp):
// the colour pass's vertices (terrain/cdlod_heights, in group 1), holes
// cut where a tile has them.
struct Draw {
    mvp: mat4x4<f32>,
    offset: vec4<f32>,  // the tile's place in the render space
    uv_rect: vec4<f32>, // xyz: the eye in the render space (the morph's)
};
@group(0) @binding(0) var<uniform> draw: Draw;

struct DepthOut {
    @builtin(position) clip: vec4<f32>,
    @location(0) @interpolate(flat) slot: u32,
    @location(1) local: vec2<f32>,
};

@vertex
fn vs_cdlod_depth(@location(0) grid: vec2<f32>, @builtin(instance_index) instance: u32) -> DepthOut {
    let node = cdlod_nodes[instance];
    let place = cdlod_place(grid, node, draw.uv_rect.xyz - draw.offset.xyz);
    var out: DepthOut;
    out.clip = draw.mvp * vec4<f32>(place.local, 1.0);
    out.slot = node.slot;
    out.local = place.local.xz;
    return out;
}

// A tile with holes: none written there.
@fragment
fn fs_cdlod_holes(input: DepthOut) {
    if (cdlod_hole(input.slot, input.local)) {
        discard;
    }
}

// The map editor's pick (depth.wgsl's fs_pick): the ground's id.
@fragment
fn fs_cdlod_pick(input: DepthOut) -> @location(0) u32 {
    if (cdlod_hole(input.slot, input.local)) {
        discard;
    }
    return 0xFFFFFFFFu;
}

// The camera's pass with the reflections by rays: the ground reflects
// nothing traced.
@fragment
fn fs_cdlod_surfaces(input: DepthOut) -> @location(0) vec4<f32> {
    if (cdlod_hole(input.slot, input.local)) {
        discard;
    }
    return vec4<f32>(0.0);
}
