// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The lamps' and the signals' light in the air (openRTS's own, the new
// renderer; docs/experimental-effects.md, "The lamps' light in the air"):
// what the damp, the haze, the rain and the snow scatter of it towards the
// eye, a glow round a lamp and the cone of its beam. LightShaftRenderer draws
// it, each lamp as a rectangle of the half-size image, its light along the
// view ray worked out in the pixel. Here, without the video card: how thick
// the air is, and which lamps are drawn, where.

#include <cstdint>
#include <span>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <openrts/renderer/mist.hpp>
#include <openrts/renderer/model_renderer.hpp>

namespace openrts::renderer {

// How much of a light the air scatters, per metre (3 over the visibility in
// metres): a clear dry night 0.0001 (some 30 km), the mist's damp in all the
// air and the rain or snow falling; the mist's layer on the ground apart
// (SceneMist).
[[nodiscard]] float air_scattering(const AirWeather& weather, const Mist& mist) noexcept;

// A lamp for the shader (LampInAir in effects/light_shafts_lamps.wgsl).
struct LampInAir {
    glm::mat4 to_light{1.0f};
    glm::vec4 size{0.0f};   // ModelExtraLight::size
    glm::vec4 colour{0.0f}; // rgb: its light at 1 m (linear, the scene's units); w: its softening squared (m2)
    glm::vec4 shape{0.0f};  // x: its kind, y: where its edge starts to fade, z: its own reach, w: how far from it it is drawn (m)
    glm::vec4 place{0.0f};  // xyz: the lamp
};
static_assert(sizeof(LampInAir) == 128);

struct LampAirView {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::vec3 eye{};
    std::uint32_t width = 1, height = 1; // of the image they are drawn in
    float air = 0.0f;      // air_scattering()
    SceneMist mist;        // its layer, as drawn
    float air_strength = 1.0f; // the setting's
    float strength = 1.0f; // the lamps' by day (SceneEffectStats::lamp_strength)
    float daylight = 0.0f; // 0 night .. 1 day: by day a far fainter glow goes unseen
};

struct LampsInAir {
    std::vector<LampInAir> lamps;
    std::vector<glm::vec4> rects; // of each, its corners in clip space: x0, y0, x1, y1
    float covered = 0.0f;         // their area, in images
    [[nodiscard]] bool any() const noexcept { return !lamps.empty(); }
};

// At most so many lamps, covering the image at most so many times over (the
// glow is cut off nearer to the lamps to keep to it): what the pass costs
// at a station lit by a hundred floodlights.
inline constexpr std::size_t lamps_in_air_most = 256;
inline constexpr float lamps_in_air_covered = 24.0f;

// The lamps whose light in the air is seen: each as far from it as its glow
// is still seen, fading to nothing there.
[[nodiscard]] LampsInAir lamps_in_air(std::span<const SceneLight> lights, const LampAirView& view);

// The rectangle (clip space: x0, y0, x1, y1) a sphere is seen in, within the
// image; x1 <= x0 when it is out of view.
[[nodiscard]] glm::vec4 sphere_rectangle(const glm::mat4& view, const glm::mat4& projection, const glm::vec3& centre, float radius) noexcept;

} // namespace openrts::renderer
