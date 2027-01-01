// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The sky seen and the light thrown back by rays (effects/ray_sky_blur's)
// averaged over the frames, the first part of their denoiser (after it the
// edge-aware filter, effects/ray_sky_denoise; SVGF, Schied et al. 2017). Two
// averages: of the pixel's own rays (what is drawn; its first frames of its
// box's, or it began as grain) and of its box's (what the lag is judged by:
// smooth enough to be). Each
// frame's rays go other ways (effects/ray_sky), and a pixel takes what it
// had where the last frame saw its point (effects.previous_clip; a point of
// the car the eye rides in moved with it, effects.previous_riding), up to
// effects.sky_history.y frames.
//
// Which of the two a pixel is: a train's (its point in the trains' own
// depth, `moving_depth`) is looked for where its car took it first, the
// rest where it stood. Tried still first, a cab's desk or wall along the way
// it runs passed for the same surface a little further on, and the light
// kept slid along it each frame: at 90 fps blotches dragged behind, at 30
// the step was too long to pass and the car's move was taken (testers
// 2026-12-03).
//
// Lag: what the last frames' boxes had is held within the spread of this
// frame's round the pixel (its mean, give or take 1.5 times its deviation, taken 5
// pixels apart: each a box of its own, effects/ray_sky_blur's; or the
// pixel's own deviation over the frames, if more), and the
// further it had to be moved, the fewer frames it counts for (as ReBLUR's
// anti-lag): a lamp turned on, a tunnel's mouth comes through in a few
// frames, a still scene keeps them all.
//
// What the pixel's own rays have over its box's (the shade at a post's foot,
// a rail's bright side) is the things' shape, not the light's changes: it is
// averaged on its own over `own_longer` times the frames, or the few rays'
// grain came through. The light changed, it goes with the box's.
//
// The moments (each signal's square averaged alike) give the denoiser its
// variance: how much a pixel's value is still to be trusted.
//
// Written (the next frame reads it as `history`): layer 0 r the point's
// distance from the eye (-1 the sky), g the sky seen, b its square, a the
// light thrown back's brightness squared; layer 1 rgb the light thrown back,
// a the frames in it (0: none); layer 2 the boxes' average: rgb the light
// thrown back, a the sky seen.

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var fresh: texture_2d_array<f32>;
@group(0) @binding(3) var history: texture_2d_array<f32>;
@group(0) @binding(4) var kept_out: texture_storage_2d_array<rgba16float, write>;
@group(0) @binding(5) var moving_depth: texture_depth_2d;

// The trains' cars near the eye (renderer/moving_cars.hpp): a train's point
// in a car's box is looked for where that car had it the last frame
// (2026-12-05: another train running by was looked for where the car the
// eye rides in took it, or where it stood, found nowhere, and its whole
// body was the rays' grain, frame after frame).
struct MovingBox {
    to_local: mat4x4<f32>,
    to_previous: mat4x4<f32>,
    low: vec4<f32>,
    high: vec4<f32>,
};
struct MovingBoxes {
    count: u32,
    pad0: u32,
    pad1: u32,
    pad2: u32,
    boxes: array<MovingBox>,
};
@group(0) @binding(6) var<storage, read> cars: MovingBoxes;

// The car whose box holds `point` (its index), else -1.
fn car_of(point: vec3<f32>) -> i32 {
    let count = min(cars.count, arrayLength(&cars.boxes));
    for (var i = 0u; i < count; i = i + 1u) {
        let local = (cars.boxes[i].to_local * vec4<f32>(point, 1.0)).xyz;
        if (all(local >= cars.boxes[i].low.xyz) && all(local <= cars.boxes[i].high.xyz)) {
            return i32(i);
        }
    }
    return -1;
}

const luma = vec3<f32>(0.2126, 0.7152, 0.0722);

const own_longer = 4.0;

// The world point (the effects' space) of pixel `p` (effects/ray_common's).
// The rays' grid (SceneEffectSettings::ray_sky_half, effects.light.y): the
// frame's pixels, or every second one on each axis; a pixel of it stands for
// the frame's pixel at its 2 x 2 block's top left corner (the one
// effects/radiance_keep reads too).
fn sky_step() -> i32 {
    return max(i32(effects.light.y + 0.5), 1);
}
fn frame_pixel(p: vec2<i32>) -> vec2<i32> {
    return min(p * sky_step(), vec2<i32>(textureDimensions(scene_depth)) - vec2<i32>(1));
}
fn frame_size() -> vec2<f32> {
    return vec2<f32>(textureDimensions(scene_depth));
}

fn keep_world_at(p: vec2<i32>, size: vec2<f32>) -> vec3<f32> {
    return keep_world_of(p, size, textureLoad(scene_depth, p, 0));
}

// The world point of pixel `p` at depth `d`.
fn keep_world_of(p: vec2<i32>, size: vec2<f32>, d: f32) -> vec3<f32> {
    let uv = (vec2<f32>(p) + vec2<f32>(0.5)) / size;
    let ndc = vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let v = effects.inv_projection * ndc;
    let view_point = v.xyz / v.w;
    let r = mat3x3<f32>(effects.view[0].xyz, effects.view[1].xyz, effects.view[2].xyz);
    return transpose(r) * (view_point - effects.view[3].xyz);
}

// What the last frame had at `point` (where it was then): between its four
// nearest pixels, those whose point was that far from its eye (the same
// surface); weight their share (0: none of them).
struct Kept {
    seen: f32,
    seen_square: f32,
    light_square: f32,
    thrown: vec3<f32>,
    frames: f32,
    weight: f32,
    box: vec4<f32>,
};

fn kept_from(point: vec3<f32>) -> Kept {
    var k = Kept(0.0, 0.0, 0.0, vec3<f32>(0.0), 0.0, 0.0, vec4<f32>(0.0));
    let clip = effects.previous_clip * vec4<f32>(point, 1.0);
    if (clip.w <= 0.0) { return k; }
    let ndc = clip.xy / clip.w;
    if (any(abs(ndc) > vec2<f32>(1.0))) { return k; }
    let size = vec2<i32>(textureDimensions(history));
    // In the grid's pixels: its pixel h stands for the frame's pixel
    // h * step (its centre there).
    let at = (vec2<f32>(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * frame_size() - vec2<f32>(0.5)) / f32(sky_step());
    let corner = vec2<i32>(floor(at));
    let f = at - floor(at);
    let far = distance(point, effects.previous_eye.xyz);
    for (var t = 0; t < 4; t = t + 1) {
        let o = vec2<i32>(t & 1, t >> 1u);
        let q = corner + o;
        if (any(q < vec2<i32>(0)) || any(q >= size)) { continue; }
        let a = textureLoad(history, q, 0, 0);
        let b = textureLoad(history, q, 1, 0);
        if (b.a < 0.5 || a.r < 0.0 || abs(a.r - far) > 0.02 * far + 0.05) { continue; }
        let w = select(1.0 - f.x, f.x, o.x == 1) * select(1.0 - f.y, f.y, o.y == 1);
        k.seen = k.seen + a.g * w;
        k.seen_square = k.seen_square + a.b * w;
        k.light_square = k.light_square + a.a * w;
        k.thrown = k.thrown + b.rgb * w;
        k.box = k.box + textureLoad(history, q, 2, 0) * w;
        k.frames = k.frames + b.a * w;
        k.weight = k.weight + w;
    }
    if (k.weight > 0.0001) {
        let inverse = 1.0 / k.weight;
        k.seen = k.seen * inverse;
        k.seen_square = k.seen_square * inverse;
        k.light_square = k.light_square * inverse;
        k.thrown = k.thrown * inverse;
        k.box = k.box * inverse;
        k.frames = k.frames * inverse;
    }
    return k;
}

@compute @workgroup_size(8, 8)
fn ray_sky_keep(@builtin(global_invocation_id) id: vec3<u32>) {
    let dims = vec2<i32>(textureDimensions(fresh));
    let p = vec2<i32>(id.xy);
    if (p.x >= dims.x || p.y >= dims.y) { return; }
    // The box's (rgb the light thrown back, a the sky seen), the pixel's own.
    let fresh0 = textureLoad(fresh, p, 0, 0);
    let fresh1 = textureLoad(fresh, p, 1, 0);
    let box_now = vec4<f32>(fresh1.rgb, fresh0.g);
    let thin = fresh1.a < 0.0;
    let own_now = vec4<f32>(fresh0.rba, select(fresh1.a, -1.0 - fresh1.a, thin));
    let d = textureLoad(scene_depth, frame_pixel(p), 0);
    // The sky itself: nothing to keep.
    if (d == 0.0 || d == 1.0) {
        textureStore(kept_out, p, 0, vec4<f32>(-1.0, box_now.a, box_now.a * box_now.a, 0.0));
        textureStore(kept_out, p, 1, vec4<f32>(box_now.rgb, 0.0));
        textureStore(kept_out, p, 2, box_now);
        return;
    }
    let world = keep_world_at(frame_pixel(p), frame_size());
    let far = distance(world, effects.eye.xyz);
    var kept = Kept(0.0, 0.0, 0.0, vec3<f32>(0.0), 0.0, 0.0, vec4<f32>(0.0));
    if (effects.sky_history.x > 0.5) {
        // A train's point: the trains' depth has it there too.
        let md = textureLoad(moving_depth, frame_pixel(p), 0);
        var train = false;
        if (md != 0.0 && md != 1.0) {
            let train_far = distance(keep_world_of(frame_pixel(p), frame_size(), md), effects.eye.xyz);
            train = abs(train_far - far) <= 0.005 * far + 0.01;
        }
        if (train) {
            // Where its car had it; in no car's box, where the car the eye
            // rides in took it, else where it stood.
            let car = car_of(world);
            if (car >= 0) {
                kept = kept_from((cars.boxes[car].to_previous * vec4<f32>(world, 1.0)).xyz);
            } else {
                kept = kept_from((effects.previous_riding * vec4<f32>(world, 1.0)).xyz);
            }
            if (kept.weight < 0.25) { kept = kept_from(world); }
        } else {
            kept = kept_from(world);
        }
    }
    var frames = 1.0;
    var seen = box_now.a;
    var seen_square = seen * seen;
    var thrown = box_now.rgb;
    var light_square = dot(thrown, luma) * dot(thrown, luma);
    var box = box_now;
    if (kept.weight >= 0.25) {
        // This frame's spread round the pixel: 3 x 3 boxes 5 pixels apart.
        var mean = vec4<f32>(0.0);
        var square = vec4<f32>(0.0);
        var boxes = 0.0;
        for (var y = -1; y <= 1; y = y + 1) {
            for (var x = -1; x <= 1; x = x + 1) {
                let q = p + vec2<i32>(x, y) * 5;
                if (any(q < vec2<i32>(0)) || any(q >= dims)) { continue; }
                let dq = textureLoad(scene_depth, frame_pixel(q), 0);
                if (dq == 0.0 || dq == 1.0) { continue; }
                let v = vec4<f32>(textureLoad(fresh, q, 1, 0).rgb, textureLoad(fresh, q, 0, 0).g);
                mean = mean + v;
                square = square + v * v;
                boxes = boxes + 1.0;
            }
        }
        mean = mean / max(boxes, 1.0);
        let deviation = sqrt(max(square / max(boxes, 1.0) - mean * mean, vec4<f32>(0.0)));
        // Nor nearer than the pixel's own spread over the frames (its
        // moments; its own rays', a box's 25 spread a fifth of that): a few
        // rays now and then meeting a small bright thing (a
        // lit screen, a gauge), all of this frame's boxes round it may have
        // met nothing; held to them, the glow's fringe went out every few
        // frames, the nearer the fewer rays a pixel (testers 2026-12-03).
        let light_was_kept = dot(kept.thrown, luma);
        // A thin thing's box (a rail's side, a wire) has a few pixels alone,
        // as grainy as their rays: held to it, nothing was ever settled there.
        let over_frames = select(0.2, 1.0, thin) * sqrt(max(vec2<f32>(kept.seen_square - kept.seen * kept.seen,
                                                   kept.light_square - light_was_kept * light_was_kept), vec2<f32>(0.0)));
        let thrown_spread = over_frames.y * kept.box.rgb / max(dot(kept.box.rgb, luma), 1e-5);
        let reach = max(deviation * 1.5, vec4<f32>(thrown_spread, over_frames.x) * 1.5)
                    + vec4<f32>(vec3<f32>(0.002 + 0.02 * abs(mean.rgb)), 0.01);
        let held_box = clamp(kept.box, mean - reach, mean + reach);
        let shift = held_box - kept.box;
        // How far it was moved, in deviations: so many fewer frames.
        let moved = max(abs(shift.a) / reach.a, dot(abs(shift.rgb) / reach.rgb, vec3<f32>(1.0 / 3.0)));
        let counted = kept.frames / (1.0 + 2.0 * moved);
        let longest = max(effects.sky_history.y, 1.0);
        frames = min(counted + 1.0, longest * own_longer);
        let share = 1.0 / frames;
        box = mix(held_box, box_now, 1.0 / min(frames, longest));
        // The first frames the box's, then more and more its own rays'.
        let now = mix(box_now, own_now, smoothstep(1.0, 5.0, frames));
        let light_now = dot(now.rgb, luma);
        // The kept part of its own, less where the box's light was held to
        // less: a lamp gone out leaves none. (The light is less than none
        // where the rays down met less than the sky's light has for them.)
        let box_light = dot(held_box.rgb, luma);
        let box_was = dot(kept.box.rgb, luma);
        let less = select(1.0, clamp(box_light / max(box_was, 1e-6), 0.0, 1.0), box_was > 1e-6);
        let own_kept = vec4<f32>((kept.thrown - kept.box.rgb) * less, kept.seen - kept.box.a);
        let held_seen = max(held_box.a + own_kept.a, 0.0);
        let held_thrown = held_box.rgb + own_kept.rgb;
        let made = box + mix(own_kept, now - box_now, share);
        seen = max(made.a, 0.0);
        thrown = made.rgb;
        // The moments of the kept as held (its square moved with it).
        let seen_square_kept = kept.seen_square + held_seen * held_seen - kept.seen * kept.seen;
        let light_kept = dot(held_thrown, luma);
        let light_was = dot(kept.thrown, luma);
        let light_square_kept = kept.light_square + light_kept * light_kept - light_was * light_was;
        seen_square = mix(max(seen_square_kept, 0.0), now.a * now.a, share);
        light_square = mix(max(light_square_kept, 0.0), light_now * light_now, share);
    }
    textureStore(kept_out, p, 0, vec4<f32>(far, seen, seen_square, light_square));
    textureStore(kept_out, p, 1, vec4<f32>(thrown, frames));
    textureStore(kept_out, p, 2, box);
}
