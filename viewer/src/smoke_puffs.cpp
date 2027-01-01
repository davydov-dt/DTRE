// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "smoke_puffs.hpp"

#ifdef OPENRTS_HAS_WGPU
#include <algorithm>
#include <cmath>
#include <string>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

namespace openrts::viewer {
namespace {

// 0..1 to a byte, as the sprites' colours are packed.
[[nodiscard]] std::uint32_t byte_of(const float value) {
    return static_cast<std::uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

} // namespace

core::VirtualPath exhaust_texture(const ExhaustSource& source) {
    if (!source.texture.empty()) {
        if (const auto folder = core::VirtualPath::parse("TRAINS/TRAINSET/" + std::string(source.folder))) {
            if (auto file = folder->resolve(source.texture)) return *file;
        }
    }
    return *core::VirtualPath::parse("GLOBAL/TEXTURES/t_diesel_smoke.ace");
}

void SmokePuffs::set_origin_shift(const glm::vec3& shift) {
    for (auto& [_, emitter] : emitters_) {
        for (auto& puff : emitter.puffs) puff.position -= shift;
    }
}

std::size_t SmokePuffs::puffs() const noexcept {
    std::size_t total = 0;
    for (const auto& [_, emitter] : emitters_) total += emitter.puffs.size();
    return total;
}

// rts1.exe 0x50D3B4: puffs at the exhaust's rate (more of them as the car
// runs), each pushed out along the nozzle, carried by the car's own motion
// fading away, rising as it thins, blown by the wind, growing until it is gone.
void SmokePuffs::update(const float elapsed, const std::span<const ExhaustSource> sources, const glm::vec4& light, const TextureOf& texture_of) {
    for (auto& [_, emitter] : emitters_) {
        emitter.seen = false;
        emitter.standing = emitter.puffs.size();
    }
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
        if (!emitter.textured && !source.glow) emitter.texture = texture_of(source);
        emitter.textured = true;
        if (source.rate > 0.0f && elapsed > 0.0f) send(emitter, source, elapsed);
    }
    // Exhausts gone (the car left, the train changed): their smoke goes on
    // fading. The sprites of one texture together: they are drawn so.
    order_.clear();
    std::size_t puffs = 0;
    bool grouped = true;
    for (auto& [_, emitter] : emitters_) {
        if (emitter.puffs.empty()) continue;
        grouped = grouped && (order_.empty() || order_.back()->texture <= emitter.texture);
        order_.push_back(&emitter);
        puffs += emitter.puffs.size();
    }
    if (!grouped) std::stable_sort(order_.begin(), order_.end(), [](const Emitter* a, const Emitter* b) { return a->texture < b->texture; });
    sprites_.clear();
    sprites_.reserve(puffs);
    for (auto* emitter : order_) move(*emitter, elapsed, light);
    order_.clear();
    std::erase_if(emitters_, [](const auto& entry) { return !entry.second.seen && entry.second.puffs.empty(); });
}

// The puffs a nozzle sends this frame (started in move()).
void SmokePuffs::send(Emitter& emitter, const ExhaustSource& source, const float elapsed) {
    const float rate = source.rate;
    const float magnitude = source.magnitude;
    const float spread = magnitude * source.dispersion;
    const float buoyancy = 1.0f - std::clamp(source.mass, 0.5f, 5.0f) * 0.1f; // 0.1 PROBABLE: 0x50D3B4's third input
    emitter.clock += elapsed;
    // More puffs as the car runs (and in the wind), so they keep together:
    // by the frame's time, so on a faster computer more of them, each living
    // shorter (the average stack of a diesel gaining speed: some 300 in the
    // air at 60 frames a second, 670 at 240).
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
    const auto spawn = [&](const float sent_magnitude, const float sent_spread, const float opacity) -> Puff& {
        Puff puff;
        puff.growth = sent_magnitude;
        puff.fade = sent_spread + 9.0f;
        puff.buoyancy = buoyancy;
        puff.opacity = opacity;
        puff.colour = source.colour;
        puff.rate = rate;
        emitter.puffs.push_back(puff);
        return emitter.puffs.back();
    };
    const float opacity = static_cast<float>(source.colour >> 24) / 255.0f;
    if (emitter.clock <= interval) {
        if (0.5f * interval < emitter.clock && emitter.clock - elapsed <= 0.5f * interval) spawn(1.0f, 0.5f, opacity * 0.5f).scale = magnitude;
        return;
    }
    std::uniform_int_distribution<int> tenth(0, 9);
    float left = elapsed;
    do {
        const float jitter = static_cast<float>(tenth(random_)) * 0.04f - 0.2f + 1.0f;
        float dispersion = spread;
        if (more > 1.0f) dispersion = (spread + 9.0f) / (0.3f * jitter * more) - 9.0f;
        auto& puff = spawn(magnitude * jitter, dispersion, opacity);
        if (left > interval) puff.age = left;
        left -= interval;
    } while (left >= interval);
    emitter.clock = 0.0f;
}

// A nozzle's puffs this frame: started, moved, the thinned out ones gone (the
// others keep their order), each a sprite.
void SmokePuffs::move(Emitter& emitter, const float elapsed, const glm::vec4& light) {
    const bool lives = emitter.life > 0.0f;
    const float thinnest = lives ? 0.3f : 0.01f;
    const glm::vec3 lit{light};
    std::uint32_t colour = 0;
    std::uint32_t tint = 0;
    bool tinted = false;
    std::size_t kept = 0;
    // `drag`: how much of the car's speed is left after dt.
    const auto step = [&](Puff puff, const float dt, const float drag) {
        puff.size += puff.growth * dt;
        puff.age += dt;
        float alpha = 0.0f;
        if (lives) {
            // A short puff: thickest at a fifth of its life, gone at its end.
            const float t = puff.age / emitter.life;
            if (t >= 1.0f) return;
            alpha = t < 0.2f ? t / 0.2f : 1.0f - (t - 0.2f) / 0.8f;
        } else {
            if (puff.size <= puff.growth || puff.growth <= 0.0f) {
                alpha = 0.7f * puff.growth / puff.size;
            } else {
                alpha = (1.0f - puff.size / puff.growth) / puff.fade + 0.7f;
            }
            if (alpha < 0.01f) return;
        }
        // The car's speed the puff left with goes in the still air: the
        // smoke's in some 0.3 s (ExhaustSource::drift_time), so a
        // running engine's smoke lies back from its stack. 0x50D3B4
        // takes it off at 8 % a second: the puffs kept the train's
        // speed for seconds and the smoke rose straight up over a
        // running engine (testers 2026-12-10, its drain pipe's most of
        // all). The snow off the wheels keeps that (12.5 s).
        puff.drift *= drag;
        const float lift = (1.0f - alpha) * puff.buoyancy;
        glm::vec3 way = puff.push * dt + puff.drift * dt + glm::vec3{0.0f, lift * dt, 0.0f};
        for (const auto& layer : wind_) {
            if (layer.max_height <= puff.position.y) continue;
            const float k = (1.0f - puff.position.y / layer.max_height) * dt * 0.1f / (std::max)(alpha, thinnest);
            way += glm::vec3{layer.direction[0], layer.direction[1], layer.direction[2]} * k;
        }
        puff.position += way;
        if (!tinted || puff.colour != colour) {
            tinted = true;
            colour = puff.colour;
            const glm::vec3 own{static_cast<float>((colour >> 16) & 0xFFu) / 255.0f, static_cast<float>((colour >> 8) & 0xFFu) / 255.0f,
                                static_cast<float>(colour & 0xFFu) / 255.0f};
            const glm::vec3 seen = own * lit * emitter.brightness;
            tint = byte_of(seen.b) << 16 | byte_of(seen.g) << 8 | byte_of(seen.r);
        }
        auto& sprite = sprites_.emplace_back();
        sprite.position = puff.position;
        sprite.radius = puff.scale * puff.size * emitter.nozzle_size;
        sprite.colour = byte_of(puff.opacity * alpha) << 24 | tint;
        sprite.texture = emitter.texture;
        emitter.puffs[kept++] = puff;
    };
    const float drag = std::exp(-elapsed / emitter.drift_time);
    for (std::size_t i = 0; i < emitter.standing; ++i) step(emitter.puffs[i], elapsed, drag);
    // Sent `age` ago, from where the nozzle was then; the frame's last one
    // just now, not moved yet (0x50D3B4 moves it from the next frame). Until
    // 2026-12-10 every new puff went a whole frame with the car from the
    // nozzle where it is now: the smoke came out ahead of the stack, the
    // further the faster (testers).
    for (std::size_t i = emitter.standing; i < emitter.puffs.size(); ++i) {
        auto puff = emitter.puffs[i];
        const float dt = (std::max)(puff.age, 0.0f);
        puff.age = 0.0f;
        puff.size = 1.0f; // 0x50D3B4: a new puff (size below 1) starts at 1
        puff.push = emitter.direction * (emitter.nozzle_size * 1.4f * puff.growth * puff.rate);
        puff.drift = emitter.velocity;
        puff.position = emitter.nozzle - emitter.velocity * dt;
        step(puff, dt, std::exp(-dt / emitter.drift_time));
    }
    emitter.puffs.resize(kept);
}

} // namespace openrts::viewer
#endif
