// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where a thing stands in its car and how it is turned: what openRTS's own
// words of a car's file say of it (ORTSFreightAnimPlace), and where the car
// editor sees and puts a lamp. The car's own space: x right, y up, z its
// front, metres.

#include <array>
#include <cmath>
#include <numbers>

namespace openrts::formats {

struct CarPlace {
    float x{}, y{}, z{}; // m
    // Degrees: about the vertical (180: backwards), then up and down (a
    // positive one dips), then about its own length; a lamp's Azimuth and
    // Elevation turn it the same way.
    float yaw{}, pitch{}, roll{};
    bool operator==(const CarPlace&) const = default;
    [[nodiscard]] bool none() const noexcept { return *this == CarPlace{}; }
};

// Its matrix, column by column (as glm keeps one).
[[nodiscard]] inline std::array<float, 16> place_matrix(const CarPlace& place) noexcept {
    constexpr float degree = std::numbers::pi_v<float> / 180.0f;
    const float cy = std::cos(place.yaw * degree), sy = std::sin(place.yaw * degree);
    const float cp = std::cos(place.pitch * degree), sp = std::sin(place.pitch * degree);
    const float cr = std::cos(place.roll * degree), sr = std::sin(place.roll * degree);
    return {cr * cy + sr * sy * sp, sr * cp, -cr * sy + sr * cy * sp, 0.0f,
            -sr * cy + cr * sy * sp, cr * cp, sr * sy + cr * cy * sp, 0.0f,
            sy * cp, -sp, cy * cp, 0.0f,
            place.x, place.y, place.z, 1.0f};
}

// The place a matrix with no scale puts things at.
[[nodiscard]] inline CarPlace place_of(const std::array<float, 16>& m) noexcept {
    constexpr float degree = std::numbers::pi_v<float> / 180.0f;
    CarPlace out{m[12], m[13], m[14], 0.0f, 0.0f, 0.0f};
    const float dip = std::fmin(std::fmax(-m[9], -1.0f), 1.0f);
    out.pitch = std::asin(dip) / degree;
    if (std::fabs(dip) < 0.99999f) {
        out.yaw = std::atan2(m[8], m[10]) / degree;
        out.roll = std::atan2(m[1], m[5]) / degree;
    } else {
        // Straight up or down: the turn about the vertical alone says it.
        out.yaw = std::atan2(-m[2], m[0]) / degree;
    }
    return out;
}

// The same turn between -180 and 180.
[[nodiscard]] inline float whole_turn(float degrees) noexcept {
    degrees = std::fmod(degrees, 360.0f);
    return degrees > 180.0f ? degrees - 360.0f : degrees <= -180.0f ? degrees + 360.0f : degrees;
}

} // namespace openrts::formats
