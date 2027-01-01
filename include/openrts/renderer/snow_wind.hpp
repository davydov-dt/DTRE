// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Snow in the wind round the eye (2026-12-08, beyond snow_eddies; the World
// tab, off by default): the air in a volume round the eye solved on the GPU
// (snow_wind.cpp, shaders/world/wind_volume.wgsl), so it flows round the
// trains' cars and is still under roofs, in cuttings and behind buildings;
// the snow lying on the ground blown along it (drifting snow, "позёмка");
// the snow thrown up from under the trains carried by it. What the CPU
// decides for it is here (no GPU): where the volume and the shelters' map
// stand, the wind near the ground, how much snow each bogie throws up.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::renderer {

// The setting (read each frame; it takes snow_eddies on too).
inline bool& snow_wind_volume() {
    static bool on = false;
    return on;
}

// The volume of air round the eye: cells a side, metres a cell, how many
// of its cells are below the eye's (the rest above: the snow comes from
// there). 64 × 32 × 64 m: the snow's box at the reach's default 30 m.
inline constexpr int wind_cells_x = 64;
inline constexpr int wind_cells_y = 32;
inline constexpr int wind_cells_z = 64;
inline constexpr double wind_cell = 1.0;
inline constexpr int wind_cells_below = 12;
// Its pressure solved by so many Jacobi steps a frame (an even number),
// each frame from the last frame's.
inline constexpr int wind_pressure_steps = 16;

// The volume's lowest cell in the world (whole cells) for the eye there.
[[nodiscard]] inline glm::ivec3 wind_window(const glm::dvec3& eye_world) {
    return {static_cast<int>(std::floor(eye_world.x / wind_cell)) - wind_cells_x / 2,
            static_cast<int>(std::floor(eye_world.y / wind_cell)) - wind_cells_below,
            static_cast<int>(std::floor(eye_world.z / wind_cell)) - wind_cells_z / 2};
}

// A remainder from 0 to n - 1 (a cell's place in the volume's texture: the
// volume wraps round as it moves, each cell kept where it was).
[[nodiscard]] inline int wrap_cell(const int c, const int n) {
    const int r = c % n;
    return r < 0 ? r + n : r;
}

// The wind near the surface below (the ground, a roof) as a part of the
// weather's, taken at 10 m: a logarithmic profile over snow (roughness
// 3 cm), half of it at half a metre, at most 1.15 higher up. The same in
// wind_volume.wgsl and weather_flow.wgsl.
inline constexpr float snow_roughness = 0.03f;
[[nodiscard]] inline float wind_near_ground(const float height) {
    const float z = (std::max)(height, 0.0f);
    return std::clamp(std::log((z + snow_roughness) / snow_roughness) / std::log((10.0f + snow_roughness) / snow_roughness), 0.0f, 1.15f);
}

// The shelters' map: the still world (the ground, buildings, roofs, bridges;
// no trains) seen from above round the eye, its topmost surface's height a
// texel, opened (thin things, wires, masts and lamps, taken out, wide ones
// kept). The snow falls nowhere under it and the volume's air is still
// there. Texels a side; half its side: the snow's box and a margin.
inline constexpr std::uint32_t cover_size = 512;
[[nodiscard]] inline float cover_half(const float reach) {
    return std::clamp(reach, 18.0f, 60.0f) + 16.0f;
}
// Things narrower than about this (m) are taken out of it.
inline constexpr float cover_thin = 0.9f;

// Where the map was drawn last: its centre (world x, z), its half side,
// when (the weather's clock, s).
struct CoverPlace {
    glm::dvec2 centre{0.0};
    float half = 0.0f;
    double time = 0.0;
    bool valid = false;
};

// Whether to draw it again for the eye at `eye` (world x, z) now: none
// yet, the eye 12 m from its centre, another reach, or 3 s since (tiles
// streamed in, the map editor's edits).
[[nodiscard]] inline bool cover_stale(const CoverPlace& cover, const glm::dvec2& eye, const float half, const double now) {
    if (!cover.valid) return true;
    if (std::abs(cover.half - half) > 0.5f) return true;
    if (now - cover.time > 3.0 || now < cover.time) return true;
    return glm::length(eye - cover.centre) > 12.0;
}

// Its centre for the eye: on whole texels of the world, so that its edges
// stay where they were from one drawing to the next.
[[nodiscard]] inline glm::dvec2 cover_centre(const glm::dvec2& eye, const float half) {
    const double texel = 2.0 * static_cast<double>(half) / static_cast<double>(cover_size);
    return glm::round(eye / texel) * texel;
}

// Snow thrown up by a train (TrainView::snow_dust_emitters): a bogie, or
// the leading car's front ploughing it aside.
struct SnowDustEmitter {
    std::uint64_t key = 0;
    glm::vec3 position{};  // scene: at the rail
    glm::vec3 velocity{};  // the car's, m/s
    glm::vec3 across{1.0f, 0.0f, 0.0f}; // its side, unit
    float strength = 0.0f; // 0..1: its speed and the snow lying
    bool plough = false;
};

// Grains a second a bogie throws up at full strength; one in four of them
// a soft puff (the cloud), the rest grains.
inline constexpr float snow_dust_rate = 600.0f;
inline constexpr float snow_dust_life = 3.0f; // s, a grain's longest

// How many each emitter sends this step (the GPU's ring of grains): rate ×
// strength × dt, the fraction carried to its next step; all together at
// most `most` (the ring's room over a grain's life: the nearer emitters
// first, as given).
class SnowDustAccount {
public:
    [[nodiscard]] std::vector<std::uint32_t> step(const std::vector<SnowDustEmitter>& emitters, const float dt, const float rate,
                                                  const std::uint32_t most) {
        std::vector<std::uint32_t> counts(emitters.size(), 0u);
        std::unordered_map<std::uint64_t, float> kept;
        std::uint32_t total = 0;
        for (std::size_t i = 0; i < emitters.size(); ++i) {
            const auto& e = emitters[i];
            float owed = (carried_.count(e.key) ? carried_[e.key] : 0.0f) + rate * std::clamp(e.strength, 0.0f, 1.0f) * (std::max)(dt, 0.0f);
            auto n = static_cast<std::uint32_t>(owed);
            if (total + n > most) n = most > total ? most - total : 0u;
            owed -= static_cast<float>(n);
            // What could not be sent is not kept owing (the ring is full):
            // only the fraction of a grain.
            owed = (std::max)(owed, 0.0f);
            kept[e.key] = owed - std::floor(owed);
            counts[i] = n;
            total += n;
        }
        carried_ = std::move(kept);
        return counts;
    }

private:
    std::unordered_map<std::uint64_t, float> carried_;
};

} // namespace openrts::renderer
