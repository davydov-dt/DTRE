// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// common/wet_place where the experimental path cannot be (OpenGL): dry, and no
// texture read, wgpu having few places for them there (create_scene_effects_layout).
fn wet_place(frag: vec4<f32>) -> vec4<f32> { return vec4<f32>(0.0); }
