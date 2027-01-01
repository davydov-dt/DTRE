// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where the frame's `update` stage goes (the `perf update:` line, the frame
// log's upd_* columns): the scene's update timed in parts, one after
// another (mark() gives the time since the last mark to a part), and the
// window's own share (the input, the camera, the sound, the environment) as
// what the stage took beyond them. Only the window's thread marks.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace openrts::viewer {

enum class UpdatePart {
    controls,  // the editor, the inspector, the camera's modes
    train,     // the trains: their simulation, the cab, the network
    signals,   // the signals and the dispatcher
    terrain,   // the ground's tiles, the water and the grass near the eye
    sky,       // the sky's state, the lightning, the openRTS sky
    streaming, // the route's tiles and models asked for and taken in
    library,   // the models made and uploaded, reloads
    lights,    // the lamps gathered for the frame (collect_lights)
    world,     // the world's sounds, crossings, retarders, roads, cargo
    effects,   // the rain, the smoke, the snow and their sounds
    count
};
constexpr std::size_t update_part_count = static_cast<std::size_t>(UpdatePart::count);
constexpr std::array<const char*, update_part_count> update_part_names{
    "controls", "train", "signals", "terrain", "sky", "streaming", "library", "lights", "world", "effects"};

struct UpdateParts {
    std::array<double, update_part_count> ms{};
    // The grass near the eye built again (renderer::grass_update_stats) and
    // the lamps gathered, this frame.
    double grass_ms = 0.0;
    std::uint32_t grass_rebuilds = 0;
    std::uint32_t lamps = 0;
    std::uint32_t lamp_instances = 0; // the instances whose lamps were looked at

    void start() noexcept { last_ = std::chrono::steady_clock::now(); }
    void mark(const UpdatePart part) noexcept {
        const auto now = std::chrono::steady_clock::now();
        ms[static_cast<std::size_t>(part)] += std::chrono::duration<double, std::milli>(now - last_).count();
        last_ = now;
    }
    void clear() noexcept { *this = UpdateParts{}; }
    [[nodiscard]] double sum() const noexcept {
        double total = 0.0;
        for (const double each : ms) total += each;
        return total;
    }

private:
    std::chrono::steady_clock::time_point last_ = std::chrono::steady_clock::now();
};

// This frame's (the window clears it before the scene's update).
inline UpdateParts& update_parts() noexcept {
    static UpdateParts parts;
    return parts;
}

} // namespace openrts::viewer
