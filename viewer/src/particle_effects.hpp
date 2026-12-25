#pragma once

// Rain and snow (the environment's world_precipitation, rts1.exe 0x41A318)
// and diesel smoke (DieselSpecialEffects, 0x50D3B4 / 0x50E4F8), drawn as
// sprites over the scene. See docs/world-objects.md.

#ifdef OPENRTS_HAS_WGPU
#include <cstdint>
#include <map>
#include <memory>
#include <functional>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <webgpu/webgpu.h>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/environment.hpp>
#include <openrts/renderer/glow_sprites.hpp>
#include <openrts/renderer/light_shafts.hpp>
#include <openrts/renderer/weather_particles.hpp>

namespace openrts::viewer {

class PrecipitationView {
public:
    PrecipitationView(WGPUDevice device, WGPUTextureFormat target_format, std::shared_ptr<const core::Vfs> vfs);
    ~PrecipitationView();
    [[nodiscard]] bool ready() const noexcept { return sprites_ && sprites_->ready(); }
    // The environment's precipitation (nullptr: none) and wind; textures from `folders`.
    void set_environment(const formats::EnvPrecipitation* precipitation, std::vector<formats::EnvWindLayer> wind,
                         const std::vector<core::VirtualPath>& folders);
    // The wind alone (a wind set by hand or by the server, changed while
    // the environment stays): the drops in the air keep falling.
    void set_wind(std::vector<formats::EnvWindLayer> wind) { wind_ = std::move(wind); }
    // `amount` 0..2 (RTS's precipitation density 1; a thunderstorm's more); `light` the scene's
    // light on a surface facing up (RGBA).
    void update(float elapsed, const glm::vec3& eye, const glm::vec3& right, float amount, const glm::vec4& light);
    // Before the frame's passes: snow in the wind's eddies moved
    // (renderer::snow_eddies; nothing otherwise); with `effects` (render()'s
    // this frame) the falling drops and flakes lit once each.
    void simulate(WGPUCommandEncoder encoder, WGPUBindGroup effects = nullptr);
    // The air round the eye (renderer::snow_wind_volume with the eddies,
    // openRTS's look): on this frame.
    [[nodiscard]] bool air_on() const noexcept;
    // Its frame (before update()): the snow lying (0..1), the trains' cars,
    // the snow thrown up from under them (the nearest first) and how much a
    // bogie throws up a second at full strength.
    void set_air(float snow_cover, std::span<const renderer::MovingCar> cars, std::vector<renderer::SnowDustEmitter> dust, float dust_rate);
    // The snow's shelters drawn from above this frame (before the frame's
    // passes; renderer::WeatherParticleRenderer::draw_cover): wanted, the
    // still casters wanted so far round the eye then (m).
    [[nodiscard]] bool cover_wanted() const;
    [[nodiscard]] float cover_range() const;
    void draw_cover(WGPUCommandEncoder encoder, const renderer::WeatherParticleRenderer::CoverDraw& draw);
    // `single_sample`: openRTS's own drops over DLAA's output (one sample,
    // the camera's depth pre-pass); RTS's sprites never so.
    // `effects`: the experimental path's (SceneEffects::bind_group, its
    // linear frame): openRTS's own drops lit as the surfaces are
    // (renderer::WeatherParticleRenderer::render).
    void render(WGPURenderPassEncoder pass, const glm::mat4& projection, const glm::mat4& view, float viewport_height,
                bool single_sample = false, WGPUBindGroup effects = nullptr);
    // openRTS's own drops are drawn (not RTS's sprites).
    [[nodiscard]] bool own_particles() const noexcept { return own_drawn_ && particles_ != nullptr; }
    // After render(): openRTS's own drops into the temporal AA's / DLSS's
    // mask (renderer::WeatherParticleRenderer::render_mask); RTS's sprites
    // (the RTS path, no temporal AA) none. true: drawn.
    bool render_mask(WGPURenderPassEncoder pass);
    [[nodiscard]] std::size_t drops() const noexcept { return drops_.size(); }
    // The scene's origin moved by `shift` (the drops stay in the world).
    void set_origin_shift(const glm::vec3& shift) {
        weather_.origin_shift += glm::dvec3{shift};
        last_eye_ -= shift;
    }
    // The ground under a scene point (x, z; none: no ground there): no drop
    // or flake below it (openRTS's look).
    void set_ground(std::function<std::optional<float>(float x, float z)> ground) { ground_ = std::move(ground); }
    // The trains' cars as drawn this frame (before render()): none fall
    // inside them (openRTS's look).
    void set_cars(std::span<const renderer::MovingCar> cars) { weather_.cars.assign(cars.begin(), cars.end()); }
    // The cab he is in (none fall inside it; openRTS's look).
    void set_room(const std::optional<renderer::LightShaftRoom>& room) {
        weather_.has_room = room.has_value();
        if (room) {
            weather_.to_room = room->to_room;
            weather_.room_lower = room->lower;
            weather_.room_upper = room->upper;
        }
    }
    [[nodiscard]] bool snow() const noexcept { return precipitation_ && precipitation_->snow; }
    // This frame's particles, the beams that light them (set_lamps) among them.
    [[nodiscard]] const renderer::WeatherParticles& weather() const noexcept { return weather_; }
    // The scene's lights: the nearest beams (cones: headlights, searchlights)
    // that reach the box of falling drops around `eye` light them.
    // `strength`: the lamps' by day (SceneEffects stats), their light on the
    // drops as on the ground.
    void set_lamps(const std::vector<renderer::SceneLight>& lights, const glm::vec3& eye, float strength = 1.0f);

private:
    std::unique_ptr<renderer::GlowSpriteRenderer> sprites_;
    // openRTS's look (renderer::own_precipitation): particles made on the
    // GPU; the eye's velocity (smoothed) and the clock they run on.
    std::unique_ptr<renderer::WeatherParticleRenderer> particles_;
    renderer::WeatherParticles weather_;
    std::function<std::optional<float>(float, float)> ground_;
    glm::vec3 last_eye_{};
    bool has_eye_ = false;
    bool own_drawn_ = false;
    std::shared_ptr<const core::Vfs> vfs_;
    std::optional<formats::EnvPrecipitation> precipitation_;
    std::vector<formats::EnvWindLayer> wind_;
    std::uint32_t texture_ = 0;
    std::vector<glm::vec3> drops_;
    std::minstd_rand random_{20261103u};
    bool drawn_ = false;
};

// One exhaust nozzle this frame (TrainView::collect_exhausts).
struct ExhaustSource {
    std::uint64_t key{};       // the car and its exhaust
    glm::vec3 position{};      // the nozzle, scene coordinates
    glm::vec3 direction{};     // where it blows, scene coordinates
    glm::vec3 velocity{};      // the car's, m/s
    float acceleration{};      // the car's, m/s^2
    float nozzle = 0.1f;       // its width, m
    float rate{};              // puffs a second (0: none)
    float magnitude{};
    float dispersion{};
    float mass = 1.0f;
    std::uint32_t colour = 0xCF656577u; // ARGB
    float brightness = 1.0f;   // over the light (snow: whiter than smoke)
    float life = 0.0f;         // seconds a puff lives, fading (0: RTS's smoke)
    float drift_time = 0.3f;   // s: a puff's share of the car's speed to 1/e (the still air)
    core::VirtualPath texture; // none: the round glow
};

class SmokeView {
public:
    SmokeView(WGPUDevice device, WGPUTextureFormat target_format, std::shared_ptr<const core::Vfs> vfs);
    ~SmokeView();
    [[nodiscard]] bool ready() const noexcept { return sprites_ && sprites_->ready(); }
    void set_wind(std::vector<formats::EnvWindLayer> wind) { wind_ = std::move(wind); }
    void set_origin_shift(const glm::vec3& shift);
    void update(float elapsed, const std::vector<ExhaustSource>& sources, const glm::vec4& light);
    void render(WGPURenderPassEncoder pass, const glm::mat4& projection, const glm::mat4& view, float viewport_height);
    [[nodiscard]] std::size_t particles() const noexcept;

private:
    struct Particle {
        glm::vec3 position{};
        float size = 0.0f;      // [3]: grows from 1 by the magnitude a second
        float scale = 1.0f;     // [4]
        float alpha = 1.0f;     // [5]
        float growth{};         // [6] the magnitude it was sent with
        float dispersion{};     // [7]
        float rate{};           // [8]
        float mass{};           // [9]
        glm::vec4 colour{};     // [10..13]
        glm::vec3 drift{};      // [14..16]
        float lift{};           // [17]
        glm::vec3 push{};       // [18..20]
        float head_start{};     // [5] with flag 8: sent part of a frame ago
        float age{};            // seconds (life)
        float phase{};          // its own turbulence phase
        bool started = false;
    };
    struct Emitter {
        std::vector<Particle> particles;
        float clock{};
        glm::vec3 nozzle{};
        glm::vec3 direction{};
        glm::vec3 velocity{};
        float nozzle_size = 0.1f;
        float brightness = 1.0f;
        float life = 0.0f;
        float drift_time = 0.3f;
        std::uint32_t texture = 0;
        bool textured = false;
        bool seen = false;
    };

    [[nodiscard]] std::uint32_t texture(const core::VirtualPath& path);

    std::unique_ptr<renderer::GlowSpriteRenderer> sprites_;
    std::shared_ptr<const core::Vfs> vfs_;
    std::vector<formats::EnvWindLayer> wind_;
    std::unordered_map<std::uint64_t, Emitter> emitters_;
    std::unordered_map<std::string, std::uint32_t> textures_;
    std::minstd_rand random_{19750331u};
};

} // namespace openrts::viewer
#endif
