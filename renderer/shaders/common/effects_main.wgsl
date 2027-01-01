// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

@group(2) @binding(0) var<uniform> effects: Effects;
@group(2) @binding(1) var shadow_map: texture_depth_2d_array;
@group(2) @binding(2) var shadow_sampler: sampler_comparison;
// Layer 0: r the occlusion, g the sky seen by rays; layer 1 (with the light
// thrown back by rays): its rgb.
@group(2) @binding(3) var ao_texture: texture_2d_array<f32>;
@group(2) @binding(4) var<storage, read> scene_lights: array<Light>;
@group(2) @binding(5) var<storage, read> cluster_counts: array<u32>;
@group(2) @binding(6) var<storage, read> cluster_lights: array<u32>;
@group(2) @binding(7) var lamp_shadow_map: texture_depth_2d_array;
@group(2) @binding(8) var cloud_shadow_map: texture_2d<f32>;
@group(2) @binding(9) var cloud_sampler: sampler;
// The sky's light (SkyLight, PBR stage 2): the probe prefiltered by GGX (a
// mip a quarter of roughness), the split sum's table, the SH9 of the sky and
// the ground (then the ground's radiance, the sky's light facing up).
@group(2) @binding(10) var sky_prefiltered: texture_cube<f32>;
@group(2) @binding(11) var sky_brdf: texture_2d<f32>;
@group(2) @binding(12) var sky_sampler: sampler;
@group(2) @binding(13) var<storage, read> sky_irradiance: array<vec4<f32>, 12>;
// How wet each pixel's place is (effects/wet_mask; common/wet).
@group(2) @binding(17) var wet_places: texture_2d<f32>;

// A lamp's strength by day (SceneEffectSettings::lamps_in_daylight): the
// headlights and the scenery's lamps weaker out in the sun; the player's
// hand lamp (flag 128, RTS's flashlight) as at night: he shines it into
// dark corners, an engine room by day (testers 2026-12-11: unseen at 25 %).
fn effects_lamp_by_day(light: Light) -> f32 {
    if ((i32(light.kind.x) & 128) != 0) { return 1.0; }
    return 1.0 - effects.lamps.x;
}

// What a white Lambert surface facing `n` shows lit by the sky and the
// ground under it (irradiance / pi from the SH9; not below 0).
fn effects_sky_light(n: vec3<f32>) -> vec3<f32> {
    var light = sky_irradiance[0].xyz * 0.282095;
    light = light + (sky_irradiance[1].xyz * n.y + sky_irradiance[2].xyz * n.z + sky_irradiance[3].xyz * n.x) * (0.488603 * 2.0 / 3.0);
    light = light + (sky_irradiance[4].xyz * (1.092548 * n.x * n.y) + sky_irradiance[5].xyz * (1.092548 * n.y * n.z)
        + sky_irradiance[6].xyz * (0.315392 * (3.0 * n.z * n.z - 1.0)) + sky_irradiance[7].xyz * (1.092548 * n.x * n.z)
        + sky_irradiance[8].xyz * (0.546274 * (n.x * n.x - n.y * n.y))) * 0.25;
    return max(light, vec3<f32>(0.0)) * effects.sky_tune.x;
}

// The sky's own light on a white surface facing up (no ground).
fn effects_sky_up() -> vec3<f32> {
    return sky_irradiance[10].xyz * effects.sky_tune.x;
}

// The sky and the ground as a surface of `roughness` reflects them that way.
fn effects_sky_radiance(direction: vec3<f32>, roughness: f32) -> vec3<f32> {
    return textureSampleLevel(sky_prefiltered, sky_sampler, direction, roughness * effects.sky_light.y).rgb * effects.sky_tune.y;
}

// The split sum's scale and bias of F0 at n.v and roughness.
fn effects_split_sum(n_dot_v: f32, roughness: f32) -> vec2<f32> {
    return textureSampleLevel(sky_brdf, sky_sampler, vec2<f32>(n_dot_v, roughness), 0.0).xy;
}

// How much of the sky's light reaches `world`: near the eye, as open as the
// sky is round it (a tunnel: little; the scene's sky probe), from 150 m on
// all of it (the land beyond a tunnel's mouth keeps its light).
// With the sky seen by rays (effects.rays.y) all of it: the rays see a
// tunnel's walls and a cab's roof themselves (taken twice, a cab lit by its
// windows went dark).
fn effects_sky_openness(world: vec3<f32>) -> f32 {
    if (effects.rays.y > 0.5) { return 1.0; }
    let near = 1.0 - smoothstep(150.0, 400.0, distance(world, effects.eye.xyz));
    return mix(1.0, effects.sky_light.z, near);
}

// The light openRTS's clouds let through to a point (cloud_shadow.hpp): the
// point taken along the sun's way up to the layer's middle height, read
// there; a low sun's off the map by the clouds' cover (cloud_edge.z); 1
// without them.
fn effects_cloud_shadow(world: vec3<f32>) -> f32 {
    let strength = effects.cloud_sun.w;
    if (strength <= 0.0) { return effects.cloud_edge.z; }
    let sun = effects.cloud_sun.xyz;
    let d = world - effects.eye.xyz;
    let q = d.xz + sun.xz * ((effects.cloud_area.w - d.y) / max(sun.y, 0.05));
    let uv = (q - effects.cloud_area.xy) / (2.0 * effects.cloud_area.z) + vec2<f32>(0.5);
    // A shadow dark through and its edge a narrow band: the map's soft
    // fall-off through smoothstep, after the filtering, so the edge is
    // finer than the map's texels.
    let lit = smoothstep(effects.cloud_edge.x, effects.cloud_edge.y, textureSampleLevel(cloud_shadow_map, cloud_sampler, uv, 0.0).r);
    return effects.cloud_edge.z - strength * (1.0 - lit);
}

// A lamp's light reaching a point (`index`: the lamp in scene_lights): 1
// unless it is one of the lamps throwing shadows and something stands
// between (8 filtered compares on a disc, turned per pixel).
fn effects_lamp_shadow(index: u32, world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    let count = min(u32(effects.lamp_shadow_params.x), 8u);
    for (var s = 0u; s < count; s = s + 1u) {
        if (effects.lamp_shadow_ids[s / 4u][s % 4u] == index + 1u) { return effects_lamp_shadow_slot(s, world, normal, frag); }
    }
    // No map: by rays, when the pixel's ray went to it (ray_shadow).
    return effects_ray_lamp(index, frag);
}

// Whether lamp `index` throws a shadow at this pixel: a map of its own or
// a ray of this pixel's (ray_shadow).
fn effects_lamp_has_shadow(index: u32, frag: vec4<f32>) -> bool {
    let count = min(u32(effects.lamp_shadow_params.x), 8u);
    for (var s = 0u; s < count; s = s + 1u) {
        if (effects.lamp_shadow_ids[s / 4u][s % 4u] == index + 1u) { return true; }
    }
    return effects_ray_has_lamp(index, frag);
}

// The same for a ring's lamp (by its key; rays go to the clustered list's).
fn effects_lamp_has_shadow_of(light: Light) -> bool {
    let key = light.translation[3].xyz;
    let count = min(u32(effects.lamp_shadow_params.x), 8u);
    for (var s = 0u; s < count; s = s + 1u) {
        if (distance(effects.lamp_shadow_keys[s].xyz, key) < 0.001) { return true; }
    }
    return false;
}

// The same for a lamp of the RTS light rings (the clustered list off): found
// by its to_light translation, as the light was packed from the same lamp.
fn effects_lamp_shadow_of(light: Light, world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    let key = light.translation[3].xyz;
    let count = min(u32(effects.lamp_shadow_params.x), 8u);
    for (var s = 0u; s < count; s = s + 1u) {
        if (distance(effects.lamp_shadow_keys[s].xyz, key) < 0.001) { return effects_lamp_shadow_slot(s, world, normal, frag); }
    }
    return 1.0;
}

// The light of shadowed lamp `s` reaching a point.
fn effects_lamp_shadow_slot(s: u32, world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    let m = effects.lamp_shadows[s];
    let rough = m * vec4<f32>(world, 1.0);
    if (rough.w <= 0.0) { return 1.0; }
    let texel = effects.lamp_shadow_texel[s / 4u][s % 4u] * rough.w;
    let clip = m * vec4<f32>(world + normalize(normal) * texel * 2.0, 1.0);
    let ndc = clip.xyz / clip.w;
    let uv = ndc.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
    if (any(uv < vec2<f32>(0.0)) || any(uv > vec2<f32>(1.0)) || ndc.z < 0.0 || ndc.z > 1.0) { return 1.0; }
    let radius = effects.lamp_shadow_params.z / effects.lamp_shadow_params.y;
    let turn = 6.2831853 * fract(52.9829189 * fract(dot(floor(frag.xy), vec2<f32>(0.06711056, 0.00583715))));
    var lit = 0.0;
    for (var i = 0; i < 8; i = i + 1) {
        let r = sqrt((f32(i) + 0.5) / 8.0) * radius;
        let angle = f32(i) * 2.3999632 + turn;
        lit = lit + textureSampleCompareLevel(lamp_shadow_map, shadow_sampler, uv + vec2<f32>(cos(angle), sin(angle)) * r, s, ndc.z);
    }
    // No hard line where a map ends: towards its edge, and in flight towards
    // the edge of the sphere the maps cover, the shadow fades out.
    let edge = min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y));
    // The slot's weight (keys' w): a lamp's shadow fading in or out as it
    // takes or loses its slot.
    var fade = smoothstep(0.0, 0.06, edge) * effects.lamp_shadow_keys[s].w;
    if (effects.lamp_focus.w > 0.0) {
        let r = effects.lamp_focus.w;
        fade = fade * (1.0 - smoothstep(0.75 * r, r, distance(world, effects.lamp_focus.xyz)));
    }
    return mix(1.0, lit / 8.0, fade);
}

// The sun's light reaching a point: what things nearby leave of it, and the
// clouds (effects_cloud_shadow).
fn effects_shadow(world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    // On a surface the rays were traced from: theirs, with the untraced
    // cascades' (what the rays do not see: a cut-out past the masks' 256
    // layers, a blended body). With all the maps' least the maps' texels
    // showed: thin casters' shadows (wires, a mast's head) in steps under
    // the rays' smooth ones (testers 2026-11-29). Before it (glass, a
    // blended body) the maps for the point, the rays' for behind.
    if (effects_ray_on_surface(frag)) {
        return min(effects_ray_shadow(world, normal, frag), effects_untraced_shadow(world, normal, frag)) * effects_cloud_shadow(world);
    }
    return min(effects_cascade_shadow(world, normal, frag), effects_ray_shadow(world, normal, frag)) * effects_cloud_shadow(world);
}

// What the sun's size leaves of a chink of light among far casters' shadows
// (0..1). The maps take the sun for a point: a slit of some centimetres
// between two houses drew a sharp bright line over a hundred metres of
// ground (testers 2026-12-30), where the sun, 0.53 degrees wide, shows
// through it hardly at all. Nine compares round the point, `ring` metres
// off, each hidden by casters so far towards the sun that its half width
// there covers the ring (43 m for 0.2 m; from half of that on in a grain,
// `noise` the pixel's, so the line fades out). Open on two sides or less (a
// slit leaves one or two, along it), the point is dark; at a shadow's edge
// four of them are open and nothing changes. A slit cannot pass through two
// points a third of the ring apart: both open, it ends there, as nearly
// everywhere in the sun. (No textureLoad of the map: not on OpenGL.)
fn effects_shadow_chink(uv: vec2<f32>, layer: u32, z: f32, texel: f32, per_metre: f32, noise: f32) -> f32 {
    let ring = max(0.2, 1.5 * texel);
    let behind = z - ring / 0.00465 * (0.5 + 0.5 * noise) * per_metre;
    if (behind <= 0.0) { return 1.0; } // the map does not reach so far
    let r = ring / (texel * effects.shadow.w);
    var open = 0.0;
    for (var i = 0; i < 9; i = i + 1) {
        let angle = 2.0943951 * f32(i) + 0.6981317 * f32(i / 3); // three triangles, 40 degrees between
        open = open + textureSampleCompareLevel(shadow_map, shadow_sampler, uv + vec2<f32>(cos(angle), sin(angle)) * r, layer, behind);
        if (i == 1 && open > 1.5) { return 1.0; } // most lit points: nothing there
    }
    return smoothstep(2.0, 3.0, open);
}

// What things nearby leave of the sun's light: 1 lit, 0 in shadow (cascaded
// shadow maps; 16 filtered compares on a disc of the softness's radius,
// turned per pixel; the point pushed off its surface by a texel or more on
// slopes and with the softness; fades out at the last cascade's end).
fn effects_cascade_shadow(world: vec3<f32>, normal: vec3<f32>, frag: vec4<f32>) -> f32 {
    let count = min(u32(effects.shadow.x), 4u);
    if (count == 0u) { return 1.0; }
    let depth = dot(world - effects.eye.xyz, effects.forward.xyz);
    let n = normalize(normal);
    let slope = 1.0 - clamp(abs(dot(n, effects.sun.xyz)), 0.0, 1.0);
    let softness = max(effects.shadow.z, 0.5);
    let push = 1.0 + 2.0 * slope + 0.5 * softness;
    var layer = count;
    var texel = 0.0;
    var clip = vec4<f32>(0.0);
    var fade = 1.0;
    var per_metre = 0.0; // the map's depth a metre towards the sun
    // The focus map (the cab) first, where it covers the point.
    if (effects.focus_params.x > 0.0) {
        let focus_texel = effects.focus_params.y;
        let c = effects.focus * vec4<f32>(world + n * focus_texel * push, 1.0);
        if (all(abs(c.xy) < vec2<f32>(1.0 - effects.focus_params.z)) && c.z >= 0.0 && c.z <= 1.0) {
            layer = u32(effects.focus_params.x) - 1u;
            texel = focus_texel;
            clip = c;
            per_metre = length(vec3<f32>(effects.focus[0].z, effects.focus[1].z, effects.focus[2].z));
        }
    }
    if (texel == 0.0) {
        var cascade = count;
        for (var i = 0u; i < count; i = i + 1u) {
            if (depth < effects.splits[i]) {
                cascade = i;
                break;
            }
        }
        if (cascade >= count) { return 1.0; }
        layer = cascade;
        texel = effects.texel[cascade];
        clip = effects.cascades[cascade] * vec4<f32>(world + n * texel * push, 1.0);
        per_metre = length(vec3<f32>(effects.cascades[cascade][0].z, effects.cascades[cascade][1].z, effects.cascades[cascade][2].z));
        let last = effects.splits[count - 1u];
        fade = clamp((last - depth) / (last * 0.1), 0.0, 1.0);
    }
    let uv = clip.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5);
    if (any(uv < vec2<f32>(0.0)) || any(uv > vec2<f32>(1.0)) || clip.z > 1.0 || clip.z < 0.0) { return 1.0; }
    // A Vogel disc, turned by interleaved gradient noise; at least the
    // least penumbra wide.
    let radius = max(softness, effects.focus_params.w / texel) / effects.shadow.w;
    let noise = fract(52.9829189 * fract(dot(floor(frag.xy), vec2<f32>(0.06711056, 0.00583715))));
    let turn = 6.2831853 * noise;
    var lit = 0.0;
    for (var i = 0; i < 16; i = i + 1) {
        let r = sqrt((f32(i) + 0.5) / 16.0) * radius;
        let angle = f32(i) * 2.3999632 + turn;
        let tap = uv + vec2<f32>(cos(angle), sin(angle)) * r;
        lit = lit + textureSampleCompareLevel(shadow_map, shadow_sampler, tap, layer, clip.z);
    }
    lit = lit / 16.0;
    if (lit > 0.0) { lit = lit * effects_shadow_chink(uv, layer, clip.z, texel, per_metre, noise); }
    return mix(1.0, lit, fade * effects.shadow.y);
}

// Ambient occlusion at a fragment (frag: its @builtin(position)).
fn effects_ao(frag: vec4<f32>) -> f32 {
    if (effects.flags.y == 0u) { return 1.0; }
    let size = vec2<i32>(textureDimensions(ao_texture));
    let p = clamp(vec2<i32>(frag.xy), vec2<i32>(0), size - vec2<i32>(1));
    return textureLoad(ao_texture, p, 0, 0).r;
}

// The share of the sky a fragment's surface sees, by rays (effects/ray_sky,
// beside the occlusion in ao_texture's g); 1 without them.
fn effects_sky_seen(frag: vec4<f32>) -> f32 {
    if (effects.rays.y < 0.5) { return 1.0; }
    let size = vec2<i32>(textureDimensions(ao_texture));
    let p = clamp(vec2<i32>(frag.xy), vec2<i32>(0), size - vec2<i32>(1));
    return textureLoad(ao_texture, p, 0, 0).g;
}

// The sky seen by rays (effects_sky_seen: the share of the rays going up
// that see it) as it hides the light of the sky's probe on a surface facing
// `n`: the sky's part of that light alone (the sky's light from above on a
// white surface facing up, (1 + n.y) / 2 of it, over all of it); the
// ground's below stays, standing for what the rays down meet (where they
// met something effects_bounce takes its place). The share hid all of it
// before: a ceiling's few rays going up decided its light, none all of it,
// one none, stepped with its slope (testers 2026-12-02: a cab's ceiling in
// steps).
fn effects_sky_seen_facing(frag: vec4<f32>, n: vec3<f32>) -> f32 {
    let seen = effects_sky_seen(frag);
    if (seen >= 1.0) { return 1.0; }
    var share = clamp(0.5 + 0.5 * n.y, 0.0, 1.0);
    if (effects.sky_light.x > 0.5) {
        let luma = vec3<f32>(0.2126, 0.7152, 0.0722);
        let all = dot(effects_sky_light(n), luma);
        if (all > 1e-6) { share = clamp(dot(effects_sky_up(), luma) * share / all, 0.0, 1.0); }
    }
    return mix(1.0, seen, share);
}

// The light the scene throws back onto a fragment's surface, by rays
// (effects/ray_sky: the lamps', the sun's and the sky's light on what they
// meet, from the last frame), to be taken as the albedo takes the sky's;
// below 0 where the ground the sky's light has under it is darker. None
// without them.
fn effects_bounce(frag: vec4<f32>) -> vec3<f32> {
    if (effects.light.x < 0.5) { return vec3<f32>(0.0); }
    let size = vec2<i32>(textureDimensions(ao_texture));
    let p = clamp(vec2<i32>(frag.xy), vec2<i32>(0), size - vec2<i32>(1));
    return textureLoad(ao_texture, p, 1, 0).rgb;
}

// The reflection by rays at a fragment (effects/ray_reflect, its denoiser's,
// in ao_texture's layer 2): rgb the light met, a the share of the
// reflection it stands for (the sky's probe the rest); a < 0 none traced
// there (none at all without them).
fn effects_reflection(frag: vec4<f32>) -> vec4<f32> {
    if (effects.reflect.x < 0.5) { return vec4<f32>(0.0, 0.0, 0.0, -1.0); }
    let size = vec2<i32>(textureDimensions(ao_texture));
    let p = clamp(vec2<i32>(frag.xy), vec2<i32>(0), size - vec2<i32>(1));
    return textureLoad(ao_texture, p, 2, 0);
}

// How much of a surface of `roughness` takes the reflection by rays: all of
// it up to a little under the roughness traced, none past it (the sky's
// probe alone there), so a rougher patch of a material does not end in a
// line.
fn effects_reflection_share(roughness: f32) -> f32 {
    let most = effects.reflect.y;
    return 1.0 - smoothstep(most - 0.15, most, roughness);
}

// What hides the sky's light at a fragment: the occlusion, and the sky it
// does not see by rays, the darker of the two.
fn effects_sky_occlusion(frag: vec4<f32>) -> f32 {
    return min(effects_ao(frag), effects_sky_seen(frag));
}

// The same on a surface facing `n` (effects_sky_seen_facing).
fn effects_sky_occlusion_facing(frag: vec4<f32>, n: vec3<f32>) -> f32 {
    return min(effects_ao(frag), effects_sky_seen_facing(frag, n));
}

// The light cluster of a fragment.
fn effects_cluster(frag: vec4<f32>, world: vec3<f32>) -> u32 {
    let depth = max(dot(world - effects.eye.xyz, effects.forward.xyz), effects.eye.w);
    let slice = u32(clamp(log(depth) * effects.cluster_params.z + effects.cluster_params.w, 0.0, f32(effects.clusters.z - 1u)));
    let x = min(u32(max(frag.x, 0.0) / effects.cluster_params.x), effects.clusters.x - 1u);
    let y = min(u32(max(frag.y, 0.0) / effects.cluster_params.y), effects.clusters.y - 1u);
    return (slice * effects.clusters.y + y) * effects.clusters.x + x;
}

// Aerial perspective on a linear colour: extinction by distance through a
// haze thinning with height and the mist, the sky's colour scattered in, brighter
// towards the sun (Henyey-Greenstein); over the last quarter of RTS's fog
// distance it turns into RTS's fog colour, so the land's end stays hidden,
// as strongly as RTS fogs (the colour's alpha: none after sunset, where the
// colour is black and had turned the far land black behind a light haze).
// The horizon behind `ray` (openRTS's sky, linear); `fallback` while the
// ring is off.
fn effects_fog_ring(ray: vec3<f32>, fallback: vec3<f32>) -> vec3<f32> {
    let way = effects.fog_sun.xy;
    let size = length(ray.xz);
    if (dot(way, way) < 0.5 || size < 1e-3) {
        return fallback;
    }
    let s = sqrt(acos(clamp(dot(ray.xz / size, way), -1.0, 1.0)) / 3.14159265) * 11.0;
    let i = min(u32(s), 10u);
    return mix(effects.fog_ring[i].xyz, effects.fog_ring[i + 1u].xyz, clamp(s - f32(i), 0.0, 1.0));
}

fn effects_aerial(colour: vec3<f32>, world: vec3<f32>) -> vec3<f32> {
    let ray = world - effects.eye.xyz;
    let distance = length(ray);
    if (distance <= 0.0) { return colour; }
    let k = effects.aerial.y;
    var optical = effects.aerial.x * distance;
    let rise = ray.y * k;
    if (abs(rise) > 1e-4) {
        optical = optical * (1.0 - exp(-rise)) / rise;
    }
    let layer = mist_depth(ray);
    let transmittance = exp(-optical);
    let cos_theta = dot(ray / distance, effects.sun.xyz);
    let g = effects.aerial.z;
    let phase = (1.0 - g * g) / (12.566371 * pow(max(1.0 + g * g - 2.0 * g * cos_theta, 1e-4), 1.5));
    var inscatter = effects.haze.xyz + effects.sun_colour.xyz * phase * effects.aerial.w;
    // Under openRTS's sky the air scatters in what the horizon behind
    // shows, its sun glow included, and the land's end turns into it.
    let sky = effects_fog_ring(ray, effects.horizon.xyz);
    if (effects.fog_sun.x != 0.0 || effects.fog_sun.y != 0.0) {
        inscatter = sky;
    }
    var hazy = colour * transmittance + inscatter * (1.0 - transmittance);
    if (layer > 0.0) {
        // The mist nearer than the haze, on the mean as deep in it.
        let mist = exp(-layer);
        hazy = hazy * mist + mist_colour(inscatter, ray, mist) * (1.0 - mist);
    }
    if (effects.horizon.w <= 0.0) { return hazy; }
    let edge = smoothstep(0.75 * effects.horizon.w, effects.horizon.w, distance) * clamp(effects.haze.w, 0.0, 1.0);
    return mix(hazy, sky, edge);
}
