// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "camera.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

#include "key_layout.hpp"

namespace openrts::viewer {
namespace {

constexpr float rotate_radians_per_pixel = 0.008f;
constexpr float max_pitch = 1.45f;
constexpr float zoom_per_scroll_step = 0.12f;
constexpr float min_distance = 0.1f;
constexpr float max_distance = 100000.0f;
constexpr float fly_speed = 100.0f;
constexpr float fly_boost_speed = 500.0f;

} // namespace

glm::vec3 ViewerCamera::orbit_eye() const {
    const auto cos_pitch = std::cos(pitch);
    return {
        target.x + distance * cos_pitch * std::sin(yaw),
        target.y + distance * std::sin(pitch),
        target.z + distance * cos_pitch * std::cos(yaw),
    };
}

glm::vec3 ViewerCamera::forward() const {
    const auto cos_pitch = std::cos(pitch);
    return {-cos_pitch * std::sin(yaw), -std::sin(pitch), -cos_pitch * std::cos(yaw)};
}

glm::vec3 ViewerCamera::eye() const {
    return fly ? position : orbit_eye();
}

glm::mat4 ViewerCamera::view() const {
    const auto from = eye();
    auto to = fly ? from + forward() : target;
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    if (fly && (head_nod != 0.0f || head_tilt != 0.0f)) {
        // The head's nod on the look's pitch, its tilt about the look: the
        // up leaning towards the screen's right (move()'s right).
        const float nodded = std::clamp(pitch + head_nod, -max_pitch - 0.1f, max_pitch + 0.1f);
        const auto cos_pitch = std::cos(nodded);
        to = from + glm::vec3{-cos_pitch * std::sin(yaw), -std::sin(nodded), -cos_pitch * std::cos(yaw)};
        const glm::vec3 right{-std::cos(yaw), 0.0f, std::sin(yaw)};
        up = up * std::cos(head_tilt) + right * std::sin(head_tilt);
    }
    // MSTS content is authored for a mirrored X axis.
    const auto mirror_x = glm::scale(glm::mat4{1.0f}, glm::vec3{-1.0f, 1.0f, 1.0f});
    return mirror_x * glm::lookAtRH(from, to, up);
}

void ViewerCamera::rotate(const float pixels_x, const float pixels_y) {
    // The player's sensitivity, and narrower with the zoom: a pixel turned
    // the same angle in a view zoomed ten times, a tenth of its width, and
    // the view jumped.
    const float step = rotate_radians_per_pixel * mouse_sensitivity() / (std::max)(view_zoom, 1.0f);
    yaw += pixels_x * step;
    pitch = std::clamp(pitch + pixels_y * step, -max_pitch, max_pitch);
}

float ViewerCamera::far_plane() const {
    // The orbit's distance widens it (a far view of the whole route), but
    // not a free camera's, whose distance the wheel still turns unseen
    // (testers 2026-11-26: the draw distance "grew with the wheel", FPS
    // down): the world's draw distance's there; an orbit's at most 50 km.
    if (fly) return (std::max)(min_far, world_draw_distance() * 2.2f);
    return (std::max)((std::min)(distance * 20.0f, 50000.0f), min_far);
}

float ViewerCamera::vertical_fov(const float set) const {
    return 2.0f * std::atan(std::tan(set * 0.5f) / (std::max)(view_zoom, 1.0f));
}

void ViewerCamera::zoom_view(const float scroll_steps) {
    zoom_target = std::clamp(zoom_target * std::exp(scroll_steps * 0.15f), 1.0f, 10.0f);
}

void ViewerCamera::fly_speed_wheel(const float scroll_steps) {
    fly_speed_scale = std::clamp(fly_speed_scale * std::exp(scroll_steps * 0.2f), 0.1f, 10.0f);
}

void ViewerCamera::set_zoom(const float zoom) {
    view_zoom = zoom_target = std::clamp(zoom, 1.0f, 10.0f);
    hold_zoom.reset();
}

void ViewerCamera::ease_zoom(const float seconds) {
    const float wanted = std::clamp(hold_zoom.value_or(zoom_target), 1.0f, 10.0f);
    const float from = std::log((std::max)(view_zoom, 1.0f)), to = std::log(wanted);
    if (std::abs(to - from) < 1e-3f) {
        view_zoom = wanted;
        return;
    }
    const float k = 1.0f - std::exp(-(std::max)(seconds, 0.0f) / 0.1f);
    view_zoom = std::exp(from + (to - from) * k);
}

void ViewerCamera::zoom_hold(const float scroll_steps) {
    hold_zoom = std::clamp(hold_zoom.value_or(view_zoom) * std::exp(scroll_steps * 0.2f), 1.0f, 10.0f);
}

void ViewerCamera::zoom(const float scroll_steps) {
    distance = std::clamp(distance * std::exp(-scroll_steps * zoom_per_scroll_step), min_distance, max_distance);
}

void ViewerCamera::toggle_fly() {
    if (fly) {
        target = position + forward() * distance;
        fly = false;
    } else {
        position = orbit_eye();
        fly = true;
    }
}

void ViewerCamera::move(const FlyMovement& movement, const float seconds) {
    if (!fly) return;

    const float step = (movement.boost ? fly_boost_speed : fly_speed) * fly_speed_scale * movement.speed * seconds;
    const auto ahead = forward();
    const glm::vec3 right{ahead.z, 0.0f, -ahead.x};

    if (movement.forward) position += ahead * step;
    if (movement.backward) position -= ahead * step;
    if (movement.right) position += right * step;
    if (movement.left) position -= right * step;
    if (movement.up) position.y += step;
    if (movement.down) position.y -= step;
}

} // namespace openrts::viewer
