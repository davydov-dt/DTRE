// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/side_mirrors.hpp>

#include <algorithm>
#include <cmath>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

namespace openrts::renderer {

namespace {

// Of a way's angle to the glass: seen flatter than this it shows nothing.
constexpr float least_facing = 0.08f;

} // namespace

SideMirrorLimits side_mirror_limits(const SideMirrorQuality quality) noexcept {
    switch (quality) {
        case SideMirrorQuality::ordinary:
            return {.distance = 25.0f, .least_pixels = 14.0f, .pixels = 1.25f, .most_side = 512, .in_a_frame = 2, .draw_distance = 600.0f};
        case SideMirrorQuality::detailed:
            return {.distance = 45.0f, .least_pixels = 10.0f, .pixels = 2.0f, .most_side = 1024, .in_a_frame = 2, .draw_distance = 1500.0f};
        case SideMirrorQuality::off: break;
    }
    return {};
}

std::optional<MirrorView> mirror_view(const MirrorGlass& glass, const glm::vec3& eye, const float far_plane) {
    const auto& n = glass.plane;
    const float ahead = glm::dot(eye - glass.centre, n);
    if (!(ahead > 0.02f) || glass.points.empty() || !(glm::dot(eye - glass.centre, glass.normal) > 0.0f)) return std::nullopt;
    MirrorView out;
    out.eye = eye - 2.0f * ahead * n;
    const glm::vec3 away = std::fabs(n.y) < 0.95f ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{0.0f, 0.0f, 1.0f};
    const auto up = glm::normalize(away - n * glm::dot(away, n));
    const auto right = glm::cross(up, n);
    auto& window = out.window;
    window.centre = glass.centre;
    window.normal = n;
    window.right = right;
    window.up = up;
    // The glass as the eye sees it on the plane.
    glm::vec2 low{1e9f}, high{-1e9f};
    for (const auto& p : glass.points) {
        const float towards = glm::dot(eye - p, n);
        if (!(towards > 0.25f * ahead)) return std::nullopt; // turned so far that the eye sees it edge on
        const auto at = eye + (p - eye) * (ahead / towards) - glass.centre;
        const glm::vec2 here{glm::dot(at, right), glm::dot(at, up)};
        low = glm::min(low, here);
        high = glm::max(high, here);
    }
    // A little round it, for the image's filtering at its edge.
    const auto margin = (high - low) * 0.02f + 0.001f;
    window.low = low - margin;
    window.high = high + margin;
    // The view: x to its right, y up, -z ahead; mirrored in x as the scene's.
    out.view = glm::mat4{glm::vec4{right.x, up.x, -n.x, 0.0f}, glm::vec4{right.y, up.y, -n.y, 0.0f}, glm::vec4{right.z, up.z, -n.z, 0.0f},
                         glm::vec4{-glm::dot(right, out.eye), -glm::dot(up, out.eye), glm::dot(n, out.eye), 1.0f}};
    const auto from = glass.centre - out.eye;
    const float x = glm::dot(from, right), y = glm::dot(from, up);
    const float left = x + window.low.x, right_side = x + window.high.x, bottom = y + window.low.y, top = y + window.high.y;
    const float near = ahead, far = (std::max)(far_plane, 2.0f * ahead);
    glm::mat4 m{0.0f};
    m[0][0] = 2.0f * near / (right_side - left);
    m[1][1] = 2.0f * near / (top - bottom);
    m[2][0] = (right_side + left) / (right_side - left);
    m[2][1] = (top + bottom) / (top - bottom);
    m[2][2] = near / (far - near); // 1 at the mirror, 0 far away
    m[2][3] = -1.0f;
    m[3][2] = far * near / (far - near);
    out.projection = m;
    return out;
}

glm::vec2 mirror_uv(const MirrorWindow& window, const glm::vec3& eye, const glm::vec3& point) {
    const auto ray = point - eye;
    const auto at = eye + ray * (glm::dot(window.centre - eye, window.normal) / glm::dot(ray, window.normal)) - window.centre;
    const glm::vec2 here{glm::dot(at, window.right), glm::dot(at, window.up)};
    const auto share = (here - window.low) / (window.high - window.low);
    return {share.x, 1.0f - share.y};
}

glm::vec3 aimed_mirror(const glm::vec3& centre, const glm::vec3& normal, const glm::vec3& seat, const glm::vec3& back) {
    const auto to_seat = seat - centre;
    const float away = glm::length(to_seat);
    if (!(away > 0.05f)) return normal;
    const auto between = to_seat / away + back;
    const float size = glm::length(between);
    if (!(size > 0.05f)) return normal;
    const auto wanted = between / size;
    const float angle = std::acos(glm::clamp(glm::dot(wanted, normal), -1.0f, 1.0f));
    constexpr float most = glm::radians(35.0f);
    if (angle <= most) return wanted;
    if (angle > glm::radians(120.0f)) return normal; // it does not look their way at all
    // As far as it turns.
    const float s = std::sin(angle);
    return glm::normalize(normal * (std::sin(angle - most) / s) + wanted * (std::sin(most) / s));
}

bool behind_body(const glm::vec3& eye, const glm::vec3& glass, const glm::vec3& low, const glm::vec3& high) noexcept {
    if (!(eye.x * glass.x < 0.0f)) return false;
    // Where the eye looks through the car's middle.
    const auto at = glm::mix(eye, glass, eye.x / (eye.x - glass.x));
    return at.y > 1.5f && at.y < (std::min)(high.y, 3.0f) && at.z > low.z + 0.5f && at.z < high.z - 0.5f && std::fabs(at.z - glass.z) > 2.5f;
}

std::vector<MirrorChoice> choose_mirrors(const std::span<const MirrorGlass> glasses, const glm::vec3& eye, const glm::mat4& view_projection,
                                         const float pixels_at_metre, const SideMirrorLimits& limits) {
    std::vector<MirrorChoice> out;
    if (limits.in_a_frame == 0) return out;
    for (std::size_t k = 0; k < glasses.size(); ++k) {
        const auto& glass = glasses[k];
        const auto off = eye - glass.centre;
        const float distance = glm::length(off);
        if (!(distance < limits.distance) || !(distance > 0.05f)) continue;
        const float facing = glm::dot(off, glass.normal) / distance;
        if (facing < least_facing || glm::dot(off, glass.plane) / distance < least_facing) continue;
        const float side = std::sqrt(glass.area);
        const float pixels = side * std::sqrt(facing) * pixels_at_metre / distance;
        if (pixels < limits.least_pixels) continue;
        // In view, by a sphere round it.
        const auto clip = view_projection * glm::vec4{glass.centre, 1.0f};
        const auto row = [&](const int r) { return glm::length(glm::vec3{view_projection[0][r], view_projection[1][r], view_projection[2][r]}); };
        const float radius = side;
        if (clip.w < -radius || std::fabs(clip.x) > clip.w + radius * (row(0) + 1.0f) || std::fabs(clip.y) > clip.w + radius * (row(1) + 1.0f)) continue;
        // Into its own material towards the limits.
        const float far_share = glm::clamp((limits.distance - distance) / (0.2f * limits.distance), 0.0f, 1.0f);
        const float small_share = glm::clamp((pixels / limits.least_pixels - 1.0f) / 0.3f, 0.0f, 1.0f);
        out.push_back({.glass = k, .pixels = pixels, .share = far_share * small_share});
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.pixels > b.pixels; });
    if (out.size() > side_mirror_images) out.resize(side_mirror_images);
    return out;
}

std::vector<MirrorTurns::Turn> MirrorTurns::next(const std::span<const MirrorChoice> chosen, const std::span<const MirrorGlass> glasses,
                                                 const std::size_t in_a_frame) {
    ++frame_;
    std::vector<Turn> out;
    // Those that have an image keep it.
    std::vector<std::size_t> without;
    struct Waiting {
        std::size_t choice, image;
        std::uint64_t drawn;
    };
    std::vector<Waiting> waiting;
    for (std::size_t k = 0; k < chosen.size() && k < side_mirror_images; ++k) {
        const auto id = glasses[chosen[k].glass].id;
        const auto image = image_of(id);
        if (!image) {
            without.push_back(k);
            continue;
        }
        images_[*image].wanted = frame_;
        waiting.push_back({k, *image, images_[*image].drawn});
    }
    std::stable_sort(waiting.begin(), waiting.end(), [](const auto& a, const auto& b) { return a.drawn < b.drawn; });
    for (const auto k : without) {
        if (out.size() >= in_a_frame) break;
        // The image unwanted the longest.
        std::size_t best = side_mirror_images;
        for (std::size_t i = 0; i < side_mirror_images; ++i)
            if (images_[i].wanted != frame_ && (best == side_mirror_images || !images_[i].used || (images_[best].used && images_[i].wanted < images_[best].wanted))) best = i;
        if (best == side_mirror_images) break;
        images_[best] = {.id = glasses[chosen[k].glass].id, .drawn = frame_, .wanted = frame_, .used = true};
        out.push_back({k, best});
    }
    for (const auto& one : waiting) {
        if (out.size() >= in_a_frame) break;
        images_[one.image].drawn = frame_;
        out.push_back({one.choice, one.image});
    }
    return out;
}

std::optional<std::size_t> MirrorTurns::image_of(const std::uint64_t id) const noexcept {
    for (std::size_t i = 0; i < side_mirror_images; ++i)
        if (images_[i].used && images_[i].id == id) return i;
    return std::nullopt;
}

void MirrorTurns::clear() noexcept {
    for (auto& image : images_) image = {};
}

std::uint32_t mirror_image_side(const float pixels, const SideMirrorLimits& limits) noexcept {
    constexpr std::uint32_t steps[] = {64, 96, 128, 192, 256, 384, 512, 768, 1024};
    const float wanted = pixels * limits.pixels;
    for (const auto side : steps)
        if (static_cast<float>(side) >= wanted || side >= limits.most_side) return (std::min)(side, limits.most_side);
    return limits.most_side;
}

} // namespace openrts::renderer
