// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Depth only (SceneEffects: the shadow cascades and the camera's pre-pass):
// the instance's placement as the shading paths have it, the view-projection
// of the pass by a dynamic offset; alpha-tested primitives cut out at 0.5,
// blended ones at 0.9.
// The camera's pass keeps the frame's portals as the main pass does
// (fs_portal: GTAO and the light clusters see the next car's salon through
// the doorway, not its end wall); the shadow passes draw every instance whole.
// The map editor's pick (fs_pick*, docs/editor.md 3.1): the instance's index
// + 1 into an R32Uint target, the cut-outs cut as here.
// The camera's pass with the reflections by rays (vs_surfaces, fs_surfaces*;
// effects/ray_reflect): each pixel's surface too, into an RGBA16Float
// target: its normal in the world (octahedral, xy), its roughness (z) and
// how much it reflects (w; 0: none traced).
struct DepthFrame {
    view_projection: mat4x4<f32>, // from `reference`: clip = this x (world - reference)
    portals: array<mat4x4<f32>, 2>, // the camera's pass: as Frame.portals
    portal_doors: array<vec4<f32>, 2>,
    // xyz the camera's pass: the eye (as the main pass's placement()); the
    // shadows': 0. w the thin wires' half width per metre of depth (the
    // camera's passes; 0: as they are; ModelRenderer::set_thin_wires).
    reference: vec4<f32>,
};
struct Draw { // as the shading paths' (MaterialUniform)
    local: mat4x4<f32>,
    local_normal: mat4x4<f32>,
    light_material: i32,
    named_shader: i32,
    matrix_index: i32,
    lod_bias: f32,
    surface: vec4<f32>,
    base_color: vec4<f32>,
    emissive: vec4<f32>,
    maps: vec4<f32>,
    height: vec4<f32>,
    extent: vec4<f32>,
    cut_out: vec2<f32>,
    mip_cut: vec2<u32>,
    layers: array<vec4<f32>, 4>,
    layer_data: vec4<u32>,
};
struct Instance {
    transform: mat4x4<f32>,
    normal: mat4x4<f32>,
    locals: i32,
    ring: i32,
    flags: i32, // as model/interface.wgsl's
    portal: i32,
};
struct Local {
    matrix: mat4x4<f32>,
    normal: mat4x4<f32>,
};
@group(0) @binding(0) var source_texture: texture_2d<f32>;
@group(0) @binding(1) var source_sampler: sampler;
@group(0) @binding(2) var<storage, read> draws: array<Draw>;
// openRTS's material's ORM map (the surfaces' roughness and metallic,
// fs_surfaces*; read where draw.maps.z says it has one).
@group(0) @binding(3) var orm_texture: texture_2d<f32>;
@group(1) @binding(0) var<uniform> depth_frame: DepthFrame;
@group(1) @binding(1) var<storage, read> instances: array<Instance>;
@group(1) @binding(2) var<storage, read> instance_ids: array<vec2<u32>>;
@group(1) @binding(3) var<storage, read> locals: array<Local>;

struct DepthOut {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) world: vec3<f32>,
    @location(2) @interpolate(flat) portal: i32,
    // Cut out under this alpha: 0.5 alpha-tested, 0.9 blended (nearly
    // opaque only: a blended body is there, its glass not).
    @location(3) @interpolate(flat) cut: f32,
    @location(4) @interpolate(flat) pick: u32, // the instance's index + 1
    // vs_surfaces: the normal in the world; the draw (draws[]).
    @location(5) normal: vec3<f32>,
    @location(6) @interpolate(flat) draw_slot: u32,
};

fn through_portal(p: mat4x4<f32>, world: vec3<f32>) -> bool {
    let centre = p[0].xyz;
    let across = p[1].xyz;
    let up = p[2].xyz;
    let eye = p[3].xyz;
    let n = cross(across, up);
    let along = world - eye;
    let towards = dot(n, along);
    if (abs(towards) < 1e-6) {
        return false;
    }
    let t = dot(n, centre - eye) / towards;
    if (t <= 0.0 || t >= 1.0) {
        return false;
    }
    let at = eye + along * t - centre;
    return abs(dot(at, across)) <= p[1].w && abs(dot(at, up)) <= p[2].w;
}

fn portal_depth(p: mat4x4<f32>, world: vec3<f32>) -> f32 {
    return dot(world - p[0].xyz, normalize(cross(p[1].xyz, p[2].xyz)));
}

fn in_door_opening(p: mat4x4<f32>, d: vec4<f32>, world: vec3<f32>) -> bool {
    let at = world - p[0].xyz;
    return abs(dot(at, p[1].xyz)) <= d.z && abs(dot(at, p[2].xyz)) <= d.w;
}

fn portal_keeps(code: i32, world: vec3<f32>) -> bool {
    if (code == 0) {
        return true;
    }
    if (code > 8) {
        let k = min(u32(code - 9), 1u);
        let p = depth_frame.portals[k];
        let d = depth_frame.portal_doors[k];
        let depth = portal_depth(p, world);
        // No higher than the doors' opening: the top of his car's end
        // (the ED9M's blue roof edge) stood over the gangway.
        return through_portal(p, world) && depth >= p[3].w && depth < p[0].w
               && !(depth < d.y && in_door_opening(p, d, world)) && dot(world - p[0].xyz, p[2].xyz) <= d.w;
    }
    if (code > 0) {
        return through_portal(depth_frame.portals[min(u32(code - 1), 1u)], world);
    }
    let k = min(u32(-code - 1), 1u);
    let p = depth_frame.portals[k];
    let d = depth_frame.portal_doors[k];
    let depth = portal_depth(p, world);
    return !(through_portal(p, world) && (depth >= p[0].w || (depth >= d.x && in_door_opening(p, d, world))));
}

// openRTS: a thin wire widened to a pixel at least, as model/interface.wgsl's
// widen_thin_wire (renderer/thin_wires.hpp): drawn whole here, its depth and
// motion over the line it is drawn as.
fn widen_thin_wire(at: vec3<f32>, model: mat4x4<f32>, colour1: vec4<f32>, colour2: vec4<f32>, per_metre: f32) -> vec3<f32> {
    let a = unpack2x16float(pack4x8unorm(colour1));
    let b = unpack2x16float(pack4x8unorm(colour2));
    let local = vec3<f32>(a.x, a.y, b.x);
    let local_length = length(local);
    if (!(b.y > 0.0) || local_length <= 0.0) {
        return at;
    }
    let out = (model * vec4<f32>(local, 0.0)).xyz;
    let radius = b.y * length(out) / local_length;
    let centre = at - out;
    let depth = (depth_frame.view_projection * vec4<f32>(centre, 1.0)).w;
    let k = max(1.0, per_metre * max(depth, 0.0) / max(radius, 1e-9));
    return centre + out * k;
}

// openRTS: a draw held by bones, as model/interface.wgsl's (posed_draw).
const posed_draw: u32 = 0x100000u;
fn bones_matrix(first: u32, bones: vec4<f32>, shares: vec4<f32>) -> mat4x4<f32> {
    let bone = vec4<u32>(bones * 255.0 + 0.5) + first;
    return locals[bone.x].matrix * shares.x + locals[bone.y].matrix * shares.y + locals[bone.z].matrix * shares.z
           + locals[bone.w].matrix * shares.w;
}

@vertex
fn vs_depth(@location(0) position: vec3<f32>, @location(2) uv: vec2<f32>, @location(3) colour1: vec4<f32>,
            @location(4) colour2: vec4<f32>, @builtin(instance_index) index: u32) -> DepthOut {
    return depth_out(position, uv, colour1, colour2, index);
}

// The camera's pass with the surfaces (fs_surfaces*): the normal too, as
// the main pass's placement() turns it.
@vertex
fn vs_surfaces(@location(0) position: vec3<f32>, @location(1) normal: vec3<f32>, @location(2) uv: vec2<f32>,
               @location(3) colour1: vec4<f32>, @location(4) colour2: vec4<f32>, @builtin(instance_index) index: u32) -> DepthOut {
    var out = depth_out(position, uv, colour1, colour2, index);
    let entry = instance_ids[index];
    let instance = instances[entry.x];
    let draw = draws[entry.y];
    var local_normal = draw.local_normal;
    if (instance.locals >= 0 && draw.matrix_index >= 0) {
        let first = u32(instance.locals + draw.matrix_index);
        if ((draw.layer_data.w & posed_draw) != 0u) {
            // By the cofactors (surface_of makes its length 1).
            let by = bones_matrix(first, colour1, colour2);
            local_normal = mat4x4<f32>(vec4<f32>(cross(by[1].xyz, by[2].xyz), 0.0), vec4<f32>(cross(by[2].xyz, by[0].xyz), 0.0),
                                       vec4<f32>(cross(by[0].xyz, by[1].xyz), 0.0), vec4<f32>(0.0, 0.0, 0.0, 1.0));
        } else {
            local_normal = locals[first].normal;
        }
    }
    out.normal = (instance.normal * local_normal * vec4<f32>(normal, 0.0)).xyz;
    // Circumference lights as if facing up (model/experimental.wgsl).
    if (draw.light_material == -9) {
        out.normal = vec3<f32>(0.0, 1.0, 0.0);
    }
    return out;
}

fn depth_out(position: vec3<f32>, uv: vec2<f32>, colour1: vec4<f32>, colour2: vec4<f32>, index: u32) -> DepthOut {
    let entry = instance_ids[index];
    let instance = instances[entry.x];
    let draw = draws[entry.y];
    var local = draw.local;
    if (instance.locals >= 0 && draw.matrix_index >= 0) {
        let first = u32(instance.locals + draw.matrix_index);
        if ((draw.layer_data.w & posed_draw) != 0u) {
            local = bones_matrix(first, colour1, colour2);
        } else {
            local = locals[first].matrix;
        }
    }
    var out: DepthOut;
    out.normal = vec3<f32>(0.0);
    out.draw_slot = entry.y;
    var transform = instance.transform;
    transform[3] = vec4<f32>(transform[3].xyz - depth_frame.reference.xyz, transform[3].w);
    let model = transform * local;
    var from_reference = model * vec4<f32>(position, 1.0);
    if (depth_frame.reference.w > 0.0 && (draw.layer_data.w & 0x10000u) != 0u) {
        from_reference = vec4<f32>(widen_thin_wire(from_reference.xyz, model, colour1, colour2, depth_frame.reference.w), from_reference.w);
    }
    out.clip = depth_frame.view_projection * from_reference;
    out.uv = uv;
    out.world = from_reference.xyz + depth_frame.reference.xyz;
    out.portal = instance.portal;
    // The drawing's cut-off (ModelRenderer: RTS's 0.3, a blended one's 0.9,
    // a material's alpha_cutoff): a texel kept over it.
    out.cut = draw.extent.w;
    out.pick = entry.x + 1u;
    return out;
}

// The motion of what bones hold (ModelRenderer::render_motion), over the
// screen's (post/motion_vectors): each vertex where it is and where it was a
// frame ago, by its bones' and its instance's matrices of then. The frame's
// portals' places hold two more view-projections from `reference`, both
// without the jitter: [0] this frame's, [1] the last one's.
struct MotionOut {
    @builtin(position) clip: vec4<f32>,
    @location(0) now: vec3<f32>, // x, y, w
    @location(1) before: vec3<f32>,
    @location(2) uv: vec2<f32>,
    @location(3) @interpolate(flat) cut: f32,
};

@vertex
fn vs_motion(@location(0) position: vec3<f32>, @location(2) uv: vec2<f32>, @location(3) colour1: vec4<f32>,
             @location(4) colour2: vec4<f32>, @builtin(instance_index) index: u32) -> MotionOut {
    let entry = instance_ids[index];
    let instance = instances[entry.x];
    let draw = draws[entry.y];
    var transform = instance.transform;
    transform[3] = vec4<f32>(transform[3].xyz - depth_frame.reference.xyz, transform[3].w);
    let first = u32(max(instance.locals + draw.matrix_index, 0));
    let bone = vec4<u32>(colour1 * 255.0 + 0.5) + first;
    let local = bones_matrix(first, colour1, colour2);
    let model = transform * local;
    let then = transform * (locals[bone.x].normal * colour2.x + locals[bone.y].normal * colour2.y + locals[bone.z].normal * colour2.z
                            + locals[bone.w].normal * colour2.w);
    let place = model * vec4<f32>(position, 1.0);
    var out: MotionOut;
    out.clip = depth_frame.view_projection * place;
    out.now = (depth_frame.portals[0] * place).xyw;
    out.before = (depth_frame.portals[1] * (then * vec4<f32>(position, 1.0))).xyw;
    out.uv = uv;
    out.cut = draw.extent.w;
    return out;
}

fn motion_of(input: MotionOut) -> vec4<f32> {
    if (input.now.z <= 1e-6 || input.before.z <= 1e-6) {
        return vec4<f32>(0.0);
    }
    let now = input.now.xy / input.now.z;
    let before = input.before.xy / input.before.z;
    return vec4<f32>(vec2<f32>(before.x - now.x, now.y - before.y) * 0.5, 0.0, 1.0);
}

@fragment
fn fs_motion(input: MotionOut) -> @location(0) vec4<f32> {
    return motion_of(input);
}

@fragment
fn fs_motion_cutout(input: MotionOut) -> @location(0) vec4<f32> {
    if (!(textureSample(source_texture, source_sampler, input.uv).a > input.cut)) {
        discard;
    }
    return motion_of(input);
}

@fragment
fn fs_cutout(input: DepthOut) {
    if (!(textureSample(source_texture, source_sampler, input.uv).a > input.cut)) {
        discard;
    }
}

@fragment
fn fs_portal(input: DepthOut) {
    if (!portal_keeps(input.portal, input.world)) {
        discard;
    }
}

@fragment
fn fs_cutout_portal(input: DepthOut) {
    if (!portal_keeps(input.portal, input.world) || !(textureSample(source_texture, source_sampler, input.uv).a > input.cut)) {
        discard;
    }
}

@fragment
fn fs_pick(input: DepthOut) -> @location(0) u32 {
    return input.pick;
}

// A normal packed octahedrally (two values -1..1).
fn surface_pack_normal(n: vec3<f32>) -> vec2<f32> {
    let m = n / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    if (m.z >= 0.0) { return m.xy; }
    return (vec2<f32>(1.0) - abs(m.yx)) * select(vec2<f32>(-1.0), vec2<f32>(1.0), m.xy >= vec2<f32>(0.0));
}

// The surface for the reflections by rays: the normal, the roughness and how
// much it reflects as the main pass takes them from the draw (its maps'
// detail left out). None traced on an unlit draw (FullBright, the unlit
// shaders, a night texture), on foliage (a cut-out lit as a cut-out, the
// main pass's lit_as_opaque) or past the drawing's cut-off for glass (the
// pre-pass keeps a blended body's nearly opaque texels: as the body).
// `orm`: the ORM map's texel (each entry reads it first: in uniform control).
fn surface_of(input: DepthOut, cut_out: bool, orm: vec3<f32>) -> vec4<f32> {
    let draw = draws[input.draw_slot];
    let unlit = draw.named_shader == 1 || draw.named_shader == 3 || draw.named_shader == 6 || draw.light_material == -8
        || draw.light_material == -16;
    let foliage = cut_out && draw.cut_out.x <= 0.5 && input.cut < 0.85;
    let length2 = dot(input.normal, input.normal);
    if (unlit || foliage || length2 < 1e-12) { return vec4<f32>(0.0); }
    let n = input.normal * inverseSqrt(length2);
    // The roughness and metallic times the ORM map's (as the main pass's;
    // not one read by the second UV set, which this pass has not).
    let mapped = draw.maps.z > 0.5 && (draw.layer_data.w & (1u << 8u)) == 0u;
    let roughness = draw.surface.x * select(1.0, orm.y, mapped);
    let metallic = draw.surface.y * select(1.0, orm.z, mapped);
    // A metal reflects all; a dielectric its specular share.
    let reflects = mix(clamp(draw.surface.w, 0.0, 1.0), 1.0, clamp(metallic, 0.0, 1.0));
    return vec4<f32>(surface_pack_normal(n), clamp(roughness, 0.0, 1.0), reflects);
}

@fragment
fn fs_surfaces(input: DepthOut) -> @location(0) vec4<f32> {
    let orm = textureSample(orm_texture, source_sampler, input.uv).xyz;
    return surface_of(input, false, orm);
}

@fragment
fn fs_surfaces_cutout(input: DepthOut) -> @location(0) vec4<f32> {
    let orm = textureSample(orm_texture, source_sampler, input.uv).xyz;
    if (!(textureSample(source_texture, source_sampler, input.uv).a > input.cut)) {
        discard;
    }
    return surface_of(input, true, orm);
}

@fragment
fn fs_surfaces_portal(input: DepthOut) -> @location(0) vec4<f32> {
    let orm = textureSample(orm_texture, source_sampler, input.uv).xyz;
    if (!portal_keeps(input.portal, input.world)) {
        discard;
    }
    return surface_of(input, false, orm);
}

@fragment
fn fs_surfaces_cutout_portal(input: DepthOut) -> @location(0) vec4<f32> {
    let orm = textureSample(orm_texture, source_sampler, input.uv).xyz;
    if (!portal_keeps(input.portal, input.world) || !(textureSample(source_texture, source_sampler, input.uv).a > input.cut)) {
        discard;
    }
    return surface_of(input, true, orm);
}

@fragment
fn fs_pick_cutout(input: DepthOut) -> @location(0) u32 {
    if (!(textureSample(source_texture, source_sampler, input.uv).a > input.cut)) {
        discard;
    }
    return input.pick;
}
