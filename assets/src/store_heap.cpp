// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/store_heap.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::assets {
namespace {

constexpr float slope = 0.65f;       // coal, ore, grain lie at 30-35 degrees
constexpr float widest_cone = 15.0f; // m, its radius: about 9 m high

// 0..1, the same for the same number.
[[nodiscard]] float scatter(const float n) {
    const float s = std::sin(n * 12.9898f) * 43758.547f;
    return s - std::floor(s);
}

} // namespace

StoreHeap::StoreHeap(const float width, const float length)
    : width_((std::max)(width, 0.5f)), length_((std::max)(length, 0.5f)), radius_((std::min)({width_ * 0.5f, length_ * 0.5f, widest_cone})) {
    const auto cones = [&](const float side) { return 1 + static_cast<int>(std::lround((std::min)((side - 2.0f * radius_) / (1.1f * radius_), 60.0f))); };
    const int across = cones(width_), along = cones(length_);
    const auto place = [&](const int i, const int n, const float side) {
        return n == 1 ? 0.0f : (static_cast<float>(i) / static_cast<float>(n - 1) - 0.5f) * (side - 2.0f * radius_);
    };
    for (int j = 0; j < along; ++j) {
        for (int i = 0; i < across; ++i) {
            // None as large as its neighbour, none quite in line, all on the ground given.
            const auto k = static_cast<float>(j * across + i);
            const float less = across * along == 1 ? 0.0f : 0.16f * scatter(k + 1.0f);
            const float free = less * radius_;
            cones_.push_back({.x = place(i, across, width_) + free * (2.0f * scatter(k + 0.37f) - 1.0f),
                              .z = place(j, along, length_) + free * (2.0f * scatter(k + 0.71f) - 1.0f),
                              .radius = radius_ - free});
        }
    }
    constexpr int steps = 96;
    double sum = 0.0;
    for (int j = 0; j < steps; ++j) {
        for (int i = 0; i < steps; ++i) {
            const float h = height(((static_cast<float>(i) + 0.5f) / steps - 0.5f) * width_, ((static_cast<float>(j) + 0.5f) / steps - 0.5f) * length_);
            sum += (std::max)(h, 0.0f);
            top_ = (std::max)(top_, h);
        }
    }
    for (const auto& cone : cones_) top_ = (std::max)(top_, height(cone.x, cone.z));
    volume_ = sum / (steps * steps) * width_ * length_;
}

float StoreHeap::height(const float x, const float z) const noexcept {
    // Its tops a little blunt.
    const float blunt = radius_ * 0.1f;
    float body = -radius_;
    for (const auto& cone : cones_) {
        const float dx = x - cone.x, dz = z - cone.z;
        body = (std::max)(body, cone.radius - std::sqrt(dx * dx + dz * dz + blunt * blunt));
    }
    const float uneven = 0.12f * std::sin(x * 0.9f + z * 0.6f) * std::sin(z * 1.1f - x * 0.5f) + 0.05f * std::sin(x * 2.3f + z * 1.7f) * std::sin(z * 3.1f - x * 0.7f);
    return body * slope + (std::min)(radius_ * 0.1f, 1.0f) * uneven;
}

} // namespace openrts::assets
