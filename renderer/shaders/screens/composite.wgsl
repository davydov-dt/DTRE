// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A screen's image on the panel: linear premultiplied back to the display's
// encoding, blended as RTS blends (straight alpha, display values).
struct Frame {
    view_projection: mat4x4<f32>,
    eye: vec4<f32>,
};
@group(0) @binding(0) var<uniform> frame: Frame;
@group(1) @binding(0) var image: texture_2d<f32>;
@group(1) @binding(1) var image_sampler: sampler;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@vertex
fn vs_composite(@location(0) position: vec3<f32>, @location(1) uv: vec2<f32>) -> VertexOut {
    let to_eye = frame.eye.xyz - position;
    let length_to_eye = max(length(to_eye), 0.001);
    // 0.05 mm towards the eye: a panel in the screen's own plane stays
    // under it, a face 0.36 mm over it (the ЭП20's keyboard, its symbols cut
    // out to show the lit screen under them) over it (testers 2026-12-03:
    // 1 mm drew the keyboard's backlight as one patch).
    let lifted = position + to_eye / length_to_eye * 0.00005;
    var out: VertexOut;
    out.position = frame.view_projection * vec4<f32>(lifted, 1.0);
    out.uv = uv;
    return out;
}

fn to_display(c: vec3<f32>) -> vec3<f32> {
    return select(1.055 * pow(c, vec3<f32>(1.0 / 2.4)) - 0.055, c * 12.92, c <= vec3<f32>(0.0031308));
}

// A train's display (RmlUi) on triangles of the scene: on a plane of its
// own, or over the part of a shape's faces it covers (docs/train-displays.md).
struct ImageOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) colour: vec4<f32>,
};

@vertex
fn vs_image(@location(0) position: vec3<f32>, @location(1) uv: vec2<f32>, @location(2) colour: vec4<f32>,
            @location(3) lift: f32) -> ImageOut {
    let to_eye = frame.eye.xyz - position;
    let length_to_eye = max(length(to_eye), 0.001);
    // Along the line to the eye: its place on the screen stays, only its
    // depth comes nearer. Its own lift, a little more with the distance (the
    // depth's and the placing's rounding grow with it), never past half the
    // way to the eye.
    let along = min(lift + 0.00005 + length_to_eye * 0.00002, length_to_eye * 0.5);
    let lifted = position + to_eye / length_to_eye * along;
    var out: ImageOut;
    out.position = frame.view_projection * vec4<f32>(lifted, 1.0);
    out.uv = uv;
    out.colour = colour;
    return out;
}

// The image premultiplied in its display encoding (RmlUi blends so): back
// to straight, tinted, blended as the screens; nothing outside its 0..1.
@fragment
fn fs_image(input: ImageOut) -> @location(0) vec4<f32> {
    let texel = textureSampleBias(image, image_sampler, input.uv, -0.5);
    let inside = select(0.0, 1.0, all(input.uv >= vec2<f32>(0.0)) && all(input.uv <= vec2<f32>(1.0)));
    var display = min(texel.rgb / max(texel.a, 0.00001), vec3<f32>(1.0)) * input.colour.rgb;
    if (frame.eye.w > 0.5) {
        display = pow(display, vec3<f32>(2.2));
    }
    return vec4<f32>(display, texel.a * input.colour.a * inside);
}

// Half a mip level sharper, as the straight path.
@fragment
fn fs_composite(input: VertexOut) -> @location(0) vec4<f32> {
    let texel = textureSampleBias(image, image_sampler, input.uv, -0.5);
    let straight = min(texel.rgb / max(texel.a, 0.00001), vec3<f32>(1.0));
    var display = to_display(straight);
    // A linear frame (eye.w 1): as the gamma 2.2 frame would show it, decoded.
    if (frame.eye.w > 0.5) {
        display = pow(display, vec3<f32>(2.2));
    }
    return vec4<f32>(display, texel.a);
}
