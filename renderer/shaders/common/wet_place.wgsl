// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// How wet a pixel's place is: x wet (0..1); y how smooth the water on it
// stands (0 in the pores alone .. 1 a puddle, five bits) and how much of a bed
// of stones it lies on (0..1, three bits); zw a puddle's ripples' tilt (x and z).
fn wet_place(frag: vec4<f32>) -> vec4<f32> {
    let w = textureLoad(wet_places, min(vec2<i32>(frag.xy), vec2<i32>(textureDimensions(wet_places)) - vec2<i32>(1)), 0);
    return vec4<f32>(w.xy, w.zw * 0.8 - vec2<f32>(0.4));
}
