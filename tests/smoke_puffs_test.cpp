// The exhausts' smoke (viewer/src/smoke_puffs.hpp, 2026-12-25) against the
// plain form it was until then, kept here: every puff drawn is the same to
// the bit, in the same order, whatever the frames, the wind and the trains
// coming and going; and gone as before once the train has left.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include "smoke_puffs.hpp"

namespace {

using namespace openrts;
using viewer::ExhaustSource;
using viewer::SmokePuffs;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cout << "FAIL: " << what << '\n';
    }
}

// SmokeView::update as it was before 2026-12-25 (the sprites sorted by their
// texture as GlowSpriteRenderer::set_sprites did).
class Plain {
public:
    std::vector<formats::EnvWindLayer> wind_;

    void set_origin_shift(const glm::vec3& shift) {
        for (auto& [_, emitter] : emitters_)
            for (auto& particle : emitter.particles) particle.position -= shift;
    }

    std::vector<renderer::GlowSprite> update(const float elapsed, const std::vector<ExhaustSource>& sources, const glm::vec4& light,
                                             const SmokePuffs::TextureOf& texture) {
        for (auto& [_, emitter] : emitters_) emitter.seen = false;
        std::uniform_int_distribution<int> tenth(0, 9);
        for (const auto& source : sources) {
            auto& emitter = emitters_[source.key];
            emitter.seen = true;
            emitter.nozzle = source.position;
            emitter.direction = source.direction;
            emitter.velocity = source.velocity;
            emitter.nozzle_size = (std::max)(source.nozzle, 0.01f);
            emitter.brightness = source.brightness;
            emitter.life = source.life;
            emitter.drift_time = (std::max)(source.drift_time, 0.01f);
            if (!emitter.textured && !source.glow) emitter.texture = texture(source);
            emitter.textured = true;
            const float rate = source.rate;
            const float magnitude = source.magnitude;
            const float spread = magnitude * source.dispersion;
            const float mass = std::clamp(source.mass, 0.5f, 5.0f);
            if (rate <= 0.0f || elapsed <= 0.0f) continue;
            emitter.clock += elapsed;
            const float speed = glm::length(source.velocity);
            float more = std::fabs(speed / elapsed + source.acceleration / elapsed / elapsed) * 0.003f / emitter.nozzle_size;
            more = rate >= more ? 1.0f : more / rate;
            float wind = 0.0f;
            for (const auto& layer : wind_) {
                if (layer.max_height <= source.position.y) continue;
                const glm::vec3 d{layer.direction[0], layer.direction[1], layer.direction[2]};
                wind = (std::max)(wind, glm::dot(d, d));
            }
            if (wind > 0.0f) more = (std::max)(more, std::sqrt(wind) * 0.001f / emitter.nozzle_size);
            const float interval = 1.0f / (rate * more);
            const glm::vec4 colour{static_cast<float>((source.colour >> 16) & 0xFFu) / 255.0f, static_cast<float>((source.colour >> 8) & 0xFFu) / 255.0f,
                                   static_cast<float>(source.colour & 0xFFu) / 255.0f, static_cast<float>(source.colour >> 24) / 255.0f};
            const auto spawn = [&](const float sent_rate, const float sent_magnitude, const float sent_spread, const glm::vec4& sent_colour) -> Particle& {
                Particle particle;
                particle.growth = sent_magnitude;
                particle.dispersion = sent_spread;
                particle.rate = sent_rate;
                particle.mass = mass;
                particle.colour = sent_colour;
                emitter.particles.push_back(particle);
                return emitter.particles.back();
            };
            if (emitter.clock <= interval) {
                if (0.5f * interval < emitter.clock && emitter.clock - elapsed <= 0.5f * interval) {
                    auto& half = spawn(rate, 1.0f, 0.5f, glm::vec4{colour.r, colour.g, colour.b, colour.a * 0.5f});
                    half.size = 0.6f;
                    half.scale = magnitude;
                    half.started = false;
                }
            } else {
                float left = elapsed;
                do {
                    const float jitter = static_cast<float>(tenth(random_)) * 0.04f - 0.2f + 1.0f;
                    float dispersion = spread;
                    if (more > 1.0f) dispersion = (spread + 9.0f) / (0.3f * jitter * more) - 9.0f;
                    auto& puff = spawn(rate, magnitude * jitter, dispersion, colour);
                    if (left > interval) puff.head_start = left;
                    left -= interval;
                } while (left >= interval);
                emitter.clock = 0.0f;
            }
        }
        std::vector<renderer::GlowSprite> sprites;
        const float lift_factor = 0.1f;
        for (auto it = emitters_.begin(); it != emitters_.end();) {
            auto& emitter = it->second;
            for (auto p = emitter.particles.begin(); p != emitter.particles.end();) {
                auto& particle = *p;
                float dt = elapsed;
                if (!particle.started) {
                    particle.started = true;
                    particle.size = 1.0f;
                    const float push = emitter.nozzle_size * 1.4f * particle.growth * particle.rate;
                    particle.push = emitter.direction * push;
                    particle.drift = emitter.velocity;
                    dt = (std::max)(particle.head_start, 0.0f);
                    particle.position = emitter.nozzle - emitter.velocity * dt;
                }
                particle.size += particle.growth * dt;
                particle.age += dt;
                if (emitter.life > 0.0f) {
                    const float t = particle.age / emitter.life;
                    particle.alpha = t >= 1.0f ? 0.0f : (t < 0.2f ? t / 0.2f : 1.0f - (t - 0.2f) / 0.8f);
                    if (t >= 1.0f) {
                        p = emitter.particles.erase(p);
                        continue;
                    }
                } else if (particle.size <= particle.growth || particle.growth <= 0.0f) {
                    particle.alpha = 0.7f * particle.growth / particle.size;
                } else {
                    particle.alpha = (1.0f - particle.size / particle.growth) / (particle.dispersion + 9.0f) + 0.7f;
                }
                if (emitter.life <= 0.0f && particle.alpha < 0.01f) {
                    p = emitter.particles.erase(p);
                    continue;
                }
                particle.drift *= std::exp(-dt / emitter.drift_time);
                particle.lift = (1.0f - particle.alpha) * (1.0f - particle.mass * lift_factor);
                glm::vec3 step = particle.push * dt + particle.drift * dt + glm::vec3{0.0f, particle.lift * dt, 0.0f};
                for (const auto& layer : wind_) {
                    if (layer.max_height <= particle.position.y) continue;
                    const float k = (1.0f - particle.position.y / layer.max_height) * dt * 0.1f / (std::max)(particle.alpha, emitter.life > 0.0f ? 0.3f : 0.01f);
                    step += glm::vec3{layer.direction[0], layer.direction[1], layer.direction[2]} * k;
                }
                particle.position += step;
                renderer::GlowSprite sprite;
                sprite.position = particle.position;
                sprite.radius = particle.scale * particle.size * emitter.nozzle_size;
                sprite.colour = pack_abgr(glm::vec4{glm::vec3{particle.colour} * glm::vec3{light} * emitter.brightness,
                                                    std::clamp(particle.colour.a * particle.alpha, 0.0f, 1.0f)});
                sprite.texture = emitter.texture;
                sprites.push_back(sprite);
                ++p;
            }
            if (!emitter.seen && emitter.particles.empty()) {
                it = emitters_.erase(it);
            } else {
                ++it;
            }
        }
        std::stable_sort(sprites.begin(), sprites.end(), [](const auto& a, const auto& b) { return a.texture < b.texture; });
        return sprites;
    }

private:
    struct Particle {
        glm::vec3 position{};
        float size = 0.0f;
        float scale = 1.0f;
        float alpha = 1.0f;
        float growth{};
        float dispersion{};
        float rate{};
        float mass{};
        glm::vec4 colour{};
        glm::vec3 drift{};
        float lift{};
        glm::vec3 push{};
        float head_start{};
        float age{};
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
    static std::uint32_t pack_abgr(const glm::vec4& colour) {
        const auto c = glm::clamp(colour, glm::vec4{0.0f}, glm::vec4{1.0f});
        const auto r = static_cast<std::uint32_t>(c.r * 255.0f + 0.5f), g = static_cast<std::uint32_t>(c.g * 255.0f + 0.5f),
                   b = static_cast<std::uint32_t>(c.b * 255.0f + 0.5f), a = static_cast<std::uint32_t>(c.a * 255.0f + 0.5f);
        return a << 24 | b << 16 | g << 8 | r;
    }
    std::unordered_map<std::uint64_t, Emitter> emitters_;
    std::minstd_rand random_{19750331u};
};

bool same(const renderer::GlowSprite& a, const renderer::GlowSprite& b) {
    return std::memcmp(&a.position, &b.position, sizeof(a.position)) == 0 && std::memcmp(&a.radius, &b.radius, sizeof(float)) == 0
        && a.uv == b.uv && a.colour == b.colour && a.texture == b.texture && a.far_scale == b.far_scale && a.axis_x == b.axis_x
        && a.axis_y == b.axis_y && a.min_pixels == b.min_pixels && a.spread_light == b.spread_light;
}

// A train of diesels along z at a speed, two stacks each; `kind`s with
// textures of their own, idling, pulling; a car's snow and a smouldering shoe.
std::vector<ExhaustSource> trains(const double time, const glm::vec3& at, const std::uint32_t frame) {
    std::vector<ExhaustSource> out;
    for (std::uint64_t train = 1; train <= 4; ++train) {
        // The third leaves for a while, its smoke going on.
        if (train == 3 && frame > 300 && frame < 700) continue;
        const float speed = train == 1 ? 0.0f : 6.0f * static_cast<float>(train);
        const float acceleration = train == 2 ? 0.3f : train == 4 ? -0.8f : 0.0f;
        for (std::uint64_t stack = 0; stack < 2; ++stack) {
            ExhaustSource s;
            s.key = train << 32 | stack;
            s.position = at + glm::vec3{4.0f * static_cast<float>(train), 5.46f, static_cast<float>(speed * time) + 3.0f * static_cast<float>(stack)};
            s.direction = {0.0f, 1.6f, 0.0f};
            s.velocity = {0.0f, 0.0f, speed};
            s.acceleration = acceleration;
            s.nozzle = stack == 0 ? 0.2f : 0.1f;
            s.rate = train == 1 ? 0.5f : 2.8f;
            s.magnitude = train == 1 ? 0.7f : 2.0f;
            s.dispersion = 0.5f;
            s.mass = stack == 0 ? 1.0f : 7.0f;
            s.colour = train == 2 ? 0x7FC0C0C0u : 0xCF656577u;
            s.texture = train % 2 ? std::string_view("dieselsmoke.ace") : std::string_view{};
            out.push_back(s);
        }
        ExhaustSource snow;
        snow.key = train << 32 | 0xE0u;
        snow.position = at + glm::vec3{4.0f * static_cast<float>(train), 0.3f, static_cast<float>(speed * time) - 5.0f};
        snow.direction = {0.0f, 0.12f, -0.06f};
        snow.velocity = {0.0f, 0.0f, speed * 0.35f};
        snow.drift_time = 12.5f;
        snow.nozzle = 0.5f;
        snow.rate = 4.0f;
        snow.magnitude = 2.0f;
        snow.dispersion = 0.8f;
        snow.mass = 5.0f;
        snow.colour = 0x5FFFFFFFu;
        snow.brightness = 1.6f;
        snow.life = 1.8f;
        snow.glow = true;
        out.push_back(snow);
    }
    return out;
}

std::uint32_t texture_of(const ExhaustSource& source) { return source.texture.empty() ? 1u : 2u; }

// Both forms over the same frames; the frames' times from `frame_of`.
void compare(const std::string& name, const std::vector<formats::EnvWindLayer>& wind, const std::function<float(std::uint32_t)>& frame_of) {
    Plain plain;
    plain.wind_ = wind;
    SmokePuffs puffs;
    puffs.set_wind(wind);
    glm::vec3 at{20.0f, 0.0f, -30.0f};
    double time = 0.0;
    std::size_t most = 0, differing = 0;
    for (std::uint32_t frame = 0; frame < 1500; ++frame) {
        const float elapsed = frame_of(frame);
        time += elapsed;
        // The scene's origin moved.
        if (frame == 800) {
            const glm::vec3 shift{7.0f, 0.0f, 100.0f};
            at -= shift;
            plain.set_origin_shift(shift);
            puffs.set_origin_shift(shift);
        }
        const auto sources = trains(time, at, frame);
        const glm::vec4 light{0.9f, 0.8f, 0.7f + 0.0002f * static_cast<float>(frame), 1.0f};
        const auto before = plain.update(elapsed, sources, light, texture_of);
        puffs.update(elapsed, sources, light, texture_of);
        const auto now = puffs.sprites();
        most = (std::max)(most, before.size());
        if (before.size() != now.size() || puffs.puffs() != now.size()) {
            ++differing;
            continue;
        }
        for (std::size_t i = 0; i < now.size(); ++i) {
            if (!same(before[i], now[i])) {
                ++differing;
                break;
            }
        }
    }
    check(differing == 0, name + ": " + std::to_string(differing) + " frames differ from the plain form");
    check(most > 20, name + ": some smoke (" + std::to_string(most) + " puffs at most)");
}

} // namespace

int main() {
    const auto steady = [](const float seconds) { return [seconds](std::uint32_t) { return seconds; }; };
    const std::vector<formats::EnvWindLayer> calm;
    std::vector<formats::EnvWindLayer> wind(2);
    wind[0].direction[0] = 3.0f;
    wind[0].direction[2] = 1.0f;
    wind[0].max_height = 30.0f;
    wind[1].direction[0] = -1.0f;
    wind[1].direction[1] = 0.2f;
    wind[1].direction[2] = 6.0f;
    wind[1].max_height = 400.0f;
    compare("60 frames a second", calm, steady(1.0f / 60.0f));
    compare("240 frames a second", calm, steady(1.0f / 240.0f));
    compare("500 frames a second", calm, steady(1.0f / 500.0f));
    compare("in the wind", wind, steady(1.0f / 144.0f));
    compare("uneven frames, pauses", wind, [](const std::uint32_t frame) {
        return frame % 97 == 0 ? 0.0f : frame % 50 == 0 ? 0.09f : 0.004f + 0.003f * static_cast<float>(frame % 7);
    });

    // The train gone: its smoke fades and nothing is kept.
    {
        SmokePuffs puffs;
        auto sources = trains(0.0, {0.0f, 0.0f, 0.0f}, 0);
        for (int i = 0; i < 300; ++i) puffs.update(1.0f / 60.0f, sources, glm::vec4{1.0f}, texture_of);
        check(puffs.puffs() > 0, "smoke while the train is there");
        for (int i = 0; i < 60 * 60; ++i) puffs.update(1.0f / 60.0f, {}, glm::vec4{1.0f}, texture_of);
        check(puffs.puffs() == 0 && puffs.empty() && puffs.sprites().empty(), "none left after the train has gone");
    }

    // The texture's file: the engine's own in its folder, else RTS's smoke.
    {
        ExhaustSource s;
        check(viewer::exhaust_texture(s).str() == "GLOBAL/TEXTURES/t_diesel_smoke.ace", "RTS's smoke by default");
        const std::string folder = "RTS_2TE10M-0337", file = "dieselsmoke.ace";
        s.folder = folder;
        s.texture = file;
        check(viewer::exhaust_texture(s).str() == "TRAINS/TRAINSET/RTS_2TE10M-0337/dieselsmoke.ace", "the engine's own texture");
    }
    if (failures == 0) std::cout << "smoke puffs: ok\n";
    return failures == 0 ? 0 : 1;
}
