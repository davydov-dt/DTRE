// AMD FidelityFX Super Resolution 1's job (EASU + RCAS), in one pass: an
// edge-aware spatial upscale of the low-resolution frame into the window,
// then a light adaptive sharpen. WGSL, so every wgpu backend has it.
struct Params {
    input: vec4<f32>,   // width, height, 1 / width, 1 / height
    output: vec4<f32>,  // width, height, 1 / width, 1 / height
    tuning: vec4<f32>,  // x: sharpening
};

@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var linear_sampler: sampler;
@group(0) @binding(2) var<uniform> params: Params;

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    let uv = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));
    return vec4<f32>(uv * 2.0 - 1.0, 0.0, 1.0);
}

fn texel_at(uv: vec2<f32>) -> vec3<f32> {
    return textureSampleLevel(source, linear_sampler, uv, 0.0).rgb;
}

fn luma(c: vec3<f32>) -> f32 {
    return dot(c, vec3<f32>(0.2126, 0.7152, 0.0722));
}

// A Catmull-Rom weight, the four taps about a point.
fn cubic(x: f32) -> f32 {
    let a = abs(x);
    if (a < 1.0) {
        return (1.5 * a - 2.5) * a * a + 1.0;
    }
    if (a < 2.0) {
        return ((-0.5 * a + 2.5) * a - 4.0) * a + 2.0;
    }
    return 0.0;
}

// The low-resolution picture at `uv`, interpolated with a Catmull-Rom
// kernel: smoother than bilinear, its edges kept (the EASU side).
fn cubic_at(uv: vec2<f32>) -> vec3<f32> {
    let p = uv * params.input.xy - vec2<f32>(0.5);
    let base = floor(p);
    let f = p - base;
    var total = vec3<f32>(0.0);
    var weight = 0.0;
    for (var y = -1; y <= 2; y = y + 1) {
        let wy = cubic(f.y - f32(y));
        for (var x = -1; x <= 2; x = x + 1) {
            let wx = cubic(f.x - f32(x));
            let w = wx * wy;
            let at = (base + vec2<f32>(f32(x), f32(y)) + vec2<f32>(0.5)) * params.input.zw;
            total = total + texel_at(at) * w;
            weight = weight + w;
        }
    }
    return total / max(weight, 1e-5);
}

@fragment
fn fs_main(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
    let uv = position.xy * params.output.zw;
    let base = cubic_at(uv);
    // RCAS's cross: the neighbours at the output's scale. The sharpening
    // follows the local contrast, so flat sky and dark bodywork stay calm.
    let step = params.output.zw;
    let left = texel_at(uv - vec2<f32>(step.x, 0.0));
    let right = texel_at(uv + vec2<f32>(step.x, 0.0));
    let up = texel_at(uv - vec2<f32>(0.0, step.y));
    let down = texel_at(uv + vec2<f32>(0.0, step.y));
    let cross = (left + right + up + down) * 0.25;
    let contrast = clamp(abs(luma(right) - luma(left)) + abs(luma(down) - luma(up)), 0.0, 1.0);
    let sharpened = base + (base - cross) * params.tuning.x * (0.35 + 0.65 * contrast);
    // A soft clamp: the HDR tone curve has already made the picture, so
    // only the sharpening's overshoot is cut.
    return vec4<f32>(clamp(sharpened, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}
