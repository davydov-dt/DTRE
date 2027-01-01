// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The snow's shelters (snow_wind.hpp): the still world's depth seen from
// above round the eye turned into the height of its topmost surface a
// texel, opened (the least height round each texel, then the most of
// those): wires, masts, lamps and other thin things go, roofs, buildings,
// bridges and the ground stay as they were.

struct Cover {
    size: vec4<f32>, // x texels a side, y the radius taken (texels), z the top's height (scene), w the depth's range (m)
};

@group(0) @binding(0) var<uniform> c: Cover;
@group(0) @binding(1) var depth: texture_depth_2d;
@group(0) @binding(2) var<storage, read_write> eroded: array<f32>;
@group(0) @binding(3) var<storage, read_write> heights: array<f32>;

fn height_at(t: vec2<i32>) -> f32 {
    let d = textureLoad(depth, t, 0);
    if (d >= 1.0) {
        return -1e9;
    }
    return c.size.z - d * c.size.w;
}

@compute @workgroup_size(8, 8)
fn cs_erode(@builtin(global_invocation_id) id: vec3<u32>) {
    let size = i32(c.size.x);
    let t = vec2<i32>(id.xy);
    if (any(t >= vec2<i32>(size))) {
        return;
    }
    let r = min(i32(c.size.y), 5);
    var least = 1e9;
    for (var y = -r; y <= r; y = y + 1) {
        for (var x = -r; x <= r; x = x + 1) {
            let n = clamp(t + vec2<i32>(x, y), vec2<i32>(0), vec2<i32>(size - 1));
            least = min(least, height_at(n));
        }
    }
    eroded[u32(t.x + t.y * size)] = least;
}

@compute @workgroup_size(8, 8)
fn cs_dilate(@builtin(global_invocation_id) id: vec3<u32>) {
    let size = i32(c.size.x);
    let t = vec2<i32>(id.xy);
    if (any(t >= vec2<i32>(size))) {
        return;
    }
    let r = min(i32(c.size.y), 5);
    var most = -1e9;
    for (var y = -r; y <= r; y = y + 1) {
        for (var x = -r; x <= r; x = x + 1) {
            let n = clamp(t + vec2<i32>(x, y), vec2<i32>(0), vec2<i32>(size - 1));
            most = max(most, eroded[u32(n.x + n.y * size)]);
        }
    }
    heights[u32(t.x + t.y * size)] = most;
}
