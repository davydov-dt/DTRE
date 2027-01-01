// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The trains' side mirrors (docs/experimental-effects.md, "Side mirrors"):
// the scene seen from the eye mirrored in the glass's plane, drawn into a
// small image before the frame, the image laid on the glass within it. Here
// the view through a glass, which glasses are drawn, and (SideMirrors) their
// images and the pass laying them on. Which faces of a model are mirrors:
// assets/mirror_faces.hpp.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace openrts::renderer {

// The setting "Side mirrors".
enum class SideMirrorQuality : std::uint8_t { off, ordinary, detailed };

// A mirror's glass in the scene.
struct MirrorGlass {
    std::uint64_t id{};            // the same mirror from frame to frame
    std::vector<glm::vec3> points; // its triangles, three points each
    glm::vec3 centre{};
    glm::vec3 normal{0.0f, 0.0f, 1.0f}; // the way the glass looks, unit
    // The way it reflects by: the glass's own, or as the driver has turned it
    // (aimed_mirror); unit.
    glm::vec3 plane{0.0f, 0.0f, 1.0f};
    float area{}; // m2
};

// How the mirrors are drawn at a quality.
struct SideMirrorLimits {
    float distance = 0.0f;      // m: farther ones keep their own material, from 4/5 of it fading into it
    float least_pixels = 0.0f;  // of the glass's side on the screen, below: its own material
    float pixels = 1.0f;        // of the image for one of the screen's
    std::uint32_t most_side = 0;  // of an image, pixels
    std::size_t in_a_frame = 0; // drawn in one frame at most; the others wait their turn
    float draw_distance = 0.0f; // m: the world's objects seen in them
};
[[nodiscard]] SideMirrorLimits side_mirror_limits(SideMirrorQuality quality) noexcept;

// Images at once: more mirrors than that in view keep their own material.
inline constexpr std::size_t side_mirror_images = 4;

// Part of the reflecting plane: the image's place on it. The scene's axes are
// left-handed (x right, y up, z ahead), and so are `right`, `up` and the
// plane's normal.
struct MirrorWindow {
    glm::vec3 centre{}, normal{0.0f, 0.0f, 1.0f}, right{1.0f, 0.0f, 0.0f}, up{0.0f, 1.0f, 0.0f};
    glm::vec2 low{}, high{}; // along right and up from `centre`, m
};
struct MirrorView {
    glm::vec3 eye{};           // the eye mirrored
    glm::mat4 view{1.0f};      // mirrored in x as the scene's own (ViewerCamera::view)
    glm::mat4 projection{1.0f}; // reversed z; its near plane is the mirror's
    MirrorWindow window;
};
// The view from `eye` by the glass; none from behind it or along it.
[[nodiscard]] std::optional<MirrorView> mirror_view(const MirrorGlass& glass, const glm::vec3& eye, float far_plane);
// Where in the image (0..1, y down) the eye looking at `point` of the glass
// sees; the shader's own (world/side_mirror.wgsl).
[[nodiscard]] glm::vec2 mirror_uv(const MirrorWindow& window, const glm::vec3& eye, const glm::vec3& point);

// The way a mirror turned for a driver whose eye is at `seat` reflects by: so
// that they look `back` in it, along the train. No farther than 35 degrees
// from its glass's own way: a mirror is turned that much on its arm at most.
[[nodiscard]] glm::vec3 aimed_mirror(const glm::vec3& centre, const glm::vec3& normal, const glm::vec3& seat, const glm::vec3& back);

// Whether a car's body stands between the eye and its mirror on the other
// side: all in the car's space (x across, y up from the rails, z along it),
// `low` and `high` its bounds. Not within 2.5 m along the car of the mirror:
// a cab is seen through.
[[nodiscard]] bool behind_body(const glm::vec3& eye, const glm::vec3& glass, const glm::vec3& low, const glm::vec3& high) noexcept;

// A mirror to be seen this frame.
struct MirrorChoice {
    std::size_t glass{}; // in the list given
    float pixels{};      // its side on the screen
    float share = 1.0f;  // of the reflection over the glass's own material
};
// Those of `glasses` seen from their front, in view, near and large enough,
// the largest on the screen first, side_mirror_images at most.
// `pixels_at_metre`: the screen's height over 2 tan(half the vertical angle).
[[nodiscard]] std::vector<MirrorChoice> choose_mirrors(std::span<const MirrorGlass> glasses, const glm::vec3& eye, const glm::mat4& view_projection,
                                                       float pixels_at_metre, const SideMirrorLimits& limits);

// Which of the chosen are drawn anew this frame, and into which image: those
// with none first, then the longest waiting.
class MirrorTurns {
public:
    struct Turn {
        std::size_t choice{}; // in the list given
        std::size_t image{};
    };
    // `drawn`: `limits.in_a_frame`, or all when it is none less than they are.
    [[nodiscard]] std::vector<Turn> next(std::span<const MirrorChoice> chosen, std::span<const MirrorGlass> glasses, std::size_t in_a_frame);
    // The image that shows the mirror; none: not drawn yet.
    [[nodiscard]] std::optional<std::size_t> image_of(std::uint64_t id) const noexcept;
    void clear() noexcept;

private:
    struct Image {
        std::uint64_t id{};
        std::uint64_t drawn{}; // the frame it was
        std::uint64_t wanted{};
        bool used = false;
    };
    Image images_[side_mirror_images];
    std::uint64_t frame_ = 0;
};

// The side in pixels of a mirror's image: `pixels` of the screen by the
// quality's share, in steps, so it is not made again at every move.
[[nodiscard]] std::uint32_t mirror_image_side(float pixels, const SideMirrorLimits& limits) noexcept;

} // namespace openrts::renderer

#ifdef OPENRTS_HAS_WGPU
#include <memory>

#include <webgpu/webgpu.h>

namespace openrts::renderer {

// The images and the pass laying them on the glasses.
class SideMirrors {
public:
    // A glass with its image, this frame.
    struct Shown {
        std::vector<glm::vec3> points;
        glm::vec3 normal{};
        MirrorWindow window; // as its image was drawn, where the mirror is now
        std::size_t image{};
        float share = 1.0f;
    };

    // `format`: the frame's; the images' too, so the scene's pipelines draw
    // into them as into it.
    SideMirrors(WGPUDevice device, WGPUTextureFormat format);
    ~SideMirrors();
    SideMirrors(const SideMirrors&) = delete;
    SideMirrors& operator=(const SideMirrors&) = delete;

    [[nodiscard]] bool ready() const noexcept;
    // The pass drawing into an image of that size (made when it is another);
    // nullptr: no room for it. The caller ends and releases it.
    [[nodiscard]] WGPURenderPassEncoder begin(WGPUCommandEncoder encoder, std::size_t image, std::uint32_t width, std::uint32_t height,
                                              const glm::vec4& clear);
    // This frame's glasses, replacing the last frame's.
    void show(std::vector<Shown> shown);
    [[nodiscard]] bool any() const noexcept;
    // Over the glasses, in the frame's main pass after what is solid.
    void render(WGPURenderPassEncoder pass, const glm::mat4& view_projection, const glm::vec3& eye);
    // Their pixels in the temporal AA's mask (TemporalAA::reactive_target),
    // as render() drew them: what is in a mirror has no motion of its own.
    bool render_mask(WGPURenderPassEncoder pass);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
#endif
