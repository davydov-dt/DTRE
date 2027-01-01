// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openRTS's own shading. Lighting is computed in linear light (textures and
// the RTS sun colours are display-encoded, gamma 2.2) and encoded back with a
// soft shoulder instead of a hard clip:
//  - ambient from the sky: full from above, darker towards the ground;
//  - Lambert sun diffuse;
//  - Blinn-Phong sun highlight, strength and sharpness by the MSTS light
//    material (normal faint, LoShine, HiShine); in a linear frame with PBR
//    (frame_pbr(), stage 1) the sun and the lamps by GGX, Smith and Schlick
//    instead (shaders/common/pbr.wgsl), the surface from the light material
//    (renderer/pbr.hpp);
//  - MSTS light materials: FullBright and the unlit shaders take the texture
//    as is, HalfBright uses the vertex colour as ambient, DarkShade gets only
//    the dimmed ambient as its light, vertex-colour emission adds the vertex
//    colour, Circumference lights as if facing up.
// Fog is applied in display space, as the fog colour is given (RTS).
@vertex
fn vs_main(input: VertexIn) -> VertexOut {
    var out: VertexOut;
    out.draw_slot = instance_ids[input.instance].y;
    draw = draws[out.draw_slot];
    let place = placement(input.instance, input.colour1, input.colour2, input.normal);
    var from_eye = place.model * vec4<f32>(input.position, 1.0);
    // openRTS: a thin wire no thinner than a pixel (widen_thin_wire), in
    // its own pipelines (blended by its share).
    if (thin_wire_pipeline && frame.temporal.w > 0.0 && (draw.layer_data.w & thin_wire_draw) != 0u) {
        let wire = widen_thin_wire(from_eye.xyz, place.model, input.colour1, input.colour2, frame.temporal.w, frame.view_projection_eye);
        from_eye = vec4<f32>(wire.at, from_eye.w);
        out.wire = vec2<f32>(wire.real, wire.drawn);
    }
    out.clip = frame.view_projection_eye * from_eye;
    out.world = vec4<f32>(from_eye.xyz + frame.eye.xyz, from_eye.w);
    // openRTS: a transfer lies in the terrain's own triangles' planes
    // (transfer_shape.cpp); the two transforms round apart by far less than
    // a ten-thousandth of the distance, so it is drawn that much nearer
    // (reversed Z: a larger depth) and does not flicker against the ground.
    let flags = instances[instance_ids[input.instance].x].flags;
    out.alpha_cut = instance_alpha_cut(flags);
    if ((flags & 1) != 0) {
        out.clip.z = out.clip.z * 1.0001;
    }
    out.uv = input.uv;
    out.uv2 = input.uv;
    out.ring = u32(clamp(instances[instance_ids[input.instance].x].ring, 0, 9));
    out.portal = instances[instance_ids[input.instance].x].portal;
    out.normal = (place.normal_matrix * vec4<f32>(input.normal, 0.0)).xyz;
    if (draw.light_material == -9) { // Circumference
        out.normal = vec3<f32>(0.0, 1.0, 0.0);
    }
    /*TANGENT_OUT*/
    // HalfBright: ambient from the first vertex colour; emission: the second.
    out.colour = vec4<f32>(0.0);
    if (draw.light_material == -11) {
        out.colour = input.colour1;
    } else if (draw.light_material == -1) {
        out.colour = input.colour2;
    }
    out.fog = fog_for(out.clip.w, out.world.xyz);
    return out;
}

fn to_linear(c: vec3<f32>) -> vec3<f32> {
    return pow(max(c, vec3<f32>(0.0)), vec3<f32>(2.2));
}

// What shines of a night's picture laid over the day's (renderer/night_glow.hpp,
// the same sums): its colour by the share of its light over what the day's
// would be, darkened to its walls (`level`, the margin in it).
fn night_glow(day: vec3<f32>, night: vec3<f32>, level: f32) -> vec3<f32> {
    let weights = vec3<f32>(0.2126, 0.7152, 0.0722);
    let light = dot(night, weights);
    return night * clamp((light - dot(day, weights) * level - 0.004) / max(light, 1e-4), 0.0, 1.0);
}

fn to_display(c: vec3<f32>) -> vec3<f32> {
    return pow(max(c, vec3<f32>(0.0)), vec3<f32>(1.0 / 2.2));
}

// One further light's linear contribution: physical falloff, or RTS's shape
// factor taken in display space.
fn lamp_light(light: Light, world: vec4<f32>, n: vec3<f32>, physical: bool) -> vec3<f32> {
    // A photometric lamp (ambient.w, photometric.hpp) is physical always.
    if (physical || light.ambient.w > 0.5) {
        let strength = physical_light(light, world, n);
        if (strength > 0.0 && light.ambient.w > 0.5) {
            return light.ambient.xyz * strength; // photometric: linear already
        }
        if (strength > 0.0) {
            return to_linear(light.diffuse.xyz) * strength;
        }
        return vec3<f32>(0.0);
    }
    let factor = light_factor(light, world, n);
    if (factor > 0.0) {
        return to_linear(light.diffuse.xyz * factor);
    }
    return vec3<f32>(0.0);
}

// A debug view of the material (effects.views.x): the value shown as it is
// on the screen, in either frame encoding.
fn debug_view(value: vec3<f32>, coverage: f32) -> vec4<f32> {
    let shown = clamp(value, vec3<f32>(0.0), vec3<f32>(1.0));
    return vec4<f32>(select(shown, pow(shown, vec3<f32>(2.2)), frame.shading.z > 0.5), coverage);
}

// Linear up to the knee, then an exponential roll-off towards 1.
fn shoulder(c: vec3<f32>) -> vec3<f32> {
    let knee = 0.6;
    let room = 1.0 - knee;
    let over = max(c - vec3<f32>(knee), vec3<f32>(0.0));
    let rolled = vec3<f32>(knee) + room * (vec3<f32>(1.0) - exp(-over / room));
    return select(c, rolled, c > vec3<f32>(knee));
}

// The height map's relief (parallax occlusion mapping, docs/pbr-materials.md):
// where the eye's ray meets the relief (white its top, black `depth` metres
// under it; the model's surface at the map's level `reference`, so what is
// brighter stands out of it), as texture coordinates. A step on
// the surface is mapped to one in the image by the screen's derivatives
// (world_dx / world_dy against uv_step_x / uv_step_y), so it needs no
// tangents and a mirrored image shifts the right way. More steps the more
// edgewise the surface is seen (8 square on, `steps_most` edgewise).
fn parallax_uv(uv: vec2<f32>, view: vec3<f32>, n: vec3<f32>, depth: f32, reference: f32, world_dx: vec3<f32>, world_dy: vec3<f32>,
               uv_step_x: vec2<f32>, uv_step_y: vec2<f32>, uv_dx: vec2<f32>, uv_dy: vec2<f32>, steps_most: f32) -> vec2<f32> {
    let facing = dot(view, n);
    if (facing <= 0.0 || depth <= 0.0) {
        return uv;
    }
    // The ray's way along the surface down to the full depth (m), kept short
    // where the surface is seen nearly edgewise.
    let along = -(view - n * facing) * (depth / max(facing, 0.25));
    // In the image: along = a * world_dx + b * world_dy (least squares).
    let xx = dot(world_dx, world_dx);
    let xy = dot(world_dx, world_dy);
    let yy = dot(world_dy, world_dy);
    let det = xx * yy - xy * xy;
    if (det <= 1e-20) {
        return uv;
    }
    let px = dot(along, world_dx);
    let py = dot(along, world_dy);
    let a = (px * yy - py * xy) / det;
    let b = (py * xx - px * xy) / det;
    let shift = uv_step_x * a + uv_step_y * b;
    // The steps: by the angle (8 square on, `steps_most` edgewise), but no
    // more than the shift is long on the screen (a, b: in pixels), a step
    // a pixel and a third: far away, where the whole relief moves a few
    // pixels, a few steps (as many as near cost the same there; testers
    // 2026-11-27: 94 fps looking along a track).
    let by_angle = mix(steps_most, 8.0, facing);
    let by_screen = length(vec2<f32>(a, b)) * 0.75;
    let count = i32(clamp(min(by_angle, by_screen), 4.0, 64.0));
    let layer_step = 1.0 / f32(count);
    let uv_step = shift * layer_step;
    // From the relief's top: above the surface by (1 - reference) of the
    // depth, the ray that far back towards the eye.
    var layer = 0.0;
    var at = uv - shift * (1.0 - clamp(reference, 0.0, 1.0));
    var below = 1.0 - textureSampleGrad(height_texture, source_sampler, at, uv_dx, uv_dy).x;
    var previous_at = at;
    var previous_gap = below;
    for (var i = 0; i < count; i = i + 1) {
        if (layer >= below) {
            break;
        }
        previous_at = at;
        previous_gap = below - layer;
        at = at + uv_step;
        layer = layer + layer_step;
        below = 1.0 - textureSampleGrad(height_texture, source_sampler, at, uv_dx, uv_dy).x;
    }
    // Between the last step above the relief and the first under it.
    let gap = below - layer;
    let weight = clamp(gap / min(gap - previous_gap, -1e-6), 0.0, 1.0);
    return mix(at, previous_at, weight);
}

// The benchmark's study of the cut-outs (docs/benchmark.md; model_renderer
// StudyPipeline): the alpha test right after the texture's read as well,
// before the relief, the snow and the mask layers (the test below then keeps
// every fragment it sees). Off in every pipeline but the study's.
override early_alpha_test: bool = false;

// The study's cut-outs' depth alone, with the alpha test as fs_main has it
// (its coverage the alpha-to-coverage's), before they are shaded with the
// depth test EQUAL (StudyPipeline::prepass; no colour written). Without the
// alpha test (the cab's opaque primitives' depth first, render_cab_depth)
// all of the primitive, as fs_main draws an opaque one.
@fragment
fn fs_prepass(input: VertexOut) -> @location(0) vec4<f32> {
    if (!portal_keeps(input.portal, input.world.xyz)) {
        discard;
    }
    if (!alpha_test) {
        return vec4<f32>(0.0, 0.0, 0.0, 1.0);
    }
    draw = draws[input.draw_slot];
    draw.lod_bias = draw.lod_bias + frame.temporal.z;
    let uv_in = keep_inside(input.uv);
    let alpha = textureSampleBias(source_texture, source_sampler, uv_in, draw.lod_bias).w * draw.base_color.w;
    let alpha_width = fwidth(alpha);
    let texels = uv_in * vec2<f32>(textureDimensions(source_texture));
    cuts_kept_open = (input.alpha_cut & 2u) != 0u;
    let alpha_mip = cut_mip(dpdx(texels), dpdy(texels));
    let cutoff = draw.extent.w;
    var coverage = alpha;
    if (alpha_to_coverage) {
        coverage = coverage_alpha(alpha, cutoff, alpha_width, alpha_mip);
        if (coverage <= 0.0) {
            discard;
        }
    } else if (stochastic_alpha(input.alpha_cut)) {
        if (!stochastic_keep(coverage_alpha(alpha, cutoff, alpha_width, alpha_mip), input.clip.xy)) {
            discard;
        }
        coverage = 1.0;
    } else if (!(mip_cut_alpha(alpha, cutoff, alpha_mip) > cutoff)) {
        discard;
    }
    return vec4<f32>(0.0, 0.0, 0.0, coverage);
}

// The shaded fragment; a widened thin wire's alpha its share of the pixel
// (thin_wire_share), blended in its own pipelines.
@fragment
fn fs_main(input: VertexOut) -> @location(0) vec4<f32> {
    let colour = shade_model(input);
    // A thin wire's pipeline: its share of the drawn width as its alpha.
    if (thin_wire_pipeline) {
        return vec4<f32>(colour.rgb, thin_wire_share(input.wire));
    }
    return colour;
}

fn shade_model(input: VertexOut) -> vec4<f32> {
    if (!portal_keeps(input.portal, input.world.xyz)) {
        discard;
    }
    draw = draws[input.draw_slot];
    // An upscaler's texture LOD bias (ModelRenderer::set_texture_lod_bias).
    draw.lod_bias = draw.lod_bias + frame.temporal.z;
    let uv_in = keep_inside(input.uv);
    // The texture as RTS reads it (its LOD bias); the material's maps with
    // these gradients (in any branch).
    var sampled = textureSampleBias(source_texture, source_sampler, uv_in, draw.lod_bias);
    // The study's early alpha test (early_alpha_test): the same test as the
    // one below on the same alpha (the relief keeps the unshifted one, the
    // snow does not change it).
    if (alpha_test && early_alpha_test) {
        let early_alpha = sampled.w * draw.base_color.w;
        let early_width = fwidth(early_alpha);
        let early_texels = uv_in * vec2<f32>(textureDimensions(source_texture));
        cuts_kept_open = (input.alpha_cut & 2u) != 0u;
        let early_mip = cut_mip(dpdx(early_texels), dpdy(early_texels));
        let early_cutoff = draw.extent.w;
        if (alpha_to_coverage) {
            if (coverage_alpha(early_alpha, early_cutoff, early_width, early_mip) <= 0.0) {
                discard;
            }
        } else if (stochastic_alpha(input.alpha_cut)) {
            if (!stochastic_keep(coverage_alpha(early_alpha, early_cutoff, early_width, early_mip), input.clip.xy)) {
                discard;
            }
        } else if (!(mip_cut_alpha(early_alpha, early_cutoff, early_mip) > early_cutoff)) {
            discard;
        }
    }
    let uv_step_x = dpdx(uv_in);
    let uv_step_y = dpdy(uv_in);
    let uv_dx = uv_step_x * exp2(draw.lod_bias);
    let uv_dy = uv_step_y * exp2(draw.lod_bias);
    // The second UV set's (the maps with uv 1: MaterialMap::uv; the first
    // set again on a model without one).
    let uv2_in = input.uv2;
    let uv2_step_x = dpdx(uv2_in);
    let uv2_step_y = dpdy(uv2_in);
    let uv2_dx = uv2_step_x * exp2(draw.lod_bias);
    let uv2_dy = uv2_step_y * exp2(draw.lod_bias);
    let world_dx = dpdx(input.world.xyz);
    let world_dy = dpdy(input.world.xyz);
    // The height map's relief (effects.views.y its reach, faded out over its
    // last quarter): every map read where the eye's ray meets it, the
    // texture's colour again with the unshifted gradients (the shifted
    // coordinates' own would jump at the relief's steps). Its alpha stays
    // the unshifted one: a cut-out (a body's windows) is the model's edge,
    // as the depth pre-pass has it. Not for blended surfaces (glass).
    // A height map on the second UV set shifts that set's maps alone.
    var uv = uv_in;
    var uv2 = uv2_in;
    if (!plain && !blended && draw.height.y > 0.5 && effects.views.y > 0.0) {
        let to_eye = frame.eye.xyz - input.world.xyz;
        let distance = length(to_eye);
        let fade = 1.0 - smoothstep(effects.views.y * 0.75, effects.views.y, distance);
        if (fade > 0.0) {
            if (on_second_uv(11u)) {
                uv2 = parallax_uv(uv2_in, to_eye / max(distance, 1e-4), normalize(input.normal), draw.height.x * fade, draw.height.z, world_dx,
                                  world_dy, uv2_step_x, uv2_step_y, uv2_dx, uv2_dy, effects.views.z);
            } else {
                uv = parallax_uv(uv_in, to_eye / max(distance, 1e-4), normalize(input.normal), draw.height.x * fade, draw.height.z, world_dx,
                                 world_dy, uv_step_x, uv_step_y, uv_dx, uv_dy, effects.views.z);
                sampled = vec4<f32>(textureSampleGrad(source_texture, source_sampler, uv, uv_dx, uv_dy).xyz, sampled.w);
            }
        }
    }
    // The material's base colour factor (openRTS's material; 1 without one).
    let own = vec4<f32>(sampled.xyz, sampled.w * draw.base_color.w);
    var snow = vec4<f32>(0.0);
    if (!plain && draw.extent.y > 0.5) {
        let second = on_second_uv(12u);
        snow = snow_at(own, select(uv, uv2, second), select(uv_dx, uv2_dx, second), select(uv_dy, uv2_dy, second));
    }
    let texel = vec4<f32>(mix(own.xyz, snow.xyz, snow.w), own.w);
    // The mask's layers (the material's `mask` and `layers`): their weights
    // here, for the colour below and the roughness and metallic.
    var layer_weights = vec4<f32>(0.0);
    if (mask_layer_count() > 0u) {
        let second = on_second_uv(13u);
        layer_weights = mask_weights(textureSampleGrad(mask_texture, source_sampler, select(uv, uv2, second), select(uv_dx, uv2_dx, second),
                                                       select(uv_dy, uv2_dy, second)), input.draw_slot);
    }
    // openRTS's material: its emission, lit or not (added to the light
    // below). Its map is read here with the others: read after the light,
    // it kept both sets' coordinates and gradients in registers through
    // the lamps.
    var glow = draw.emissive.xyz;
    if (!plain && draw.emissive.w > 1.5) {
        glow = night_glow(to_linear(own.xyz), to_linear(textureSampleGrad(emissive_texture, source_sampler, uv, uv_dx, uv_dy).xyz), draw.emissive.x);
    } else if (!plain && draw.emissive.w > 0.5 && any(draw.emissive.xyz > vec3<f32>(0.0))) {
        let second = on_second_uv(10u);
        glow = glow * to_linear(textureSampleGrad(emissive_texture, source_sampler, select(uv, uv2, second), select(uv_dx, uv2_dx, second),
                                                  select(uv_dy, uv2_dy, second)).xyz);
    }
    let alpha_width = fwidth(texel.w);
    let texels = uv_in * vec2<f32>(textureDimensions(source_texture));
    let texels_dx = dpdx(texels);
    let texels_dy = dpdy(texels);
    cuts_kept_open = (input.alpha_cut & 2u) != 0u;
    let alpha_mip = cut_mip(texels_dx, texels_dy);
    var coverage = texel.w;
    // RTS's alpha test (GL_GREATER 0.3) or a material's alpha_cutoff
    // (draw.extent.w), as the RTS path and the ray shadows have it.
    if (alpha_test) {
        let cutoff = draw.extent.w;
        if (alpha_to_coverage) {
            coverage = coverage_alpha(texel.w, cutoff, alpha_width, alpha_mip);
            if (coverage <= 0.0 && !cut_before) {
                discard;
            }
        } else if (stochastic_alpha(input.alpha_cut)) {
            if (!cut_before && !stochastic_keep(coverage_alpha(texel.w, cutoff, alpha_width, alpha_mip), input.clip.xy)) {
                discard;
            }
            coverage = 1.0;
        } else if (!cut_before && !(mip_cut_alpha(texel.w, cutoff, alpha_mip) > cutoff)) {
            discard;
        }
    }

    let shader = draw.named_shader;
    let material = draw.light_material;
    // FullBright is unlit (the inspector makes one ordinary per shape), and
    // so is a night texture (-16).
    let unlit = shader == 1 || shader == 3 || shader == 6 || material == -8 || material == -16;
    // Debug view 10 (the editor's "lighting only"): a mid grey for every
    // base colour, the light alone seen.
    // The layers go on the surface under the snow: its colour times the
    // factor, the layers over it, then the snow as before (the same
    // without layers).
    var surface_colour = to_linear(texel.xyz) * draw.base_color.xyz;
    if (mask_layer_count() > 0u) {
        let layered = mask_colour(to_linear(own.xyz) * draw.base_color.xyz, layer_weights, input.draw_slot);
        surface_colour = mix(layered, to_linear(snow.xyz) * draw.base_color.xyz, snow.w);
    }
    let shown = select(effects.views.x, 0.0, plain); // the debug view (0: none)
    var base = select(surface_colour * mod_tint(input.alpha_cut), vec3<f32>(0.18), shown > 9.5 && shown < 13.5);
    var colour = base;
    if (shown > 0.5 && shown < 1.5) {
        // Debug view: the base colour (the texture times the factor).
        return debug_view(base, coverage);
    }
    if (shown > 6.5 && shown < 9.5) {
        // Debug views of the shadows by rays (common/ray_shadow).
        return debug_view(effects_ray_debug(u32(shown + 0.5) - 7u, input.clip), coverage);
    }
    if (!unlit) {
        let sun = frame.lights[0];
        let sun_colour = to_linear(sun.diffuse.xyz);
        let sky_colour = to_linear(sun.ambient.xyz);
        let view = normalize(frame.eye.xyz - input.world.xyz);
        // The normal as the shape gives it, never turned towards the camera:
        // MSTS trees and many buildings point their normals up on purpose
        // (Circumference), and turning them would darken everything above
        // the camera's height.
        var n = normalize(input.normal);
        // openRTS's material: its normal map (tangents from MikkTSpace, the
        // bitangent up the image) and its ORM map's occlusion, roughness and
        // metallic, times the numbers.
        var material_surface = draw.surface;
        var material_ao = 1.0;
        if (!plain && draw.maps.z > 0.5) {
            let second = on_second_uv(8u);
            let orm = textureSampleGrad(orm_texture, source_sampler, select(uv, uv2, second), select(uv_dx, uv2_dx, second),
                                        select(uv_dy, uv2_dy, second)).xyz;
            material_surface.x = material_surface.x * orm.y;
            material_surface.y = material_surface.y * orm.z;
            material_ao = mix(1.0, orm.x, draw.maps.x);
        }
        // The mask's layers' roughness and metallic over the map's.
        if (mask_layer_count() > 0u) {
            material_surface = mask_surface(material_surface, layer_weights);
        }
        if (!plain && draw.maps.w > 0.5 && material != -9 && dot(input.tangent.xyz, input.tangent.xyz) > 1e-10) {
            let second = on_second_uv(9u);
            let mapped = textureSampleGrad(normal_texture, source_sampler, select(uv, uv2, second), select(uv_dx, uv2_dx, second),
                                           select(uv_dy, uv2_dy, second)).xy * 2.0 - 1.0;
            let xy = mapped * draw.maps.y;
            let z = sqrt(max(1.0 - dot(mapped, mapped), 0.0));
            let t = normalize(input.tangent.xyz - n * dot(n, input.tangent.xyz));
            let b = cross(n, t) * input.tangent.w;
            n = normalize(t * xy.x + b * xy.y + n * z);
        }
        var sky_kept = 1.0;
        // Wet (common/wet). What is blended only where it lies flat: a track's
        // bed or a road with soft edges, on the ground whose place is read;
        // glass has its drops instead.
        // A material's own `wet` (layer_data.w bits 18, 19): never, or as any
        // surface though it reflects nothing. Nor a wire: a pixel wide, it is
        // a string of sparks under the lamps.
        // Not the next car's salon seen through a doorway.
        if (effects.wet.x > 0.5 && (draw.layer_data.w & (0x40000u | thin_wire_draw)) == 0u && (!blended || input.normal.y > 0.7) && (plain || input.portal == 0)) {
            var place = wet_place(input.clip);
            // Not what shows through (a fake shadow under a car); a train
            // takes its puddles nowhere.
            if (blended) { place.x = place.x * smoothstep(0.5, 0.95, texel.w); }
            let train = (input.alpha_cut & 4u) != 0u;
            if (train) { place.y = 0.0; }
            if (place.x > 0.0) {
                let light = vec3<f32>(0.2126, 0.7152, 0.0722);
                let across = vec2<f32>(textureDimensions(source_texture));
                let long = max(dot(uv_dx * across, uv_dx * across), dot(uv_dy * across, uv_dy * across));
                let round_it = textureSampleLevel(source_texture, source_sampler, uv, 0.5 * log2(max(long, 1.0)) + 2.0).xyz;
                // A leaf reflects nothing; a lawn lies flat and is green.
                let leaf = select(select(wet_green(round_it * round_it) * smoothstep(0.7, 0.9, n.y), 0.0, train), 1.0,
                                  material_surface.w <= 0.0 && (draw.layer_data.w & 0x80000u) == 0u);
                let wet = wet_surface(base, material_surface, n, place, dot(texel.xyz, light) / max(dot(round_it, light), 0.02), leaf);
                base = wet.base;
                material_surface = wet.material;
                n = wet.n;
                // The stones of a bed hide the sky from each other. The whole
                // shader has no register to spare for it: all their gloss less
                // there, the lamps' too.
                if (plain) { sky_kept = wet.sky; } else { material_surface.w = material_surface.w * wet.sky; }
            }
        }
        if (shown > 1.5) {
            // Debug views: roughness, metallic, the normal, the occlusion.
            if (shown < 2.5) {
                return debug_view(vec3<f32>(material_surface.x), coverage);
            } else if (shown < 3.5) {
                return debug_view(vec3<f32>(material_surface.y), coverage);
            } else if (shown < 4.5) {
                return debug_view(n * 0.5 + 0.5, coverage);
            } else if (shown < 5.5) {
                return debug_view(vec3<f32>(min(select(effects_ao(input.clip), 1.0, blended), material_ao)), coverage);
            }
        }
        let to_sun = -normalize(sun.direction);
        let facing = max(dot(n, to_sun), 0.0);

        // Sky light. Environments give the sun an ambient colour as bright as
        // its direct one at noon (SummerClear: both ffffffff), which RTS
        // shows flat (max of the two). Here the stronger the direct sun, the
        // less of that ambient is taken, down to 35 %, so the sun's
        // direction always shows; at night (no direct sun) it stays as given.
        // Full from above, 55 % from below.
        let sun_strength = clamp(dot(sun_colour, vec3<f32>(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
        let hemisphere = mix(0.55, 1.0, n.y * 0.5 + 0.5);
        var ambient = sky_colour * (1.0 - 0.65 * sun_strength) * hemisphere * mix(1.0, frame.shading.x, 1.0 - sun_strength);
        // Physically based light (frame.shading.w, frame_pbr(); PBR stage 1):
        // the sun and the lamps by the BRDF (shaders/common/pbr.wgsl), the surface as
        // its light material makes it (draw.surface, SurfaceMaterial: some
        // reflect nothing); the special materials as below.
        let pbr = frame.shading.w > 0.5;
        let surface = pbr_surface(base, n, view, material_surface);
        let reflects = material_surface.w > 0.0;
        if (shown > 13.5) {
            // Debug view 14: what a surface reflects by rays (the light they
            // met, the sky's probe the way it reflects most for the rest), as
            // light (the tone curve on it); dark purple where none was traced
            // (too rough, the reflections off); glass not drawn (none traced
            // from it: what is behind shows).
            if (blended) {
                return vec4<f32>(0.0);
            }
            let traced = effects_reflection(input.clip);
            if (traced.a < 0.0 || !reflects) {
                return vec4<f32>(0.02, 0.0, 0.02, coverage);
            }
            let sky = effects_sky_radiance(reflect(-view, n), sqrt(surface.alpha));
            return vec4<f32>(traced.rgb * effects.sky_tune.y + sky * (1.0 - clamp(traced.a, 0.0, 1.0)), coverage);
        }
        // The sky's own light (PBR stage 2, effects.sky_light.x: SkyLight):
        // the sky and the ground under it from the sky's probe, Lambert by
        // its SH9 (the ground's bounce in it), the reflection by the split
        // sum below; near the eye as open as the sky is round it. RTS's
        // environment keeps its say at night: its sky light where its sun is
        // gone (as the old path's at night, the night sky light's factor
        // with it), where that is more than the sky's own (the moon and the
        // night's glow openRTS's sky lacks), never added to it.
        let sky_light = pbr && effects.sky_light.x > 0.5;
        let openness = select(1.0, effects_sky_openness(input.world.xyz), sky_light);
        let night_light = sky_colour * frame.shading.x * (1.0 - sun_strength);
        if (sky_light) {
            ambient = max(effects_sky_light(n), night_light * hemisphere) * openness;
        }
        // The sun's shadow and the ambient occlusion (SceneEffects).
        let shadow = effects_shadow(input.world.xyz, n, input.clip) * effects_ray_sun_tint(input.clip);
        // Glass (blended) takes none: the occlusion at its pixel is of the
        // surface behind it (a sticker on a door's glass showed the seats'
        // shading through it).
        // The material's occlusion map with it, the darker of the two (not
        // both: the same corners darkened twice); indirect light only.
        let occlusion = min(select(effects_ao(input.clip), 1.0, blended), material_ao);
        // The sky seen by rays (effects/ray_sky) hides the sky's own light
        // and its reflection, not the light indoors and the ground's below
        // (they stand for the light the walls and the ground throw back).
        // Not on foliage (lit_as_opaque): a tree's crossed planes hid the sky
        // from each other, its crown near black, more so past the masks'
        // reach (solid there); foliage's light goes through it. A branch,
        // not select (which reads both): the same for a whole draw, and
        // foliage left the reads out (0.1 to 0.27 ms of the main pass on
        // Direct3D 12 at Kuban with select, 2026-12-09).
        var sky_seen_facing = 1.0;
        var sky_seen_all = 1.0;
        var thrown_here = vec3<f32>(0.0);
        if (lit_as_opaque()) {
            sky_seen_facing = effects_sky_seen_facing(input.clip, n);
            sky_seen_all = effects_sky_seen(input.clip);
            thrown_here = effects_bounce(input.clip);
        }
        let sky_occlusion = min(occlusion, sky_seen_facing);
        // The reflection: the sky's and the ground's in it hidden alike (a
        // cab's walls reflect the cab, neither of them).
        let reflection_occlusion = min(occlusion, sky_seen_all) * sky_kept;
        ambient = ambient * sky_occlusion;
        // The light thrown back by rays (effects/ray_sky, effects_bounce):
        // the lamps', the sun's and the sky's light on what the rays meet,
        // on the surfaces the sky by rays takes, the material's occlusion
        // map on it. It takes the place of the ground's bounce below, which
        // stood for it; the room's light (the cab's daylight setting) stays,
        // a cab's walls lit by its windows alone being darker than liked.
        let thrown_on = effects.light.x > 0.5;
        let ray_thrown = thrown_here * material_ao;
        // Indoors (the cab or salon the eye is in): the sun come in through
        // the windows and the sky's light, thrown about the room
        // (SceneEffectSettings::indoor_light, effects.lamps.w); the shadows
        // alone left it far darker than outside. The occlusion's corners
        // kept. With the sky's own light, its light facing up, and none in a
        // tunnel.
        var in_room = false;
        if (frame.room_lower.w > 0.5) {
            let at = (frame.room * vec4<f32>(input.world.xyz, 1.0)).xyz;
            in_room = all(at >= frame.room_lower.xyz) && all(at <= frame.room_upper.xyz);
        }
        if (in_room && effects.lamps.w > 0.0) {
            let room_sky = select(sky_colour, effects_sky_up(), sky_light);
            ambient = ambient + effects.lamps.w * (sun_colour * max(to_sun.y, 0.0) * 0.25 + room_sky * 0.35) * sqrt(occlusion) * openness;
        }
        var diffuse = sun_colour * facing * shadow;
        // Light the ground throws back (SceneEffectSettings::ground_bounce):
        // the ground lit by the sun and the sky, onto surfaces turned down
        // (all of it) or sideways (half); the occlusion keeps gaps dark. The
        // sky's own light has it as its lower hemisphere.
        var bounce = effects.lamps.y * (sun_colour * max(to_sun.y, 0.0) + sky_colour * (1.0 - 0.65 * sun_strength))
            * (0.5 - 0.5 * n.y) * occlusion;
        if (sky_light) {
            bounce = vec3<f32>(0.0);
        }
        // Below the sky's light where the ground the rays meet is darker
        // than its probe's: never below none.
        if (thrown_on) {
            bounce = max(ray_thrown, -ambient);
        }
        var strength = 0.04;
        var sharpness = 16.0;
        if (material == -6) { // LoShine
            strength = 0.25;
            sharpness = 32.0;
        } else if (material == -7) { // HiShine
            strength = 0.6;
            sharpness = 64.0;
        } else if (material == -11) { // HalfBright
            ambient = max(ambient, to_linear(input.colour.xyz));
        } else if (material == -12) { // DarkShade
            ambient = vec3<f32>(0.0);
            bounce = vec3<f32>(0.0);
            diffuse = sky_colour * facing;
            strength = 0.0;
        }
        let halfway = normalize(to_sun + view);
        let highlight = sun_colour * strength * pow(max(dot(n, halfway), 0.0), sharpness) * step(0.0, dot(n, to_sun)) * shadow;

        // Headlights, searchlights and the lamps of the cab or salon: the
        // RTS light shapes, added in linear light. A light's falloff is taken
        // in display space, as RTS's (its colour times the factor, then
        // linear): a bright middle fading out, not a flat disc.
        var lamps = vec3<f32>(0.0);
        var lamps_out = vec3<f32>(0.0); // PBR: what the lamps send to the eye
        let physical = frame.fog_distance.w > 0.5; // physical_light_falloff()
        if (effects.flags.x != 0u) {
            // Every lamp of the fragment's cluster (SceneEffects).
            let cluster = effects_cluster(input.clip, input.world.xyz);
            let count = min(min(cluster_counts[cluster], effects.clusters.w), 64u);
            let first = cluster * effects.clusters.w;
            for (var i = 0u; i < count; i = i + 1u) {
                let index = cluster_lights[first + i];
                if (light_misses(scene_lights[index].position, scene_lights[index].opening, scene_lights[index].direction,
                                 scene_lights[index].ahead, input.world.xyz)) { continue; }
                // Outside the room the eye is in and shadowless: not in it.
                if (in_room && lamp_outside_room(scene_lights[index]) && !effects_lamp_has_shadow(index, input.clip)) { continue; }
                let light = lamp_light(scene_lights[index], input.world, n, physical);
                if (any(light > vec3<f32>(0.0))) {
                    let lit = light * effects_lamp_shadow(index, input.world.xyz, n, input.clip) * effects_lamp_by_day(scene_lights[index]);
                    lamps = lamps + lit;
                    if (pbr) {
                        let way = pbr_lamp_way(scene_lights[index], input.world);
                        let rts_shape = !physical && scene_lights[index].ambient.w <= 0.5;
                        lamps_out = lamps_out
                            + pbr_lit_share(surface, way, lit, pbr_lamp_share(scene_lights[index], n, way, rts_shape), reflects);
                    }
                }
            }
        } else {
            // The RTS rings; the lamps throwing shadows found by their key.
            let extra_lights = ring_count(input.ring);
            for (var i = 0; i < extra_lights; i = i + 1) {
                let ring_light = frame.rings[input.ring * 9u + u32(i)];
                if (in_room && lamp_outside_room(ring_light) && !effects_lamp_has_shadow_of(ring_light)) { continue; }
                let light = lamp_light(ring_light, input.world, n, physical);
                if (any(light > vec3<f32>(0.0))) {
                    let lit = light * effects_lamp_shadow_of(ring_light, input.world.xyz, n, input.clip) * effects_lamp_by_day(ring_light);
                    lamps = lamps + lit;
                    if (pbr) {
                        let way = pbr_lamp_way(ring_light, input.world);
                        let rts_shape = !physical && ring_light.ambient.w <= 0.5;
                        lamps_out = lamps_out + pbr_lit_share(surface, way, lit, pbr_lamp_share(ring_light, n, way, rts_shape), reflects);
                    }
                }
            }
        }
        // Weaker by day, each by effects_lamp_by_day above.
        // The cab's and salon's lamps by day at least half as strong as at
        // night (effects.lamps.z): they shine indoors, out of the sun (until
        // 2026-11-15 faded with the others: with the setting at 0 a cab's
        // lights did nothing by day).
        var cab_lamps = vec3<f32>(0.0);
        var cab_out = vec3<f32>(0.0);
        let interior_lights = min(i32(frame.fog_distance.z), 64);
        for (var i = 0; i < interior_lights; i = i + 1) {
            let factor = interior_factor(frame.interior[i], input.world, n);
            if (factor > 0.0) {
                let lit = to_linear(frame.interior[i].diffuse.xyz * factor);
                cab_lamps = cab_lamps + lit;
                if (pbr) {
                    let way = pbr_lamp_way(frame.interior[i], input.world);
                    cab_out = cab_out + pbr_lit_share(surface, way, lit, pbr_lamp_share(frame.interior[i], n, way, true), reflects);
                }
            }
        }
        lamps = lamps + cab_lamps * (1.0 - effects.lamps.z);
        // In water a lamp's light held back to what the picture can show, its
        // colour kept (wet_places.hpp, SceneWet::held).
        lamps_out = lamps_out * pow(1.0 + effects.wet.y * pow(dot(lamps_out, lamps_out), 2.0), -0.2) + cab_out * (1.0 - effects.lamps.z);
        if (pbr) {
            // The sun's light (DarkShade's: the sky's, Lambert alone) by the
            // BRDF; the sky's light Lambert on the albedo, less what its
            // reflection takes. Indoors a surface reflects mostly the room:
            // the sky's reflection there a third (about the windows' share).
            var sky = PbrSkyReflection(vec3<f32>(0.0), vec3<f32>(0.0));
            if (sky_light && reflects) {
                sky = pbr_sky_reflection(surface, reflection_occlusion, night_light);
                sky.light = sky.light * openness * select(1.0, effects.sky_tune.z, in_room);
                // The reflection by rays (effects/ray_reflect), where it was
                // traced from this surface (not glass: the pre-pass's pixel
                // is what lies behind it): what it met in place of the sky's
                // probe there, neither the tunnel's openness nor the room's
                // share (the rays met the walls and the windows themselves).
                if (!blended) {
                    let traced = effects_reflection(input.clip);
                    if (traced.a >= 0.0) {
                        sky.light = mix(sky.light, pbr_traced_reflection(surface, traced, material_ao, night_light),
                                        effects_reflection_share(material_surface.x));
                    }
                }
            }
            colour = surface.diffuse * (ambient + bounce) * (vec3<f32>(1.0) - sky.taken) + sky.light
                + pbr_lit(surface, to_sun, diffuse, reflects) + lamps_out;
        } else {
            colour = base * (ambient + diffuse + lamps + bounce) + highlight;
        }
        if (material == -1) { // vertex colour emission
            colour = max(colour, base * to_linear(input.colour.xyz));
        }
    }
    // The material's emission.
    if (any(draw.emissive.xyz > vec3<f32>(0.0))) {
        colour = colour + glow;
    }
    // A script mod's emission (render.MaterialParam), lit or not.
    colour = colour + mod_emission(input.alpha_cut);
    if (shown > 5.5 && shown < 6.5) {
        // Debug view: the emission.
        return debug_view(colour * select(0.0, 1.0, any(draw.emissive.xyz > vec3<f32>(0.0))), coverage);
    }

    if (effects.flags.z != 0u) {
        // Aerial perspective in linear light instead of RTS's fog.
        colour = effects_aerial(colour, input.world.xyz);
    }
    if (!plain && effects.flags.y == 2u) {
        // The occlusion itself (--effects show-ao), shown alike in either
        // encoding; with the sky seen by rays where it is taken.
        let ao = vec3<f32>(min(effects_ao(input.clip), select(1.0, effects_sky_seen(input.clip), !alpha_test || draw.cut_out.x > 0.5)));
        return vec4<f32>(select(ao, pow(ao, vec3<f32>(2.2)), frame.shading.z > 0.5), coverage);
    }
    // The linear HDR frame (frame_encoding()): the light as computed, RTS's
    // fog (aerial perspective off) mixed in linear light.
    if (frame.shading.z > 0.5) {
        var light = max(colour, vec3<f32>(0.0));
        if (effects.flags.z == 0u && input.fog.w > 0.0) {
            light = mix(light, to_linear(input.fog.xyz), input.fog.w);
        }
        return rain_on_glass(input.world.xyz, input.normal, vec4<f32>(light, coverage), blended, select(draw.extent.x, 0.0, draw.extent.z > 0.5));
    }
    var display = to_display(select(shoulder(colour), max(colour, vec3<f32>(0.0)), hdr_output));
    if (effects.flags.z == 0u && input.fog.w > 0.0) {
        display = mix(display, input.fog.xyz, input.fog.w);
    }
    return rain_on_glass(input.world.xyz, input.normal, vec4<f32>(display, coverage), blended, select(draw.extent.x, 0.0, draw.extent.z > 0.5));
}
