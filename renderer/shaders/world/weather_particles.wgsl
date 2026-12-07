
struct Uniform {
    view_projection: mat4x4<f32>,
    view: mat4x4<f32>,
    eye: vec4<f32>,
    flow: vec4<f32>,
    eye_vel: vec4<f32>,
    light: vec4<f32>,
    params: vec4<f32>,
    to_room: mat4x4<f32>,
    room_lower: vec4<f32>,
    room_upper: vec4<f32>,
    origin: vec4<f32>,
    lamps: array<vec4<f32>, 24>, // per lamp: apex, reach; axis, tangent (< 0: a sphere); colour
    lamp_count: vec4<f32>,
};
@group(0) @binding(0) var<uniform> u: Uniform;

struct Out {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) alpha: f32,
    @location(2) @interpolate(flat) snow: f32,
    @location(3) lamp: vec3<f32>, // the headlights' light on it (display)
};

fn hash(n: u32) -> vec4<f32> {
    var x = n * 747796405u + 2891336453u;
    var r: vec4<f32>;
    for (var k = 0u; k < 4u; k = k + 1u) {
        x = (x ^ (x >> 16u)) * 2246822519u;
        x = (x ^ (x >> 13u)) * 3266489917u;
        x = x ^ (x >> 16u);
        r[k] = f32(x & 0xFFFFFFu) / 16777216.0;
    }
    return r;
}

@vertex
fn vs_main(@builtin(vertex_index) vertex: u32) -> Out {
    var out: Out;
    let i = vertex / 6u;
    let corner = vertex % 6u;
    let h = hash(i);
    let h2 = hash(i + 7919u);
    let snow = u.flow.w > 0.5;
    out.snow = select(0.0, 1.0, snow);
    let t = u.eye.w;
    let half = vec3<f32>(u.params.x, u.params.y, u.params.x);
    let box = half * 2.0;
    // Its own fall: rain 7..9.5 m/s, snow 0.7..1.4 m/s tumbling.
    var v = u.flow.xyz;
    var drift = vec3<f32>(0.0);
    var drift_v = vec3<f32>(0.0);
    if (snow) {
        v.y = v.y - (0.7 + 0.7 * h.w);
        let ph = h2.xyz * 6.2831853;
        let sway = 0.25 + 0.3 * h2.z;
        let wx = 0.9 + h2.w;
        let wz = 0.7 + h2.w * 0.8;
        drift = vec3<f32>(sin(t * wx + ph.x), 0.0, cos(t * wz + ph.y)) * sway;
        // Its tumbling's own speed: the streak follows it too.
        drift_v = vec3<f32>(cos(t * wx + ph.x) * wx, 0.0, -sin(t * wz + ph.y) * wz) * sway;
    } else {
        v.y = v.y - (7.0 + 2.5 * h.w);
    }
    let raw = h.xyz * box + v * t + drift - u.origin.xyz;
    let p = u.eye.xyz + (fract((raw - u.eye.xyz) / box) - vec3<f32>(0.5)) * box;
    let rel = v - u.eye_vel.xyz;
    // Fading in near the eye and out at the box's edge.
    let away = length(p - u.eye.xyz);
    var fade = clamp((away - 0.35) / 0.6, 0.0, 1.0) * clamp((u.params.x - away) / (u.params.x * 0.35), 0.0, 1.0);
    // None inside the cab he is in (its glass stops them).
    if (u.room_lower.w > 0.5) {
        let r = (u.to_room * vec4<f32>(p, 1.0)).xyz;
        if (all(r > u.room_lower.xyz - vec3<f32>(0.05)) && all(r < u.room_upper.xyz + vec3<f32>(0.05))) {
            fade = 0.0;
        }
    }
    if (fade <= 0.0) {
        out.clip = vec4<f32>(2.0, 2.0, 2.0, 1.0);
        out.alpha = 0.0;
        return out;
    }

    let right = vec3<f32>(u.view[0][0], u.view[1][0], u.view[2][0]);
    let up = vec3<f32>(u.view[0][1], u.view[1][1], u.view[2][1]);
    var a: vec3<f32>;
    var b: vec3<f32>;
    var width: f32;
    if (snow) {
        // Finer than they were (1.2 .. 2.8 cm; testers 2026-11-23).
        let r = 0.007 + 0.01 * h2.y;
        // On the move the air thrown aside by the train carries them a
        // little out from its way, each its own (up to some 15 degrees,
        // a few a little up or down): the streaks fan out to the sides,
        // not all straight back (the user 2026-12-05).
        var flight = rel + drift_v;
        let ground = vec2<f32>(u.eye_vel.x, u.eye_vel.z);
        let pace = length(ground);
        if (pace > 0.5) {
            let ahead = ground / pace;
            let aside = vec3<f32>(-ahead.y, 0.0, ahead.x);
            let off = p - u.eye.xyz;
            let outward = select(-1.0, 1.0, dot(off, aside) >= 0.0);
            let spread = pace * (0.04 + 0.22 * h.y);
            flight = flight + aside * outward * spread + vec3<f32>(0.0, (h2.x - 0.5) * 0.12 * pace, 0.0);
        }
        let along = select(up, normalize(flight), length(flight) > 0.1);
        // Drawn out by the speed against it: a 1/60 s exposure, at most
        // 0.8 m (on the move, streaks flying at the eye, a blizzard's).
        let stretch = min(length(flight) * (1.0 / 60.0), 0.8);
        a = p + along * r;
        b = p - along * (r + stretch);
        width = r * 2.0;
    } else {
        // A 1/40 s exposure, at most 3 m.
        var trail = rel * (1.0 / 40.0);
        let l = length(trail);
        if (l > 3.0) {
            trail = trail * (3.0 / l);
        }
        a = p;
        b = p - trail;
        width = 0.004 + 0.003 * h2.y; // wider than a drop: its blur
    }
    let ca = u.view_projection * vec4<f32>(a, 1.0);
    let cb = u.view_projection * vec4<f32>(b, 1.0);
    if (ca.w < 0.05 || cb.w < 0.05) {
        out.clip = vec4<f32>(2.0, 2.0, 2.0, 1.0);
        out.alpha = 0.0;
        return out;
    }
    let na = ca.xy / ca.w;
    let nb = cb.xy / cb.w;
    // The width in pixels (at least one, its light shrinking with it).
    let pixels_per_unit = u.eye_vel.w * u.params.w * 0.5;
    let wa = width * pixels_per_unit / ca.w;
    let wb = width * pixels_per_unit / cb.w;
    let wpx = max(max(wa, wb), 1.0);
    fade = fade * sqrt(min((wa + wb) * 0.5 / wpx, 1.0));
    var dir = nb - na;
    let aspect = u.params.z;
    var d2 = vec2<f32>(dir.x * aspect, dir.y);
    if (length(d2) < 1e-6) {
        d2 = vec2<f32>(0.0, 1.0);
    }
    let n2 = normalize(vec2<f32>(-d2.y, d2.x));
    let offset = vec2<f32>(n2.x / aspect, n2.y) * (wpx / u.params.w);
    // Corners: 0 a-, 1 a+, 2 b+, 3 a-, 4 b+, 5 b-.
    let at_b = corner == 2u || corner == 4u || corner == 5u;
    let side = select(-1.0, 1.0, corner == 1u || corner == 2u || corner == 4u);
    let c = select(ca, cb, at_b);
    let n = select(na, nb, at_b);
    out.clip = vec4<f32>((n + offset * side) * c.w, c.z, c.w);
    out.uv = vec2<f32>(side, select(-1.0, 1.0, at_b));
    out.alpha = fade;
    // The headlights' beams: a flake or drop inside a cone shines in its
    // colour, brightest near the lamp, softly to the cone's edge and its reach.
    var lamp = vec3<f32>(0.0);
    let lamps = u32(u.lamp_count.x);
    for (var k = 0u; k < lamps; k = k + 1u) {
        let apex = u.lamps[k * 3u];
        let axis = u.lamps[k * 3u + 1u];
        let v = p - apex.xyz;
        if (axis.w < 0.0) {
            // A lamp shining every way: brighter towards it, out at its reach.
            let d = length(v);
            if (d >= apex.w) {
                continue;
            }
            let near = 1.0 - d / apex.w;
            lamp = lamp + u.lamps[k * 3u + 2u].xyz * near * near * 3.0;
            continue;
        }
        let along = dot(v, axis.xyz);
        if (along <= 0.0 || along >= apex.w) {
            continue;
        }
        let off = length(v - axis.xyz * along) / max(along * axis.w, 1e-3);
        let edge = max(1.0 - smoothstep(0.4, 1.0, off), 0.2 * exp(-max(off - 0.8, 0.0) * 1.6));
        let reach = 1.0 - along / apex.w;
        lamp = lamp + u.lamps[k * 3u + 2u].xyz * edge * reach * (6.0 / (1.0 + along * 0.12));
    }
    out.lamp = lamp;
    return out;
}

fn encode(colour: vec3<f32>) -> vec3<f32> {
    return select(colour, pow(max(colour, vec3<f32>(0.0)), vec3<f32>(2.2)), u.light.w > 0.5);
}

// How much of the pixel the flake or drop covers.
fn particle_alpha(input: Out) -> f32 {
    if (input.snow > 0.5) {
        // A soft disk.
        let r = length(input.uv);
        return (1.0 - smoothstep(0.35, 1.0, r)) * 0.9 * input.alpha;
    }
    // A thin streak, soft across, its ends fading.
    let across = 1.0 - abs(input.uv.x);
    let along = 1.0 - abs(input.uv.y);
    return across * smoothstep(0.0, 0.35, along) * 0.55 * input.alpha;
}

@fragment
fn fs_main(input: Out) -> @location(0) vec4<f32> {
    let a = particle_alpha(input);
    if (a <= 0.002) {
        discard;
    }
    // The scene's light (dark at night) and the beams'.
    let colour = min(u.light.xyz * 1.1 + input.lamp, vec3<f32>(1.0));
    return vec4<f32>(encode(colour) * a, a);
}

// The temporal AA's and DLSS's mask (WeatherParticleRenderer::render_mask):
// how much of this frame's pixel to take over the history where a drop or
// a flake is. They have no motion of their own, so the history kept them
// smeared and faint (testers 2026-11-30: the rain smoothed away).
@fragment
fn fs_mask(input: Out) -> @location(0) vec4<f32> {
    let a = particle_alpha(input);
    if (a <= 0.002) {
        discard;
    }
    return vec4<f32>(clamp(a * 2.5, 0.0, 1.0));
}
