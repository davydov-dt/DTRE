// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The puffs of the exhausts' smoke without the video card
// (docs/world-objects.md, "Diesel smoke"): sent, moved and faded as rts1.exe
// 0x50D3B4 does, into the sprites SmokeView draws.

#ifdef OPENRTS_HAS_WGPU
#include <cstddef>
#include <cstdint>
#include <functional>
#include <random>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/environment.hpp>
#include <openrts/renderer/glow_sprites.hpp>

namespace openrts::viewer {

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
    // Its texture: the file its engine names, in the car's folder (under
    // TRAINS/TRAINSET); none named: RTS's smoke. Looked up for a nozzle not
    // seen before only (exhaust_texture), so the names are the car's own,
    // good while the sources are.
    std::string_view folder;
    std::string_view texture;
    bool glow = false;         // no texture: the round glow
};

// The texture's file of a source (not a glow's).
[[nodiscard]] core::VirtualPath exhaust_texture(const ExhaustSource& source);

class SmokePuffs {
public:
    // A nozzle's texture: its sprites' id (renderer::GlowSpriteRenderer).
    using TextureOf = std::function<std::uint32_t(const ExhaustSource&)>;

    void set_wind(std::vector<formats::EnvWindLayer> wind) { wind_ = std::move(wind); }
    void set_origin_shift(const glm::vec3& shift);
    // `light`: on a surface facing up (RGBA).
    void update(float elapsed, std::span<const ExhaustSource> sources, const glm::vec4& light, const TextureOf& texture_of);
    // The last update's sprites, those of one texture together (the
    // textures' ids growing).
    [[nodiscard]] std::span<renderer::GlowSprite> sprites() noexcept { return sprites_; }
    [[nodiscard]] std::size_t puffs() const noexcept;
    [[nodiscard]] bool empty() const noexcept { return emitters_.empty(); }

private:
    struct Puff {
        glm::vec3 position{};
        float size = 0.0f;  // [3]: grows from 1 by the magnitude a second
        glm::vec3 push{};   // [18..20]
        float growth{};     // [6] the magnitude it was sent with
        glm::vec3 drift{};  // [14..16]
        float fade{};       // [7] its dispersion + 9
        float scale = 1.0f; // [4]
        float buoyancy{};   // how it rises as it thins, by [9] its mass
        float age{};        // seconds (life); sent this frame: how long ago
        float opacity{};    // [13]
        std::uint32_t colour{}; // [10..12], ARGB
        float rate{};       // [8]
    };
    struct Emitter {
        std::vector<Puff> puffs;
        std::size_t standing{}; // of them, the ones sent before this frame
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

    void send(Emitter& emitter, const ExhaustSource& source, float elapsed);
    void move(Emitter& emitter, float elapsed, const glm::vec4& light);

    std::vector<formats::EnvWindLayer> wind_;
    std::unordered_map<std::uint64_t, Emitter> emitters_;
    std::vector<Emitter*> order_;                // by texture, this frame
    std::vector<renderer::GlowSprite> sprites_;  // its memory kept from frame to frame
    std::minstd_rand random_{19750331u};
};

} // namespace openrts::viewer
#endif
