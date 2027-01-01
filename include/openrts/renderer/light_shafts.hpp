// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Light shafts (openRTS's own, the HDR experimental path; RTS never had
// them): the sun's light the air scatters towards the eye where nothing
// shades it, so the shadows of trees, masts, bridges, the cab's frame and
// the clouds stand in the air as beams.
//
// At half the frame's size each pixel's view ray is marched from the eye to
// what the camera's depth pre-pass shows there (SceneEffects::camera_depth),
// 32 steps closer together near the eye, each asking the effects' shadows
// (the cab's map, the cascades; group 2 of the experimental pipelines) and
// the clouds' shadow whether the sun reaches it; past the last cascade on to
// 1.5 km with the clouds' shadow only. The air: a thin dust outdoors (more
// in haze and fog: RTS's fog distance), a dustier one inside the room the
// engineer is in (the cab's or salon's box), where a beam through a window
// shows over a metre. A Henyey-Greenstein phase (g 0.7) brightens them
// towards the sun. The result is blurred along the frame's depth and taken
// up to the frame's size by depth, and the tone mapper adds it to the scene
// before its exposure (scene-linear).

#ifdef OPENRTS_HAS_WGPU
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <webgpu/webgpu.h>

#include <openrts/renderer/model_renderer.hpp>

namespace openrts::renderer {

// The room the eye is in: world -> its space, and its box there.
struct LightShaftRoom {
    glm::mat4 to_room{1.0f};
    glm::vec3 lower{}, upper{};
};

// A lamp's beam (a headlight's, a searchlight's cone) in falling snow or
// rain: the air in it shines (openRTS, 2026-11-24).
struct LightShaftBeam {
    glm::vec3 apex{};
    glm::vec3 axis{0.0f, 0.0f, 1.0f};
    float reach = 0.0f;   // m
    float tangent = 0.0f; // of the cone's half angle
    glm::vec3 colour{1.0f};
};

// The lamps' beams in the falling snow or rain (at most four), and how much
// the air scatters (per metre; 0: none).
struct LightShaftBeams {
    std::array<LightShaftBeam, 4> beams{};
    std::uint32_t count = 0;
    float air = 0.0f;
    [[nodiscard]] bool any() const noexcept { return count > 0 && air > 0.0f; }
};

struct LightShaftFrame {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f}; // reversed Z (depth.hpp)
    glm::vec3 eye{};
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    float strength = 1.0f;       // 0..4, 1 as made
    float shadow_distance = 250.0f; // m: the last cascade's end (SceneEffectSettings)
    float fog_end = 3000.0f;     // m: RTS's fog distance (the haze thickens the dust)
    std::optional<LightShaftRoom> room;
    LightShaftBeams beams;
    // The lamps' and the signals' light in the air (lamp_air.hpp): the
    // frame's lights (LightRings::all) and how much the air scatters of
    // theirs per metre (0: none); their strength by day and how full the day
    // is (SceneEffectStats). In place of `beams`.
    std::span<const SceneLight> lamps;
    // The mist's layer (SceneMist) comes on top; `air_strength` 0..4 as made 1.
    float air = 0.0f;
    SceneMist mist;
    float air_strength = 1.0f;
    float lamp_strength = 1.0f;
    float daylight = 0.0f;
    // The frame's motion (MotionVectors, the frame's size) when the TAA or
    // DLSS ran this frame: the shafts then keep a history of their own, the
    // jitter's flicker averaged away (null: none).
    WGPUTextureView motion = nullptr;
};

class LightShaftRenderer {
public:
    explicit LightShaftRenderer(WGPUDevice device);
    ~LightShaftRenderer();
    LightShaftRenderer(const LightShaftRenderer&) = delete;
    LightShaftRenderer& operator=(const LightShaftRenderer&) = delete;

    [[nodiscard]] bool ready() const noexcept;
    // This frame's shafts at the frame's size (scene-linear, for
    // ToneMapper::render), from `depth` (the camera's depth pre-pass,
    // single-sample) and `effects` (SceneEffects::bind_group()). Null when
    // it cannot (no depth, not ready).
    [[nodiscard]] WGPUTextureView render(WGPUCommandEncoder encoder, WGPUBindGroup effects, WGPUTextureView depth,
                                         const LightShaftFrame& frame);
    // The texture render() last gave the view of (RGBA16Float), for a
    // capture's report; null before.
    [[nodiscard]] WGPUTexture texture() const noexcept;
    // The lamps whose light in the air render() last drew, and their
    // rectangles' area in images.
    struct LampAirStats {
        std::size_t lamps = 0;
        float covered = 0.0f;
    };
    [[nodiscard]] LampAirStats lamp_air() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
#endif
