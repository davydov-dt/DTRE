// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// No ray queries (ray_scene.hpp): the shadow maps alone.
fn effects_ray_shadow(world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    return 1.0;
}

fn effects_ray_on_surface(frag: vec4<f32>) -> bool {
    return false;
}

fn effects_untraced_shadow(world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    return 1.0;
}

fn effects_ray_debug(mode: u32, frag: vec4<f32>) -> vec3<f32> {
    return vec3<f32>(0.3, 0.0, 0.0);
}

fn effects_ray_has_lamp(index: u32, frag: vec4<f32>) -> bool {
    return false;
}

fn effects_ray_lamp(index: u32, frag: vec4<f32>) -> f32 {
    return 1.0;
}

fn effects_ray_sun_tint(frag: vec4<f32>) -> vec3<f32> {
    return vec3<f32>(1.0);
}
