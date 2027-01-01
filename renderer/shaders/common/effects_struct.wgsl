// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Laid out as EffectsUniform in scene_effects.cpp.
struct Effects {
    cascades: array<mat4x4<f32>, 4>, // world -> shadow clip, per cascade
    splits: vec4<f32>,         // each cascade's far view depth
    shadow: vec4<f32>,         // x: cascades (0: no shadows), y: strength, z: softness (texels), w: map size
    eye: vec4<f32>,            // xyz: the camera, w: near plane
    forward: vec4<f32>,        // xyz: the camera's forward, w: far plane
    clusters: vec4<u32>,       // grid x, y, z; w: lights a cluster holds at most
    cluster_params: vec4<f32>, // x, y: tile size in pixels; z, w: slice = log(depth) * z + w
    screen: vec4<f32>,         // width, height, 1 / width, 1 / height
    flags: vec4<u32>,          // x: clustered lights, y: ambient occlusion, z: aerial perspective, w: lights
    sun: vec4<f32>,            // xyz: towards the sun
    aerial: vec4<f32>,         // x: extinction per metre at the eye, y: its fall-off with height (1/m), z: Mie g, w: sun glow
    haze: vec4<f32>,           // xyz: linear in-scattered colour (the horizon's), w: RTS's fog strength (its fog colour's alpha)
    sun_colour: vec4<f32>,     // linear
    texel: vec4<f32>,          // a shadow texel's size in metres, per cascade
    view: mat4x4<f32>,         // world -> view
    inv_projection: mat4x4<f32>,
    ao: vec4<f32>,             // x: radius (m), y: strength (power), z: tan(vertical fov / 2), w: aspect
    horizon: vec4<f32>,        // xyz: RTS's fog colour (linear), w: where its fog ends (m)
    focus: mat4x4<f32>,        // world -> the focus map's clip (the cab)
    focus_params: vec4<f32>,   // x: its layer + 1 (0: none), y: its texel (m), z: margin (clip units), w: least filter radius (m)
    lamps: vec4<f32>,          // x: how much daylight dims the lamps (0: not at all), y: the ground's reflectance for the bounce, z: x for the cab's and salon's lamps
    lamp_shadows: array<mat4x4<f32>, 8>, // world -> each shadowed lamp's clip
    lamp_shadow_ids: array<vec4<u32>, 2>, // each one's index in scene_lights + 1 (lamp s: [s / 4][s % 4])
    lamp_shadow_texel: array<vec4<f32>, 2>, // a texel a metre from the lamp (parallel: in metres)
    lamp_shadow_params: vec4<f32>,       // x: lamps, y: map size, z: filter radius (texels)
    lamp_shadow_keys: array<vec4<f32>, 8>, // each one's to_light translation (the lamp in the RTS rings)
    lamp_focus: vec4<f32>,               // in flight: the sphere they cover (w: radius; 0 none), they fade out at its edge
    fog_sun: vec4<f32>,                  // xy: the sun's way along the ground (0: no ring, fog_ring.hpp)
    fog_ring: array<vec4<f32>, 12>,      // the horizon's colour at each fog_ring_angle (linear)
    cloud_area: vec4<f32>,               // the clouds' shadow map: xy its middle from the eye, z its half width, w the layer's middle above the eye (m)
    cloud_sun: vec4<f32>,                // xyz: towards the sun as the clouds are marched, w: strength (0: none)
    cloud_edge: vec4<f32>,               // xy: the light read taken through smoothstep(x, y) (the edge band); z: the light where the map's shadow is not (a low sun's, CloudShadow::low_sun)
    sky_light: vec4<f32>,                // the sky's light (SkyLight): x 1 on, y the prefiltered cube's last mip, z the sky's openness round the eye
    sky_tune: vec4<f32>,                 // its tuning: x the diffuse part, y the reflections, z the reflections indoors (factors)
    views: vec4<f32>,                    // x: the material debug view (0 none, 1 base colour .. 6 emission), y: the relief's reach (m, 0 off), z: its steps at most, w: sun shadows by rays (1)
    rays: vec4<f32>,                     // x: 1 the frames averaged (TAA, DLAA): the sun's points turned each frame; 0 still; y: the sky's rays a pixel (0 off), z: their reach (m), w: their turn (0..1, each frame)
    previous_clip: mat4x4<f32>,          // the last frame's world -> clip (its light kept, effects/radiance_keep)
    previous_riding: mat4x4<f32>,        // a point of the car the eye rides in, now -> where it was then (identity: not riding)
    previous_eye: vec4<f32>,             // xyz: the last frame's eye
    light: vec4<f32>,                    // the light thrown back by rays (effects/ray_sky): x 1 on, y the sky's rays' grid step (1 every pixel, 2 half the size: ray_sky_half), z its strength
    sky_history: vec4<f32>,              // the sky's rays over the frames (effects/ray_sky_keep): x 1 the last frame's kept, y the frames at most, z the rays' radius offset (0..1), w 1 the denoiser's filter
    cache: vec4<u32>,                    // the light kept in the world (effects/radiance_cache_common): x 1 on, y this frame's number, z its cells less one (a power of two), w bit 0 a check (OPENRTS_CACHE_CHECK), bit 1 the surfaces rays meet not read (effects/ray_hit)
    cache_origin: vec4<f32>,             // xyz: the effects' space's origin in the route (m) less cache_grid's steps (0..1024); w: what a cell not seen yet gives back of its light
    cache_grid: vec4<i32>,               // xyz: that origin in steps of 1024 m
    world_clip: mat4x4<f32>,             // this frame's world -> clip (the reflections' way on the screen, effects/ray_reflect)
    reflect: vec4<f32>,                  // the reflections by rays: x 1 traced this frame, y the roughness traced up to, z their reach (m), w 1 the last frame's kept (effects/ray_reflect_keep)
    mist: vec4<f32>,                     // the mist's layer (common/mist): x its thickness at the ground (1/m; 0 none), y 1 / its height (1/m), z the eye over its base (in its heights), w its greatest optical depth
    mist_x: vec4<f32>,                   // its three waves: xyz radians a metre along x, w the damp in all the air (1/m)
    mist_z: vec4<f32>,                   // xyz along z, w how much of the sun is up (0..1)
    mist_phase: vec4<f32>,               // xyz at the eye
    wet: vec4<f32>,                      // the wet surfaces (common/wet): x 1 the frame's places read (wet_places), y how much the lamps' light is held back (0: not; SceneWet::held)
    reflect_frames: vec4<f32>,           // x the frames averaged at most on a rough surface, y the frame's noise (a number), z the frames on a mirror, w 1 the last frame drawn kept at its size (reflect_source)
};
