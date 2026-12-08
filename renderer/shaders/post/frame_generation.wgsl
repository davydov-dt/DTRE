// The frame between two rendered ones (FSR 3 frame generation's job, as
// openRTS does it): every pixel of the two pictures is carried half way
// along its motion vector (MotionVectors: xy to where it was, w 1 where
// there is a last frame) and the two meet in the middle. The past is
// clamped to the present's colours, which lets go of what a disocclusion
// uncovered instead of smearing it. Tone-mapped display values, not HDR.
struct Params {
    size: vec4<f32>, // width, height, 1 / width, 1 / height
};

@group(0) @binding(0) var previous_frame: texture_2d<f32>;
@group(0) @binding(1) var current_frame: texture_2d<f32>;
@group(0) @binding(2) var motion_vectors: texture_2d<f32>;
@group(0) @binding(3) var linear_sampler: sampler;
@group(0) @binding(4) var<uniform> params: Params;

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    let uv = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));
    return vec4<f32>(uv * 2.0 - 1.0, 0.0, 1.0);
}

fn at(image: texture_2d<f32>, uv: vec2<f32>) -> vec3<f32> {
    return textureSampleLevel(image, linear_sampler, uv, 0.0).rgb;
}

@fragment
fn fs_main(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    let uv = position.xy * params.size.zw;
    let current = at(current_frame, uv);
    let vector = textureSampleLevel(motion_vectors, linear_sampler, uv, 0.0);
    // No last frame (a cut), or a jump no interpolation should follow.
    if (vector.w < 0.5 || length(vector.xy) > 0.2) {
        return vec4<f32>(current, 1.0);
    }
    let motion = vector.xy;
    // Where the point is halfway between the two frames: the present's
    // texel is half a vector back, the past's half a vector forward.
    let now_uv = uv - motion * 0.5;
    let was_uv = uv + motion * 0.5;
    if (any(was_uv < vec2<f32>(0.0)) || any(was_uv > vec2<f32>(1.0)) ||
        any(now_uv < vec2<f32>(0.0)) || any(now_uv > vec2<f32>(1.0))) {
        return vec4<f32>(current, 1.0);
    }
    let now = at(current_frame, now_uv);
    let was = at(previous_frame, was_uv);
    // The present's neighbours: the past is kept within what they show, so
    // a pixel the camera uncovered takes the present's picture.
    var low = now;
    var high = now;
    let step = params.size.zw;
    for (var y = -1; y <= 1; y = y + 1) {
        for (var x = -1; x <= 1; x = x + 1) {
            let near = at(current_frame, uv + vec2<f32>(f32(x), f32(y)) * step);
            low = min(low, near);
            high = max(high, near);
        }
    }
    let past = clamp(was, low, high);
    return vec4<f32>(mix(now, past, 0.5), 1.0);
}

// The display's own frame, without the warp (the first of a pair).
@fragment
fn fs_copy(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    return vec4<f32>(at(current_frame, position.xy * params.size.zw), 1.0);
}
