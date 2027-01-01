// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The morning's mist on the ground (openRTS's own, the new renderer;
// docs/experimental-effects.md, "The mist"): thin patches a metre or two
// high over the grass, the ditches and the hollows, thinner over the
// tracks, drifting slowly. Not a fog: what stands behind stays seen
// (GroundMistFrame::most).
//
// A map of the ground round the eye (GroundMistMap, made on the CPU from the
// route's terrain and tracks) says where it lies and how much. A pass at
// half the frame's size marches each pixel's ray through it, 20 steps out to
// `ground_mist_reach`, to what the camera's depth shows; the sky's light and
// the sun's, with its shadows, light it; a second pass lays it over the
// frame before the AA. The damp air over it shines towards the low sun, the
// trees' shadows standing in it. The patches are a picture made here, the same on
// every PC; they stand on the route's ground and drift by the game's clock,
// so all players of a network game see the same ones.
//
// With it the dew (Mist::dew), drawn over the frame before it: a film on the
// ballast and the sleepers, drops on the grass.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::renderer {

inline constexpr float ground_mist_reach = 320.0f; // m

// A track's bed: its footprint in route metres (tile * 2048 + the tile's
// own), as GrassBlockers' boxes: its middle, its first axis, its half sizes.
struct GroundMistBed {
    double x = 0.0, z = 0.0;
    double ax = 1.0, az = 0.0;
    double half_a = 0.0, half_b = 0.0;
    double y = 0.0;                    // the track's height at its middle (route metres)
    double rise_a = 0.0, rise_b = 0.0; // and how it rises a metre along the axes
};

struct GroundMistMap {
    static constexpr int cells = 256;
    static constexpr double cell = 3.0;          // m
    static constexpr double side = cells * cell; // m
    static constexpr double snap = 48.0;         // m: it is made anew each so far
    double west = 0.0, south = 0.0;              // its corner, route metres
    double base = 0.0;                           // m: the height its heights are over
    std::vector<float> texels;                   // four a cell, x then z: the ground over the base (m), how much mist lies there, 1 on a track's bed, 0
    std::vector<std::uint16_t> halves;           // the same as the texture has it (RGBA16F)
    // The wet surfaces' (wet_places.hpp), likewise: the ground and the nearest
    // track over the base (m), 1 on its bed, how deep a hollow it is (m under
    // the ground some 40 m round it).
    std::vector<std::uint16_t> wet_halves;
    std::uint64_t number = 0;                    // another one with every map made
    [[nodiscard]] bool covers(double x, double z) const noexcept; // the eye still near enough its middle
};
// The map round a point of the route. `ground`: the terrain's height there
// (none: no mist). In a hollow more lies, on a rise and over the tracks less.
[[nodiscard]] GroundMistMap make_ground_mist_map(double x, double z, const std::function<std::optional<float>(double, double)>& ground,
                                                 std::span<const GroundMistBed> beds);
// The same in parts, so that no frame waits for it: the heights read some a
// frame where the terrain is at hand, the map then made on another thread.
struct GroundMistSurvey {
    double west = 0.0, south = 0.0; // the map's corner
    std::vector<GroundMistBed> beds;
    std::vector<float> heights; // of its points so far, the route's metres (no ground: NaN)
    [[nodiscard]] bool whole() const noexcept;
    // Reads `most` more of them at most.
    void read(const std::function<std::optional<float>(double, double)>& ground, std::size_t most);
};
[[nodiscard]] GroundMistSurvey survey_ground_mist(double x, double z, std::span<const GroundMistBed> beds);
[[nodiscard]] GroundMistMap make_ground_mist_map(const GroundMistSurvey& survey);

// The patches' picture: `size` x `size`, 0..255, wrapping on all sides.
[[nodiscard]] std::vector<std::uint8_t> ground_mist_patches(int size);
// Where the picture stands at a point of the route at a time of day (s), in
// turns of it: the patches (0) and the finer wisps in them (1). Whole turns
// a day, so midnight does not show.
[[nodiscard]] glm::vec2 ground_mist_drift(int which, double x, double z, double time_of_day) noexcept;

} // namespace openrts::renderer

#ifdef OPENRTS_HAS_WGPU
#include <webgpu/webgpu.h>

#include <openrts/renderer/light_shafts.hpp>

namespace openrts::renderer {

struct GroundMistFrame {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f}; // reversed Z (depth.hpp)
    glm::vec3 eye{};
    std::uint32_t width = 1, height = 1;
    std::shared_ptr<const GroundMistMap> map;
    double eye_x = 0.0, eye_z = 0.0; // the eye in route metres
    double origin_y = 0.0;           // the scene's origin's height
    double time_of_day = 0.0;        // s
    float thickness = 0.0f;          // Mist::patches, by the player's strength
    float most = 0.6f;               // the greatest optical depth of a ray
    float glow = 0.0f;               // Mist::glow, likewise
    float dew = 0.0f;                // Mist::dew
    std::optional<LightShaftRoom> room;
};

class GroundMistRenderer {
public:
    explicit GroundMistRenderer(WGPUDevice device);
    ~GroundMistRenderer();
    GroundMistRenderer(const GroundMistRenderer&) = delete;
    GroundMistRenderer& operator=(const GroundMistRenderer&) = delete;
    [[nodiscard]] bool ready() const noexcept;
    // The dew and the mist over `target` (the frame's light, linear, hdr_format), from
    // `depth` (the camera's depth pre-pass) and `effects`
    // (SceneEffects::bind_group()). False: nothing drawn.
    bool render(WGPUCommandEncoder encoder, WGPUTextureView target, WGPUBindGroup effects, WGPUTextureView depth, const GroundMistFrame& frame);
    // `scene`, the frame before render(), without the mist its shaders laid
    // over it, some 640 pixels wide: what the auto exposure measures. Null:
    // it could not be made. `frame` needs no map.
    struct Bare {
        WGPUTextureView view = nullptr;
        std::uint32_t width = 0, height = 0;
    };
    [[nodiscard]] Bare bare(WGPUCommandEncoder encoder, WGPUTextureView scene, WGPUBindGroup effects, WGPUTextureView depth, const GroundMistFrame& frame);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
#endif
