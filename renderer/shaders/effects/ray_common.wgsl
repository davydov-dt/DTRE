// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// What the passes tracing rays from the camera's pre-pass depth share
// (effects/ray_shadow, effects/ray_sky): the uniform, the depth, the ray
// scene (ray_scene.hpp), the cut-outs' masks, the instances' owners; a
// pixel's world point and surface normal; the light a ray lets by.

@group(0) @binding(0) var<uniform> effects: Effects;
@group(0) @binding(1) var scene_depth: texture_depth_2d;
@group(0) @binding(2) var ray_scene: acceleration_structure;
// The cut-outs (ray_scene.hpp): each cut-out texture's alpha a layer, each
// cut-out geometry's corners' UVs, and by geometry (an instance's custom data
// its first) an entry: x its UVs' first; y its layer (bits 0-15; 0xFFFFFFFF:
// opaque), cut-off (bits 16-23: an 8-bit alpha a texel casts over, as the
// drawing's, formats::cutoff_byte) and kind (bits 24-31: 0 a mask, 1
// transmission, its layer the alpha as it is); z a transmission's RGB. Then
// `hit`, the surface a ray meets (effects/ray_hit, RayScene::entry_words).
struct RayEntry {
    cut: vec4<u32>,
    hit: vec4<u32>,
};
@group(0) @binding(7) var cut_out_masks: texture_2d_array<f32>;
@group(0) @binding(8) var<storage, read> cut_out_uvs: array<vec2<f32>>;
@group(0) @binding(9) var<storage, read> cut_out_table: array<RayEntry>;
// Each instance's owner (RayScene::owners): a lamp's own model lets its ray
// by (lamp_skips_own_model, as its shadow map is drawn without it: a lamp
// whose place is inside its body threw the body's shadow all round,
// testers 2026-11-29: Novokuznetsk's station square from afar).
@group(0) @binding(10) var<storage, read> instance_owners: array<u32>;

// A candidate's texture alpha (0..1) at its hit.
fn cut_out_alpha(c: RayIntersection, entry: vec4<u32>) -> f32 {
    let first = entry.x + c.primitive_index * 3u;
    let b = c.barycentrics;
    let uv = cut_out_uvs[first] * (1.0 - b.x - b.y) + cut_out_uvs[first + 1u] * b.x + cut_out_uvs[first + 2u] * b.y;
    // Between the four nearest texels (wrapping), as the drawing filters
    // it: the nearest one alone cut a mask's edge (a cab's curtain close
    // up) into texel squares in its shadow (testers 2026-11-29).
    let size = vec2<i32>(textureDimensions(cut_out_masks));
    let layer = entry.y & 0xFFFFu;
    let at = (uv - floor(uv)) * vec2<f32>(size) - vec2<f32>(0.5);
    let corner = floor(at);
    let f = at - corner;
    let t0 = (vec2<i32>(corner) % size + size) % size;
    let t1 = (t0 + vec2<i32>(1)) % size;
    let m00 = textureLoad(cut_out_masks, vec2<i32>(t0.x, t0.y), layer, 0).r;
    let m10 = textureLoad(cut_out_masks, vec2<i32>(t1.x, t0.y), layer, 0).r;
    let m01 = textureLoad(cut_out_masks, vec2<i32>(t0.x, t1.y), layer, 0).r;
    let m11 = textureLoad(cut_out_masks, vec2<i32>(t1.x, t1.y), layer, 0).r;
    return mix(mix(m00, m10, f.x), mix(m01, m11, f.x), f.y);
}

// Past this many metres from the eye the cut-outs' textures are not read: a
// mask solid, a transmission all of its colour (a shadow's holes there a
// pixel or so). Letting the masks by there instead cost more (2026-11-27): a
// ray let by went on through every tree.
const cut_out_reach = 60.0;
// Transmissions a ray takes at most; past them it counts as blocked (no
// light leaking through a row of glass), as when next to none is left.
const most_layers = 4u;
// The world point (the effects' space) of pixel `p`.
fn world_at(p: vec2<i32>, size: vec2<f32>) -> vec3<f32> {
    let d = textureLoad(scene_depth, p, 0);
    let uv = (vec2<f32>(p) + vec2<f32>(0.5)) / size;
    let ndc = vec4<f32>(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    let v = effects.inv_projection * ndc;
    let view_point = v.xyz / v.w;
    // The view is rigid: its inverse is the transposed rotation.
    let r = mat3x3<f32>(effects.view[0].xyz, effects.view[1].xyz, effects.view[2].xyz);
    return transpose(r) * (view_point - effects.view[3].xyz);
}

// Whether, of pixel `p`'s two neighbours on `axis` ((1, 0) or (0, 1)), the
// one after it is on its surface rather than the one before; `at` its place
// on the axis, `last` the axis's last pixel. The depth goes straight over the
// screen on a flat face: the side whose two pixels carry on to `p` in a
// straight line is its face. The nearer one alone, by a face's edge, was the
// other face's as often: a normal between the two, and an edge's pixels were
// taken as facing away from the sun (2026-12-25). Neither side straight, or
// both (a thing two pixels thin, the middle of a face): the nearer.
fn surface_goes_on(p: vec2<i32>, axis: vec2<i32>, at: i32, last: i32) -> bool {
    // At the frame's edge the one inside it (the pixel itself as its own
    // neighbour, nearest of all, gave no normal: the first and last rows
    // and columns took the sky's and their light was wrong, testers
    // 2026-11-29).
    if (at == 0) { return true; }
    if (at == last) { return false; }
    let d = textureLoad(scene_depth, p, 0);
    let after = textureLoad(scene_depth, p + axis, 0);
    let before = textureLoad(scene_depth, p - axis, 0);
    if (at > 1 && at < last - 1) {
        let after_off = abs(2.0 * after - textureLoad(scene_depth, p + 2 * axis, 0) - d);
        let before_off = abs(2.0 * before - textureLoad(scene_depth, p - 2 * axis, 0) - d);
        if (min(after_off, before_off) < 0.1 * max(after_off, before_off)) { return after_off < before_off; }
    }
    return abs(after - d) < abs(before - d);
}

// The surface's normal at pixel `p` (its world point `world`) from the
// neighbours on its surface on each axis (surface_goes_on), facing the eye.
//
// The two steps to the neighbours made unit before their cross product: a
// surface a metre or so from the eye has them a millimetre long, their
// product's square some 1e-12, and under a fixed least (1e-12) the normal
// was taken as up, turned to face the eye: down above the eye's height, up
// below it. A cab's walls, a car's side close by took no ray to the sun
// above the eye's height (the maps' shadow, without what the rays cast:
// lit through the roof) and a line followed the eye's height, lower as the
// driver sat down, further as the view zoomed in (testers 2026-12-02). No
// normal at all: the eye's way (as a thin thing's, effects/ray_sky).
fn surface_normal(p: vec2<i32>, world: vec3<f32>, size: vec2<f32>) -> vec3<f32> {
    let last = vec2<i32>(size) - 1;
    var dx: vec3<f32>;
    if (surface_goes_on(p, vec2<i32>(1, 0), p.x, last.x)) {
        dx = world_at(p + vec2<i32>(1, 0), size) - world;
    } else {
        dx = world - world_at(p - vec2<i32>(1, 0), size);
    }
    var dy: vec3<f32>;
    if (surface_goes_on(p, vec2<i32>(0, 1), p.y, last.y)) {
        dy = world_at(p + vec2<i32>(0, 1), size) - world;
    } else {
        dy = world - world_at(p - vec2<i32>(0, 1), size);
    }
    let to_eye = normalize(effects.eye.xyz - world);
    let lx = dot(dx, dx);
    let ly = dot(dy, dy);
    if (lx <= 0.0 || ly <= 0.0) { return to_eye; }
    let n = cross(dy * inverseSqrt(ly), dx * inverseSqrt(lx));
    // Along one line (the two steps one way): none either.
    if (dot(n, n) < 1e-8) { return to_eye; }
    let unit = normalize(n);
    return select(-unit, unit, dot(unit, to_eye) >= 0.0);
}

// Where a shadow's ray towards `towards` starts from a surface's point
// `world` (its normal `n`), and how far along the ray that is (w).
//
// The point lies on the very face drawn, the rays' too near the eye: off it
// by the depth's and the scene's rounding is enough, a millimetre and half a
// pixel's size there (`pixel`). From afar (20 m and on) the body drawn may be
// a farther distance level's, a few centimetres inside or outside the rays'
// (always the nearest one): there 2 cm and a pixel, along the ray too. Until
// 2026-12-25 so far off everywhere: in a cab the ray began 4 cm on, past what
// was to stop it: knobs, buttons and nuts lower than that threw no shadow on
// their panel, the higher ones' began away from their foot, and in the corner
// of two parts a strip was lit (testers). By a share of the distance alone
// (0.002 and 0.003 of it, metres at 300 m) the shadows moved: a lamp's seemed
// nearer the eye and higher from afar (testers 2026-11-29, Novokuznetsk's
// station square).
//
// `loose` 1: as far off as from afar at any distance.
fn shadow_start(world: vec3<f32>, n: vec3<f32>, to_eye: vec3<f32>, towards: vec3<f32>, far: f32, pixel: f32, loose: f32) -> vec4<f32> {
    let from_afar = max(loose, smoothstep(10.0, 20.0, far));
    let off = mix(0.02 * clamp(far / 20.0, 0.05, 1.0) + 0.5 * pixel, 0.02 + pixel, from_afar);
    let along = (0.02 + pixel) * from_afar;
    return vec4<f32>(world + n * off + to_eye * (0.25 * pixel) + towards * along, along);
}

// The light let by between `origin` and `origin + towards * reach`, RGB: 0
// blocked (an opaque hit, a mask's candidate where its texture is over the
// cut-off: confirmed, 4 ends the ray there), else each transmission's
// mix(1, its colour, its alpha) (glass), once a geometry of an instance (a
// pane's two faces, a car's windows on both sides darken once). `far`: no
// texture read. (The opaque first in a ray of their own and the cut-outs in
// another cost more, 2026-11-27: most rays meet nothing and went through the
// scene twice.)
fn light_through(origin: vec3<f32>, towards: vec3<f32>, reach: f32, far: bool, own: u32) -> vec3<f32> {
    let meets = ray_meets(origin, towards, reach, far, own, false, ray_mask_shadows);
    return select(meets.through, vec3<f32>(0.0), meets.at >= 0.0);
}

// What a ray meets (light_through's): the light let by up to it (glass's
// colours) and how far it went to it, -1 nothing. `nearest`: the nearest
// thing it meets (the light thrown back takes that point's light); else
// the first found, as a shadow needs (cheaper: the search ends there).
// What it met (effects/ray_hit): its entry in the cut-outs' table, its
// triangle, the world into its BLAS's own space.
struct RayMeets {
    through: vec3<f32>,
    at: f32,
    entry: u32,
    primitive: u32,
    to_object: mat4x3<f32>,
}

// `sees`: which instances (RayScene::add). What bones hold stands in the
// scene as at rest: a mirror takes it so, but a shadow or the sky's light by
// rays would lay the resting figure's shade on the moving one: its shadow
// comes from the maps (DepthCasters::untraced).
const ray_mask_all: u32 = 0xFFu;
const ray_mask_shadows: u32 = 1u;

fn ray_meets(origin: vec3<f32>, towards: vec3<f32>, reach: f32, far: bool, own: u32, nearest: bool, sees: u32) -> RayMeets {
    let unmoved = mat4x3<f32>(vec3<f32>(1.0, 0.0, 0.0), vec3<f32>(0.0, 1.0, 0.0), vec3<f32>(0.0, 0.0, 1.0), vec3<f32>(0.0));
    if (reach <= 0.0) { return RayMeets(vec3<f32>(1.0), -1.0, 0u, 0u, unmoved); }
    var rq: ray_query;
    // 4: the search ends at the first hit (RAY_FLAG_TERMINATE_ON_FIRST_HIT).
    rayQueryInitialize(&rq, ray_scene, RayDesc(select(4u, 0u, nearest), sees, 0.0, reach, origin, towards));
    var through = vec3<f32>(1.0);
    var layers = 0u;
    var seen = array<vec2<u32>, 4>(vec2<u32>(0xFFFFFFFFu), vec2<u32>(0xFFFFFFFFu), vec2<u32>(0xFFFFFFFFu), vec2<u32>(0xFFFFFFFFu));
    while (rayQueryProceed(&rq)) {
        let c = rayQueryGetCandidateIntersection(&rq);
        if (c.kind != 1u) { continue; }
        if (own != 0u && instance_owners[c.instance_index] == own) { continue; }
        let entry = cut_out_table[c.instance_custom_data + c.geometry_index].cut;
        if (entry.y == 0xFFFFFFFFu) {
            rayQueryConfirmIntersection(&rq);
            continue;
        }
        if ((entry.y >> 24u) == 0u) {
            // The mask is the drawing's cut-off already (0 or 1 a texel):
            // solid where the filtered value is half or more.
            if (far || cut_out_alpha(c, entry) >= 0.5) { rayQueryConfirmIntersection(&rq); }
            continue;
        }
        // A transmission: once a geometry of an instance.
        let key = vec2<u32>(c.instance_index, c.geometry_index);
        var again = false;
        for (var i = 0u; i < min(layers, most_layers); i = i + 1u) { again = again || all(seen[i] == key); }
        if (again) { continue; }
        if (layers >= most_layers) {
            rayQueryConfirmIntersection(&rq);
            continue;
        }
        seen[layers] = key;
        layers = layers + 1u;
        let colour = vec3<f32>(f32(entry.z & 255u), f32((entry.z >> 8u) & 255u), f32((entry.z >> 16u) & 255u)) / 255.0;
        let alpha = select(cut_out_alpha(c, entry), 1.0, far);
        through = through * mix(vec3<f32>(1.0), colour, alpha);
        if (max(through.x, max(through.y, through.z)) < 0.02) { rayQueryConfirmIntersection(&rq); }
    }
    let committed = rayQueryGetCommittedIntersection(&rq);
    if (committed.kind != 0u) {
        return RayMeets(through, committed.t, committed.instance_custom_data + committed.geometry_index, committed.primitive_index,
                        committed.world_to_object);
    }
    return RayMeets(through, -1.0, 0u, 0u, unmoved);
}

