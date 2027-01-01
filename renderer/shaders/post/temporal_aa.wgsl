// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Temporal anti-aliasing (renderer/temporal_aa.hpp): this frame's pixel
// with the history where its point was last frame, clipped to the colours
// round the pixel.
struct Params {
    size: vec4<f32>,   // the output's (the history's): width, height, 1 / width, 1 / height
    view: vec4<f32>,   // x: what to show (TemporalAAFrame::view), 0 the result; y: 1 a history to take; z: 1 the reactive mask
    input: vec4<f32>,  // the scene's (the depth's, the motion's) size, as `size`; smaller: upscaling (TAAU)
    jitter: vec4<f32>, // xy: this frame's jitter (MotionVectors::jitter, the scene's pixels)
    // x: the tone curve's exposure (1: the frame shown as drawn); y: 1 times
    // the auto exposure's factor (exposure_state)
    exposure: vec4<f32>,
};

// The views for looking into it (TemporalAAView).
fn shown(mode: f32, motion_pixels: vec2<f32>, is_moving: bool, depth: f32, raw: vec3<f32>, clipped: vec3<f32>) -> vec4<f32> {
    if (mode < 1.5) {
        // Motion: red / green its x / y (a pixel = 0.25), blue the moving models.
        return vec4<f32>(min(abs(motion_pixels) * 0.25, vec2<f32>(1.0)), select(0.0, 0.6, is_moving), 1.0);
    }
    if (mode < 2.5) {
        // The depth TAA reads (near white, far black; the sky black), the
        // moving models' in blue.
        let d = clamp(pow(depth * 200.0, 0.35), 0.0, 1.0);
        return vec4<f32>(d, d, select(d, 1.0, is_moving), 1.0);
    }
    if (mode < 3.5) {
        return vec4<f32>(unsqueeze(raw), 1.0); // the history as found, not clipped
    }
    // How much of the history the clip let go (white: all of it).
    let gone = length(raw - clipped) * 4.0;
    return vec4<f32>(gone, gone, gone, 1.0);
}

@group(0) @binding(0) var scene: texture_2d<f32>;
@group(0) @binding(1) var history: texture_2d<f32>;
@group(0) @binding(2) var depth: texture_depth_2d;
// The motion of every pixel (renderer/motion_vectors.hpp): xy to where it
// was, z 1 a train's, w 1 where there is a last frame.
@group(0) @binding(3) var motion_vectors: texture_2d<f32>;
@group(0) @binding(4) var linear_sampler: sampler;
@group(0) @binding(5) var<uniform> params: Params;
// How much of this frame to take over the history (the rain and snow, which
// have no motion of their own: TemporalAAFrame::reactive), the scene's size.
@group(0) @binding(6) var reactive: texture_2d<f32>;
// The auto exposure's state (AutoExposure::state: adapted, factor, measured, valid).
@group(0) @binding(7) var<storage, read> exposure_state: vec4<f32>;

// The frame's exposure as the tone curve gives it: the blend is in the
// light as shown, not as drawn (against the sun the drawn light is so
// bright that a wire and the sky came out alike and the wire flickered).
var<private> exposed: f32 = 1.0;

fn frame_exposure() -> f32 {
    var e = params.exposure.x;
    if (params.exposure.y > 0.5 && exposure_state.w > 0.5) {
        e = e * exposure_state.y;
    }
    if (!(e > 1e-4 && e < 1e4)) {
        return 1.0;
    }
    return e;
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    let uv = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));
    return vec4<f32>(uv * 2.0 - 1.0, 0.0, 1.0);
}

fn luma(c: vec3<f32>) -> f32 {
    return dot(c, vec3<f32>(0.2126, 0.7152, 0.0722));
}

// Luma and chroma (YCoCg): the neighbours' box is tighter round a colour
// than in RGB (fewer wrong colours kept, less flicker).
fn to_ycocg(c: vec3<f32>) -> vec3<f32> {
    return vec3<f32>(dot(c, vec3<f32>(0.25, 0.5, 0.25)), dot(c, vec3<f32>(0.5, 0.0, -0.5)), dot(c, vec3<f32>(-0.25, 0.5, -0.25)));
}

fn from_ycocg(c: vec3<f32>) -> vec3<f32> {
    return vec3<f32>(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// `past` taken towards the box's centre until it is inside the box (not
// each channel cut alone: the colour keeps its hue).
fn clip_to_box(past: vec3<f32>, low: vec3<f32>, high: vec3<f32>) -> vec3<f32> {
    let centre = 0.5 * (high + low);
    let half_size = 0.5 * (high - low) + vec3<f32>(1e-5);
    let offset = past - centre;
    let units = abs(offset / half_size);
    let most = max(units.x, max(units.y, units.z));
    if (most > 1.0) {
        return centre + offset / most;
    }
    return past;
}

// Blended in a space where the bright do not outweigh the rest (HDR).
fn squeeze(c: vec3<f32>) -> vec3<f32> {
    let e = c * exposed;
    return e / (1.0 + luma(e));
}

fn unsqueeze(c: vec3<f32>) -> vec3<f32> {
    return c / max(1.0 - luma(c), 1e-4) / exposed;
}

// A colour fit to keep: no NaN, no infinity, nothing below 0 (one such
// texel would stay in the history for good and spread: the clip's
// comparisons are false for a NaN).
fn sane(c: vec3<f32>) -> vec3<f32> {
    let sum = c.x + c.y + c.z;
    if (!(sum >= 0.0 && sum <= 60000.0) || !(c.x >= 0.0) || !(c.y >= 0.0) || !(c.z >= 0.0)) {
        return clamp(select(vec3<f32>(0.0), c, c >= vec3<f32>(0.0)), vec3<f32>(0.0), vec3<f32>(20000.0));
    }
    return c;
}

fn load_scene(p: vec2<i32>) -> vec3<f32> {
    let size = vec2<i32>(params.input.xy);
    return sane(textureLoad(scene, clamp(p, vec2<i32>(0), size - 1), 0).rgb);
}

// `image` at `uv` by Catmull-Rom (five bilinear taps; `size` its width,
// height, 1 / width, 1 / height): sharper than bilinear, which would soften
// the history a little more every frame and the upscaled scene at once.
fn catmull_rom(image: texture_2d<f32>, uv: vec2<f32>, size: vec4<f32>) -> vec3<f32> {
    let position = uv * size.xy;
    let centre = floor(position - 0.5) + 0.5;
    let f = position - centre;
    let w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    let w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    let w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    let w3 = f * f * (-0.5 + 0.5 * f);
    let w12 = w1 + w2;
    let offset12 = w2 / w12;
    let texel = size.zw;
    let p0 = (centre - 1.0) * texel;
    let p3 = (centre + 2.0) * texel;
    let p12 = (centre + offset12) * texel;
    var sum = vec3<f32>(0.0);
    var weight = 0.0;
    let corners = array<vec3<f32>, 5>(vec3<f32>(p12.x, p0.y, w12.x * w0.y), vec3<f32>(p0.x, p12.y, w0.x * w12.y),
                                      vec3<f32>(p12.x, p12.y, w12.x * w12.y), vec3<f32>(p3.x, p12.y, w3.x * w12.y),
                                      vec3<f32>(p12.x, p3.y, w12.x * w3.y));
    for (var i = 0; i < 5; i = i + 1) {
        let c = corners[i];
        sum = sum + textureSampleLevel(image, linear_sampler, c.xy, 0.0).rgb * c.z;
        weight = weight + c.z;
    }
    return sane(sum / max(weight, 1e-4));
}

fn history_at(uv: vec2<f32>) -> vec3<f32> {
    return catmull_rom(history, uv, params.size);
}

// The result (the history of the next frame) and what the panel shows
// (the result, or a view into it): the views never go into the history.
struct Out {
    @location(0) result: vec4<f32>,
    @location(1) shown: vec4<f32>,
};

fn both(result: vec4<f32>) -> Out {
    return Out(result, result);
}

@fragment
fn fs_main(@builtin(position) position: vec4<f32>) -> Out {
    // Upscaling (TAAU): the output's pixel read from the smaller scene where
    // it lies without the jitter (the jitter moved the picture by (-x, +y)
    // of the scene's pixels), filtered; its neighbours, depth and motion are
    // the scene's pixels round it. The same size: the pixel itself.
    exposed = frame_exposure();
    let upscaling = params.input.x < params.size.x - 0.5;
    let uv = position.xy * params.size.zw;
    let sample_at = uv * params.input.xy + vec2<f32>(-params.jitter.x, params.jitter.y);
    let size = vec2<i32>(params.input.xy);
    var p = vec2<i32>(position.xy);
    var current = vec3<f32>(0.0);
    if (upscaling) {
        p = clamp(vec2<i32>(floor(sample_at)), vec2<i32>(0), size - 1);
        current = squeeze(catmull_rom(scene, sample_at * params.input.zw, params.input));
    } else {
        current = squeeze(load_scene(p));
    }
    // The neighbours' colours (their mean and spread) and the nearest point
    // round the pixel (an edge's motion is its front's).
    var m1 = vec3<f32>(0.0);
    var m2 = vec3<f32>(0.0);
    var low = vec3<f32>(1e9);
    var high = vec3<f32>(-1e9);
    var nearest = 0.0;
    var at = p;
    for (var y = -1; y <= 1; y = y + 1) {
        for (var x = -1; x <= 1; x = x + 1) {
            let q = clamp(p + vec2<i32>(x, y), vec2<i32>(0), size - 1);
            let c = to_ycocg(squeeze(load_scene(q)));
            m1 = m1 + c;
            m2 = m2 + c * c;
            low = min(low, c);
            high = max(high, c);
            let d = textureLoad(depth, q, 0); // reversed Z: larger is nearer
            if (d > nearest) {
                nearest = d;
                at = q;
            }
        }
    }
    if (params.view.y < 0.5) {
        return both(vec4<f32>(unsqueeze(current), 1.0));
    }
    // Where the point was: the motion of the nearest point round the pixel
    // (an edge moves as its front).
    let vector = textureLoad(motion_vectors, at, 0);
    if (vector.w < 0.5) {
        return both(vec4<f32>(unsqueeze(current), 1.0));
    }
    let motion = vector.xy;
    let is_moving = vector.z > 0.5;
    let previous_uv = (position.xy * params.size.zw) + motion;
    if (any(previous_uv < vec2<f32>(0.0)) || any(previous_uv > vec2<f32>(1.0))) {
        return both(vec4<f32>(unsqueeze(current), 1.0));
    }
    let raw = squeeze(history_at(previous_uv));
    // How still the point is: under a tenth of a pixel's motion and not a
    // train's. A still point's history is a thin wire's or a railing's bar
    // the jitter catches in some frames only: clipped to the neighbours'
    // spread in the frames it missed them, it was let go and gathered again
    // (the developer 2026-12-20: under the TAA wires and railings rippled
    // wherever he looked; DLSS and DLAA kept them).
    let pixels = length(motion * params.size.xy);
    let still = select(1.0 - smoothstep(0.1, 0.5, pixels), 0.0, is_moving);
    // Clipped (YCoCg) to the neighbours' box (the mean and 1.25 of the
    // spread, within their range): what was not here is let go. A still
    // point's box is their whole range: what the jitter shows of them.
    let mean = m1 / 9.0;
    let spread = sqrt(max(m2 / 9.0 - mean * mean, vec3<f32>(0.0)));
    let gamma = mix(1.25, 4.0, still);
    let box_low = max(low, mean - gamma * spread);
    let box_high = min(high, mean + gamma * spread);
    let past = from_ycocg(clip_to_box(to_ycocg(raw), box_low, box_high));
    // The new frame's share: small where the history and the frame agree
    // (still things stay still, thin wires do not flicker), larger where
    // they differ, the point moved fast or is a train's (its guessed past).
    let a = luma(current);
    let b = luma(past);
    let differ = abs(a - b) / max(max(a, b), 0.2);
    let agree = (1.0 - differ) * (1.0 - differ);
    // A still point: no quicker for differing (the jitter's own flicker).
    var weight = mix(mix(0.15, 0.05, agree), 0.06, still);
    weight = mix(weight, 0.25, clamp(pixels / 24.0, 0.0, 1.0));
    if (is_moving) {
        weight = max(weight, 0.15);
    }
    // Upscaling: fewer of the scene's samples a pixel, so less of each, the
    // less the farther it lies from the pixel's centre.
    if (upscaling) {
        let off = abs(fract(sample_at) - vec2<f32>(0.5));
        weight = weight * (params.input.x * params.size.z) * mix(1.0, 0.5, clamp(length(off) * 2.0, 0.0, 1.0));
    }
    // The rain and snow: this frame's drops over the history's smear.
    if (params.view.z > 0.5) {
        weight = max(weight, textureLoad(reactive, p, 0).r);
    }
    if (params.view.x > 0.5) {
        return Out(vec4<f32>(sane(unsqueeze(mix(past, current, weight))), 1.0),
                   shown(params.view.x, motion * params.size.xy, is_moving, nearest, raw, past));
    }
    return both(vec4<f32>(sane(unsqueeze(mix(past, current, weight))), 1.0));
}
