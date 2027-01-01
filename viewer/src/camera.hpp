// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <optional>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::viewer {

// How far the world's objects are drawn, m (the graphics settings' "World
// draw distance", 500 .. 4000; RTS's 1800 by default). Read each frame; the
// world tiles loaded round the eye are chosen by it when a route loads.
inline float& world_draw_distance() {
    static float metres = 1800.0f;
    return metres;
}

// The people on the platforms as the settings have them
// (GraphicsSettings::platform_people), read each frame.
inline int& platform_people_setting() {
    static int amount = -1;
    return amount;
}

struct FlyMovement {
    bool forward = false;
    bool backward = false;
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
    bool boost = false;
    float speed = 1.0f; // times the usual (the map editor's camera: its wheel)
};

// Orbit camera around `target`, switchable to a free-flying camera at `position`.
// Angles are radians; `distance` is the orbit radius and also scales the clip
// range, so it stays meaningful in fly mode.
struct ViewerCamera {
    float yaw = 0.7f;
    float pitch = 0.25f;
    float distance = 12.0f;
    glm::vec3 target{};
    glm::vec3 position{};
    bool fly = false;
    // The view's zoom: the field of view narrowed this many times (1: as
    // set), eased each frame (ease_zoom) towards the one asked for: the
    // wheel's held down, `hold_zoom` (the wheel turned meanwhile; let go, the
    // view comes back), else `zoom_target` (Ctrl and the wheel). Until
    // 2026-11-21 Ctrl and the wheel set it a step at a time, and the wheel's
    // click switched the mouse lock (now the side button and Caps Lock).
    float view_zoom = 1.0f;
    float zoom_target = 1.0f;
    std::optional<float> hold_zoom;
    // The free camera's speed, times fly_speed: the wheel in flight sets it
    // (0.1 .. 10), so a long route is crossed quickly and a cab is passed
    // slowly without leaving the fly mode.
    float fly_speed_scale = 1.0f;
    // The far plane at least this far, m (the car view's orbit is close but
    // looks along the line); 0: by the distance alone.
    float min_far = 0.0f;
    // The driver's head on its neck in the cab (TrainView, head_motion.hpp):
    // a nod (radians, + looks down) and a tilt (radians, + the head's top
    // towards the screen's right) on top of yaw and pitch, in view() only:
    // the mouse's look stays as set. Zeroed before each frame's update.
    float head_nod = 0.0f;
    float head_tilt = 0.0f;
    // The frame drawn (the window's): its aspect (width / height) and the
    // vertical field of view the projection took, radians. The wheel on a
    // screen of the cab fits the screen into the frame with them
    // (cab_screen_focus), so they are set where the projection is built.
    float aspect = 16.0f / 9.0f;
    float frame_fov = 0.85f;

    // The zoom at once, nothing held (a view put somewhere else).
    void set_zoom(float zoom);
    // The zoom a frame of `seconds` nearer to the one asked for (a tenth of
    // a second's ease, evenly in and out).
    void ease_zoom(float seconds);
    // The wheel turned with it held down: the held zoom, from the view's.
    void zoom_hold(float scroll_steps);
    [[nodiscard]] glm::vec3 orbit_eye() const;
    [[nodiscard]] glm::vec3 forward() const;
    [[nodiscard]] glm::vec3 eye() const;
    [[nodiscard]] glm::mat4 view() const;
    [[nodiscard]] float far_plane() const;
    // The vertical field of view with the zoom, from the set one (radians).
    [[nodiscard]] float vertical_fov(float set) const;

    void rotate(float pixels_x, float pixels_y);
    void zoom(float scroll_steps);
    void zoom_view(float scroll_steps);
    // The free camera's speed, a wheel step up or down (0.1 .. 10 times).
    void fly_speed_wheel(float scroll_steps);
    void toggle_fly();
    void move(const FlyMovement& movement, float seconds);
};

// The camera's yaw and pitch (radians, in the scene) that look along
// `direction` given in the cab's axes: the car's own turn is applied first, so
// a screen straight ahead of a car heading north is looked at, not away from.
// x is the yaw, y the pitch as ViewerCamera keeps it (+ looks down).
[[nodiscard]] inline glm::vec2 look_angles(const glm::mat4& car, const glm::vec3& direction) {
    const glm::vec3 turned = glm::vec3{car * glm::vec4{direction, 0.0f}};
    const float length = glm::length(turned);
    if (length < 1e-6f) return glm::vec2{};
    const glm::vec3 dir = turned / length;
    return glm::vec2{std::atan2(-dir.x, -dir.z), -std::asin(std::clamp(dir.y, -1.0f, 1.0f))};
}

} // namespace openrts::viewer
