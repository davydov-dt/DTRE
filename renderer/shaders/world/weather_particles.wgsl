// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A car none fall inside: from the scene into its own space, its box there.
struct CarBox {
    to_local: mat4x4<f32>,
    low: vec4<f32>,
    high: vec4<f32>,
};

// Taken after common/light_shapes.wgsl (its Light: the lit look's lamps).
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
    // x 1: snow in the wind's eddies, its flakes kept (weather_flow.wgsl);
    // y 1: the drifting snow drawn, z its first grain, w its strength.
    mode: vec4<f32>,
    // The ground round the eye: x, y its grid's first point (scene x, z),
    // z its step, w 1: there is one; its 32 x 32 heights, four to a vec4
    // (under -1e29: no ground there).
    ground: vec4<f32>,
    ground_heights: array<vec4<f32>, 256>,
    car_count: vec4<f32>,
    cars: array<CarBox, 8>,
    // The lit look (weather_particles_lit.wgsl): x 1 on, y 1 the lamps'
    // physical fall-off (physical_light_falloff), z the night's sky light
    // factor (night_ambient_scale), w how mild the weather is for big
    // flakes (0..1: calm and light snow).
    lit: vec4<f32>,
    // x the snow lying (0..1), y its reflectance: the light it throws up.
    lying: vec4<f32>,
    // The same lamps as `lamps`, as the surfaces' shaders take them.
    lights: array<Light, 8>,
    // The falling flakes' light lit once each (WeatherParticleRenderer::
    // light, vs_light): x its texture's width, y its rows, z 1 in it this frame.
    baked: vec4<f32>,
};
@group(0) @binding(0) var<uniform> u: Uniform;
// Snow in the wind's eddies: each flake's place (w 1 flying, 2 caught: not
// shown) and speed; the drifting snow's grains after them.
@group(0) @binding(1) var<storage, read> flakes: array<vec4<f32>>;
// The snow thrown up from under the trains (weather_flow.wgsl's Grain).
struct Grain {
    place: vec4<f32>,
    speed: vec4<f32>,
    look: vec4<f32>,
};
@group(0) @binding(2) var<storage, read> grains: array<Grain>;

// Vertices from this one on are the thrown-up snow's (WeatherParticleRenderer).
const powder_base: u32 = 0x08000000u;

struct Out {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) alpha: f32,
    @location(2) @interpolate(flat) snow: f32, // 0 rain, 1 snow, 2 a soft puff
    @location(3) lamp: vec3<f32>, // the headlights' light on it (display)
};

// A particle's quad as made for either look (vs_main's, vs_lit's).
struct Made {
    clip: vec4<f32>,
    uv: vec2<f32>,
    alpha: f32,
    kind: f32, // 0 rain, 1 snow, 2 a soft puff
    p: vec3<f32>, // where it is (the scene): its light is taken there
    // The lit look's falling flakes alone (made with `lit`): their shape's
    // turn (cos, sin), its width as it tumbles (< 0: mirrored) and its
    // seed; the quad in the flake's radii (its length, the streak's head's
    // and tail's middles from its start, half its width); how much of the
    // shape is drawn (0 a soft dot, too small for one; < 0 not a falling
    // flake); its brightness.
    look: vec4<f32>,
    span: vec4<f32>,
    detail: f32,
    tone: f32,
    // How much of the light behind it it lets straight through: a flake is
    // thin plates of ice, windows (the lit look's falling flakes; 0 others).
    clear: f32,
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

fn ground_height(k: u32) -> f32 {
    return u.ground_heights[k / 4u][k % 4u];
}

// The ground's height under `p` (its grid's, bilinear); none: very low.
fn ground_at(p: vec3<f32>) -> f32 {
    if (u.ground.w < 0.5) {
        return -1e30;
    }
    let g = (p.xz - u.ground.xy) / u.ground.z;
    let c = clamp(floor(g), vec2<f32>(0.0), vec2<f32>(30.0));
    let f = clamp(g - c, vec2<f32>(0.0), vec2<f32>(1.0));
    let k = u32(c.x) + u32(c.y) * 32u;
    let low = mix(ground_height(k), ground_height(k + 1u), f.x);
    let high = mix(ground_height(k + 32u), ground_height(k + 33u), f.x);
    return mix(low, high, f.y);
}

// How much of a drop at `p` the trains' cars leave: none inside one, fading
// in over 0.3 m from its box.
fn outside_cars(p: vec3<f32>) -> f32 {
    var left = 1.0;
    let cars = min(u32(u.car_count.x), 8u);
    for (var k = 0u; k < cars; k = k + 1u) {
        let r = (u.cars[k].to_local * vec4<f32>(p, 1.0)).xyz;
        let out = max(max(u.cars[k].low.xyz - r, r - u.cars[k].high.xyz), vec3<f32>(0.0));
        left = left * clamp(length(out) / 0.3, 0.0, 1.0);
    }
    return left;
}

fn hidden() -> Made {
    var made: Made;
    made.clip = vec4<f32>(2.0, 2.0, 2.0, 1.0);
    made.alpha = 0.0;
    return made;
}

// The lit look's flake sizes (radius, m) from a random 0..1: many small, few
// large, as snowflakes are (an exponential spread of sizes, Gunn and
// Marshall's), cut off at the largest; some 1.1 cm on average as the flakes
// were before (0.7 .. 1.7 cm then, all as many), the largest 2.35 cm, in a
// calm light snow (u.lit.w) 1.35 cm and 3.6 cm: big wet flakes.
fn flake_radius(r: f32) -> f32 {
    let most = mix(1.6, 2.6, clamp(u.lit.w, 0.0, 1.0));
    let x = -log(max(1.0 - r * (1.0 - exp(-most)), 1e-6));
    return 0.0035 + 0.0125 * x;
}

// The lit look's flake's own look from its randoms at time `t`: how opaque
// (0.4 .. 1, most nearly so), how bright (+-20 %), its shape's turn (slow,
// each its own way and pace) and mirror, and its tumbling: a flat flake
// turning over is seen narrower and wider, a little dimmer and brighter,
// once to three times a second.
fn flake_look(made: Made, h3: vec4<f32>, h5: vec4<f32>, t: f32) -> Made {
    var m = made;
    m.alpha = m.alpha * (1.0 - 0.6 * h3.y * h3.y * h3.y);
    let turn = 6.2831853 * h3.w + (h5.x - 0.5) * 2.4 * t;
    let tumble = abs(cos(3.14159265 * (1.0 + 2.0 * h5.z) * t + 6.2831853 * h5.w));
    let width = 0.65 + 0.35 * tumble;
    m.look = vec4<f32>(cos(turn), sin(turn), select(width, -width, h5.y > 0.5), fract(h5.y * 2.0));
    m.tone = (0.8 + 0.4 * h3.z) * (0.92 + 0.08 * tumble);
    return m;
}

// The particle `vertex` is a corner of: `lit` the lit look's flakes (their
// sizes, shapes, flutter and sub-pixel coverage), else as RTS's look has them.
fn make(vertex: u32, lit: bool) -> Made {
    let i = vertex / 6u;
    let corner = vertex % 6u;
    if (i >= powder_base) {
        return powder_vertex(i - powder_base, corner);
    }
    // The drifting snow's grains: small, along the ground (weather_flow.wgsl's cs_drift).
    let drifting = u.mode.y > 0.5 && i >= u32(u.mode.z);
    let h = hash(i);
    let h2 = hash(i + 7919u);
    let snow = u.flow.w > 0.5 || drifting;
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
    var p = u.eye.xyz + (fract((raw - u.eye.xyz) / box) - vec3<f32>(0.5)) * box;
    // Snow in the wind's eddies: where the air has carried it, at its speed
    // (its tumbling in it).
    if (snow && (u.mode.x > 0.5 || drifting)) {
        let kept = flakes[2u * i];
        if (kept.w < 0.5 || kept.w > 1.5) {
            return hidden();
        }
        p = kept.xyz;
        v = flakes[2u * i + 1u].xyz;
        drift_v = vec3<f32>(0.0);
    }
    // The lit look's falling flakes: their flutter, a small fast sway of a
    // few centimetres at some 2 .. 2.6 times a second on top of the air's,
    // each its own (shown only: the flakes kept in the eddies keep their
    // places).
    let fine = lit && snow && !drifting;
    var h3 = vec4<f32>(0.0);
    var h5 = vec4<f32>(0.0);
    if (fine) {
        h3 = hash(i + 104729u);
        let h4 = hash(i + 15485863u);
        h5 = hash(i + 32452843u);
        let w1 = 12.566371 + 3.769911 * h4.x;
        let w2 = 12.566371 + 3.769911 * h4.w;
        let reach = 0.015 + 0.025 * h4.z;
        p = p + vec3<f32>(sin(t * w1 + 6.2831853 * h4.y), 0.4 * sin(t * w2 + 6.2831853 * h4.z), cos(t * w2 + 6.2831853 * h4.y)) * reach;
    }
    let rel = v - u.eye_vel.xyz;
    // Fading in near the eye and out at the box's edge.
    let away = length(p - u.eye.xyz);
    var fade = clamp((away - 0.35) / 0.6, 0.0, 1.0) * clamp((u.params.x - away) / (u.params.x * 0.35), 0.0, 1.0);
    // None under the ground (seen from beneath it, in a tunnel; the user
    // 2026-12-09: "a great many flakes under the ground"), none inside the
    // trains' cars (seen through their windows, and passing out through
    // their walls as the train ran: the user 2026-12-09).
    if (!drifting) {
        if (p.y < ground_at(p) - 0.3) {
            return hidden();
        }
        fade = fade * outside_cars(p);
    }
    // None inside the cab he is in (its glass stops them).
    if (u.room_lower.w > 0.5) {
        let r = (u.to_room * vec4<f32>(p, 1.0)).xyz;
        if (all(r > u.room_lower.xyz - vec3<f32>(0.05)) && all(r < u.room_upper.xyz + vec3<f32>(0.05))) {
            fade = 0.0;
        }
    }
    if (drifting) {
        fade = fade * u.mode.w;
    }
    if (fade <= 0.0) {
        return hidden();
    }

    let right = vec3<f32>(u.view[0][0], u.view[1][0], u.view[2][0]);
    let up = vec3<f32>(u.view[0][1], u.view[1][1], u.view[2][1]);
    var a: vec3<f32>;
    var b: vec3<f32>;
    var width: f32;
    var head = 0.0;
    var tail = 0.0;
    var clear = 0.0;
    if (drifting) {
        // A wisp of snow blown along the ground: soft, drawn out along its
        // flight (some 0.3 .. 1.2 m), a little brighter than the snow lying.
        let along = select(right, normalize(rel), length(rel) > 0.1);
        let half_length = 0.15 + 0.45 * h.y;
        return quad(p + along * half_length, p - along * half_length, 0.06 + 0.1 * h2.y, fade * 0.35, corner, 2.0, p, false, 0.0, 0.0);
    }
    if (snow) {
        // Finer than they were (1.2 .. 2.8 cm; testers 2026-11-23); the lit
        // look's many small, few large (flake_radius).
        var r = 0.007 + 0.01 * h2.y;
        if (fine) {
            r = flake_radius(h3.x);
        }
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
            // Outward by how far aside of the eye it is, full from 1.5 m:
            // the air parts before the nose smoothly. A side by the sign
            // alone split the snow down the middle of the view, its two
            // halves streaked apart, the seam going with the head (the user
            // 2026-12-09; plainest in a headlight close to the eye).
            let off = p - u.eye.xyz;
            let outward = clamp(dot(off, aside) / 1.5, -1.0, 1.0);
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
        head = r;
        tail = r + stretch;
        if (fine) {
            // A streak's point is covered for the flake's own length of
            // the exposure's: as faint (else opaque rods in a wind), at
            // least a quarter (the streaks flying at the windscreen seen).
            fade = fade * max(2.0 * r / (2.0 * r + stretch), 0.25);
            // Its plates let the light behind through: most in the small
            // single crystals, least in the big clumps of many.
            clear = mix(0.6, 0.25, smoothstep(0.004, 0.025, r));
        }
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
    let made = quad(a, b, width, fade, corner, select(0.0, 1.0, snow), p, fine, head, tail);
    if (fine && made.alpha > 0.0) {
        var m = flake_look(made, h3, h5, t);
        m.clear = clear;
        return m;
    }
    return made;
}

// The headlights' beams (RTS's look): a flake or drop inside a cone shines
// in its colour, brightest near the lamp, softly to the cone's edge and its
// reach.
fn rts_lamps(p: vec3<f32>) -> vec3<f32> {
    var lamp = vec3<f32>(0.0);
    let lamps = min(u32(u.lamp_count.x), 8u);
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
    return lamp;
}

@vertex
fn vs_main(@builtin(vertex_index) vertex: u32) -> Out {
    let made = make(vertex, false);
    var out: Out;
    out.clip = made.clip;
    out.uv = made.uv;
    out.alpha = made.alpha;
    out.snow = made.kind;
    if (made.alpha > 0.0) {
        out.lamp = rts_lamps(made.p);
    }
    return out;
}

// A streak from `a` to `b` so wide (m; at least a pixel, its light shrinking
// with it), lit where `p` is. `fine`: a lit look's falling flake, `head` its
// radius and `tail` that and its streak (m): at least 1.5 pixels each way
// (no pixel's middle missed: no sparkle), the light shrinking as the area
// it covers, a flake drawn at least as long as it is wide (one flying at the
// eye is seen round).
fn quad(a: vec3<f32>, b: vec3<f32>, width: f32, alpha: f32, corner: u32, kind: f32, p: vec3<f32>, fine: bool, head: f32,
        tail: f32) -> Made {
    var made: Made;
    made.kind = kind;
    made.p = p;
    made.look = vec4<f32>(1.0, 0.0, 1.0, 0.0);
    made.detail = -1.0;
    made.tone = 1.0;
    var fade = alpha;
    let ca = u.view_projection * vec4<f32>(a, 1.0);
    let cb = u.view_projection * vec4<f32>(b, 1.0);
    if (ca.w < 0.05 || cb.w < 0.05) {
        return hidden();
    }
    var na = ca.xy / ca.w;
    var nb = cb.xy / cb.w;
    // The width in pixels (at least one, its light shrinking with it).
    let pixels_per_unit = u.eye_vel.w * u.params.w * 0.5;
    let wa = width * pixels_per_unit / ca.w;
    let wb = width * pixels_per_unit / cb.w;
    var wpx = max(max(wa, wb), 1.0);
    let aspect = u.params.z;
    var dir = nb - na;
    var d2 = vec2<f32>(dir.x * aspect, dir.y);
    if (fine) {
        let own = 0.5 * (wa + wb);
        wpx = max(own, 1.5);
        let along = length(d2) * u.params.w * 0.5;
        let drawn = max(max(along, own), 1.5);
        let ext = 0.5 * (drawn - along);
        fade = fade * (own / wpx) * (max(along, own) / drawn);
        // In the flake's radii: the quad's length, the head's and the
        // tail's middles from its start, half its width.
        let k = 2.0 / max(own, 1e-4);
        let total = max(head + tail, 1e-6);
        made.span = vec4<f32>(drawn * k, (ext + along * head / total) * k, (ext + along * tail / total) * k, wpx * 0.5 * k);
        made.detail = smoothstep(1.5, 3.5, own);
        if (ext > 0.0) {
            let way = select(vec2<f32>(0.0, 1.0), d2 / max(length(d2), 1e-9), length(d2) > 1e-6);
            let shift = vec2<f32>(way.x / aspect, way.y) * (ext * 2.0 / u.params.w);
            na = na - shift;
            nb = nb + shift;
            dir = nb - na;
            d2 = vec2<f32>(dir.x * aspect, dir.y);
        }
    } else {
        fade = fade * sqrt(min((wa + wb) * 0.5 / wpx, 1.0));
    }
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
    made.clip = vec4<f32>((n + offset * side) * c.w, c.z, c.w);
    made.uv = vec2<f32>(side, select(-1.0, 1.0, at_b));
    made.alpha = fade;
    return made;
}

// The snow thrown up from under the trains: grains streaked by their speed
// as the flakes, soft puffs growing as they thin; gone at their life's end.
fn powder_vertex(k: u32, corner: u32) -> Made {
    let g = grains[k];
    let age = g.place.w;
    let life = g.speed.w;
    if (age >= life || life <= 0.0) {
        return hidden();
    }
    let p = g.place.xyz;
    let t = age / life;
    let puff = g.look.z > 0.5;
    let away = length(p - u.eye.xyz);
    var fade = clamp((away - 0.35) / 0.6, 0.0, 1.0);
    if (u.room_lower.w > 0.5) {
        let r = (u.to_room * vec4<f32>(p, 1.0)).xyz;
        if (all(r > u.room_lower.xyz - vec3<f32>(0.05)) && all(r < u.room_upper.xyz + vec3<f32>(0.05))) {
            fade = 0.0;
        }
    }
    let strength = g.look.y;
    let up = vec3<f32>(u.view[0][1], u.view[1][1], u.view[2][1]);
    if (puff) {
        // Growing from its size to some four times it, thinning out.
        let r = g.look.x * (1.0 + 3.0 * sqrt(t));
        fade = fade * clamp((away - r) / (r + 1.0), 0.0, 1.0) * strength * 0.4 * (1.0 - t) * (1.0 - t) * min(age / 0.12, 1.0);
        if (fade <= 0.002) {
            return hidden();
        }
        return quad(p + up * r, p - up * r, r * 2.0, fade, corner, 2.0, p, false, 0.0, 0.0);
    }
    fade = fade * strength * pow(1.0 - t, 1.5) * min(age / 0.08, 1.0);
    if (fade <= 0.002) {
        return hidden();
    }
    let r = g.look.x;
    let flight = g.speed.xyz - u.eye_vel.xyz;
    let along = select(up, normalize(flight), length(flight) > 0.1);
    let stretch = min(length(flight) * (1.0 / 60.0), 0.8);
    return quad(p + along * r, p - along * (r + stretch), r * 2.0, fade, corner, 1.0, p, false, 0.0, 0.0);
}

fn encode(colour: vec3<f32>) -> vec3<f32> {
    return select(colour, pow(max(colour, vec3<f32>(0.0)), vec3<f32>(2.2)), u.light.w > 0.5);
}

// How much of the pixel the flake or drop covers.
fn particle_alpha(input: Out) -> f32 {
    if (input.snow > 1.5) {
        // A soft puff: thickest in its middle, nothing at its edge.
        let r = length(input.uv);
        let soft = 1.0 - smoothstep(0.0, 1.0, r);
        return soft * soft * input.alpha;
    }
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
