// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own rain and snow (beyond RTS's sprites, the "Rain and snow"
// setting's openRTS look): tens of thousands of particles made in the
// vertex shader from their index and the time, in a box around the eye that
// wraps as it moves, so the field never ends and the CPU keeps none.
//
// - Rain: thin streaks along each drop's speed against the camera's (a
//   1/30 s exposure): they slant and lengthen as the train runs into them.
//   Far, a streak thinner than a pixel keeps one pixel and its light shrinks
//   with it (no shimmer).
// - Snow: soft round flakes, tumbling as they fall slowly, carried by the
//   wind; on the move drawn out into streaks (a 1/60 s exposure). With
//   snow_eddies() each flake is kept on the GPU instead and moved by the
//   wind's eddies (update(), weather_flow.wgsl); with snow_wind_volume()
//   by the air round the eye too (snow_wind.hpp): round the trains, still
//   under shelters; then the drifting snow and the snow thrown up from
//   under the trains are its particles as well.
//
// Both lit by the scene's light and the nearest headlights' beams, depth-tested without writing depth (a cab's
// walls, a tunnel's roof hide them), blended over the frame. In the
// experimental path's linear HDR frame lit as the surfaces are instead,
// the flakes each of its own size, shape, turn and tumbling (render()'s
// `effects`, docs/weather.md "Lit as the surfaces are"); the falling ones
// lit once each before the scene (light()).

#ifdef OPENRTS_HAS_WGPU
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/gtc/type_precision.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <webgpu/webgpu.h>

#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/moving_cars.hpp>
#include <openrts/renderer/snow_wind.hpp>

namespace openrts::renderer {

// The rain's and snow's look: openRTS's particles (true, the default) or
// RTS's sprites. Read each frame (viewer::PrecipitationView).
inline bool& own_precipitation() {
    static bool on = true;
    return on;
}
// How far round the eye the particles reach, m (the box's half width for
// snow; rain's a fifth more): 18 .. 60, more particles the wider (the same
// density). Read each frame.
inline float& precipitation_reach() {
    static float reach = 30.0f;
    return reach;
}
// Snow carried by the wind's eddies (off by default; the World tab): each
// flake keeps its place and speed on the GPU and follows the air where it
// is, the wind in gusts that travel with it and eddies of some 8 m and 2 m
// (curl noise: the air neither gathers nor thins, so the flakes do not
// clump), each flake catching up with the air at its own pace. Off: the
// flakes are made from their index and the clock, all carried alike.
inline bool& snow_eddies() {
    static bool on = false;
    return on;
}

// The wind near the ground this run (--wind, m/s; < 0: the weather's): every
// layer of the environment's wind blowing so, its direction kept (none: along
// x). The rain, the snow, the smoke take it; the clouds keep the weather's.
// A wind set by hand (the World tab's "set by hand", or the server's in a
// network game; viewer/src/weather_cycle.hpp, scene_wind) is taken instead.
inline float& wind_override() {
    static float speed = -1.0f;
    return speed;
}

// The eddies' field (snow_eddies), `size`³ texels a side, repeating: each
// texel's xyz the air's eddying speed (the curl of three gradient noises:
// no divergence; its mean square 1), w the gusts' noise (-1..1).
// Its texel is 1 m for the large eddies; the renderer packs it to 8 bits.
[[nodiscard]] std::vector<glm::vec4> eddy_noise(std::uint32_t size);

// A headlight's or searchlight's beam lighting the falling drops and
// flakes (ExtraLightCone, its colour as the light's, display 0..1); or a
// lamp shining every way (a sphere: a platform's lamp, a pantograph's arc),
// `cone.tangent` < 0, round `cone.apex` within `cone.reach` (2026-11-24,
// testers: the flakes under a platform's lamp stayed dark).
struct ParticleLamp {
    ExtraLightCone cone;
    glm::vec3 colour{1.0f};
    // The light itself: the experimental path's look lights the flakes by
    // its shape and fall-off as the surfaces' shaders do (linear, unclamped).
    ModelExtraLight light{};
};

struct WeatherParticles {
    float amount{};          // 0..3: RTS's density 1, a storm more, a blizzard 3
    bool snow = false;
    bool eddies = false;     // snow_eddies() this frame (snow only)
    glm::vec3 wind{};        // m/s, world
    glm::vec3 eye{};         // scene
    glm::vec3 eye_velocity{}; // m/s, the camera's (a train's cab moving with it)
    glm::vec4 light{1.0f};   // the scene's light on a surface facing up (display, 0..1)
    float time{};            // s
    float viewport_height{}; // pixels
    // The cab or salon the eye is in (world -> its shape, its box): none
    // fall inside it.
    // How far the scene's origin has moved (ViewerScene::rebase_near): the
    // drops stay where they were in the world.
    glm::dvec3 origin_shift{0.0};
    bool has_room = false;
    glm::mat4 to_room{1.0f};
    glm::vec3 room_lower{}, room_upper{};
    // The ground's heights round the eye (update_weather_ground): none fall
    // below it. A grid of `ground_side`² points `step` m apart from the
    // point `first` (in steps, scene x and z), as they were taken at
    // `shift` (origin_shift); a height under -1e29 no ground there (a hole:
    // a tunnel's mouth).
    static constexpr int ground_side = 32;
    struct Ground {
        bool valid = false;
        glm::ivec2 first{};
        float step = 0.0f;
        glm::dvec3 shift{0.0};
        std::array<float, ground_side * ground_side> heights{};
    } ground;
    // The beams and lamps the flakes and drops shine in (the nearest few).
    static constexpr std::size_t max_lamps = 8;
    std::array<ParticleLamp, max_lamps> lamps{};
    std::size_t lamp_count = 0;
    // The trains' cars (scene) as drawn this frame: none fall inside them
    // (the nearest few; not the one the eye is in when it is in its room:
    // the room stands for it), and with the air round the eye the air flows
    // round them.
    // The air round the eye (snow_wind_volume(), snow_wind.hpp) this frame:
    // the snow lying (0..1; the drifting snow's), the snow thrown up from
    // under the cars (the nearest first) and how much a bogie throws up a
    // second at full strength.
    bool volume = false;
    float snow_cover = 0.0f;
    std::vector<MovingCar> cars;
    std::vector<SnowDustEmitter> dust;
    float dust_rate = snow_dust_rate;
};

// Takes the ground's heights round weather.eye into weather.ground (the box
// of snow's or rain's), `height` the ground under a scene point (x, z; none:
// no ground there). Only the points new since the last call are asked
// (the grid moves in whole steps with the eye).
void update_weather_ground(WeatherParticles& weather, const std::function<std::optional<float>(float x, float z)>& height);

class WeatherParticleRenderer {
public:
    WeatherParticleRenderer(WGPUDevice device, WGPUTextureFormat target_format);
    ~WeatherParticleRenderer();
    WeatherParticleRenderer(const WeatherParticleRenderer&) = delete;
    WeatherParticleRenderer& operator=(const WeatherParticleRenderer&) = delete;

    [[nodiscard]] bool ready() const noexcept;
    // The lit look's pipelines (render()'s `effects`) built too.
    [[nodiscard]] bool lit_ready() const noexcept;
    // The air round the eye (weather.volume): whether the snow's shelters
    // are drawn again this frame (draw_cover), the renderer's still casters
    // wanted this far round the eye then (m; the shadow casters' choice).
    [[nodiscard]] bool cover_wanted(const WeatherParticles& weather) const;
    [[nodiscard]] static float cover_range(const WeatherParticles& weather) noexcept;
    // Draws them when wanted: `draw` puts the still world's depth (a shadow
    // pass: ModelRenderer::cover_slot, DepthCasters::still) into the pass
    // with the view-projection given.
    using CoverDraw = std::function<void(WGPURenderPassEncoder, const glm::mat4& view_projection)>;
    void draw_cover(WGPUCommandEncoder encoder, const WeatherParticles& weather, const CoverDraw& draw);
    // Whether there is anything to draw besides the falling drops and
    // flakes: the drifting snow, the snow thrown up (this frame's weather).
    [[nodiscard]] bool wind_drawn(const WeatherParticles& weather) const;
    // Whether the air round the eye is wanted at all: weather.volume and
    // the flakes kept, the drifting snow or the snow thrown up.
    [[nodiscard]] bool air_wanted(const WeatherParticles& weather) const;
    // Snow in the wind's eddies (weather.eddies): the flakes moved by the
    // time since the last call (a compute pass into `encoder`, before the
    // frame's passes that draw them); with weather.volume the air solved
    // first, the drifting snow and the snow thrown up moved too. Nothing
    // for rain or without eddies.
    void update(WGPUCommandEncoder encoder, const WeatherParticles& weather);
    // `single_sample`: into a one-sample frame of the target format over
    // the camera's depth pre-pass (an upscaler's output: DLAA), not the
    // scene's pass. `effects`: SceneEffects::bind_group() of the
    // experimental path's linear HDR frame: the drops and flakes lit as the
    // surfaces are (the sky's probe, the sun through its shadows and the
    // clouds, the lamps' fall-off, the aerial perspective; the lit look's
    // flakes of their own sizes and shapes, weather_particles_lit.wgsl);
    // none: RTS's look (the scene's light on a surface facing up, display).
    void render(WGPURenderPassEncoder pass, const glm::mat4& projection, const glm::mat4& view, const WeatherParticles& weather,
                bool single_sample = false, WGPUBindGroup effects = nullptr);
    // Before the frame's passes, for render() with the same `effects` this
    // frame: the falling drops and flakes lit once each (a pass into
    // `encoder`; render() then draws them with that light instead of
    // lighting them at each vertex: GpuPass::snow_light). It reads the
    // uniform render() writes this frame. Nothing without `effects`.
    void light(WGPUCommandEncoder encoder, const WeatherParticles& weather, WGPUBindGroup effects);
    // After render() this frame: the same particles into an R8 mask, one
    // sample, over the camera's depth pre-pass (depth_format, read only):
    // how much of each pixel they cover, for the temporal AA and DLSS to
    // take this frame there over the history. false: none drawn.
    bool render_mask(WGPURenderPassEncoder pass);
    // How many particles a frame draws at `amount` (tests, the report).
    [[nodiscard]] static std::uint32_t count(float amount, bool snow) noexcept;
    // How strong the drifting snow is (0..1): the wind's speed past 4 m/s
    // (fully from 11) and the snow lying; none in rain or without the air.
    [[nodiscard]] static float drift_strength(const WeatherParticles& weather) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
#endif
