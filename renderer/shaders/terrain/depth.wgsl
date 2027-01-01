// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Depth only (SceneEffects): each tile's whole mesh in one draw.
struct Draw {
    mvp: mat4x4<f32>,
    offset: vec4<f32>,
};
@group(0) @binding(0) var<uniform> draw: Draw;

@vertex
fn vs_depth(@location(0) position: vec3<f32>) -> @builtin(position) vec4<f32> {
    return draw.mvp * vec4<f32>(position, 1.0);
}

// The map editor's pick (docs/editor.md 3.1): the ground's id
// (renderer::pick_terrain).
@fragment
fn fs_pick() -> @location(0) u32 {
    return 0xFFFFFFFFu;
}

// The camera's pass with the reflections by rays (model/depth.wgsl's
// surfaces): the ground reflects nothing traced (Lambert alone).
@fragment
fn fs_surfaces() -> @location(0) vec4<f32> {
    return vec4<f32>(0.0);
}
