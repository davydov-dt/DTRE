// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/lamp_panes.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

namespace openrts::renderer {
namespace {

// A pane stands across the lamp's way, not along it (the glass of a side
// window beside a beam's quad).
constexpr float across = 0.5f;

struct Polygon {
    std::array<glm::vec3, 9> points{}; // a triangle cut by six planes has no more
    std::size_t count = 0;
};

// What of it lies where sign * p[axis] <= limit.
[[nodiscard]] Polygon cut(const Polygon& from, const int axis, const float sign, const float limit) noexcept {
    Polygon out;
    for (std::size_t i = 0; i < from.count; ++i) {
        const auto& a = from.points[i];
        const auto& b = from.points[(i + 1) % from.count];
        const float da = limit - sign * a[axis], db = limit - sign * b[axis];
        if (da >= 0.0f) out.points[out.count++] = a;
        if ((da < 0.0f) != (db < 0.0f)) out.points[out.count++] = a + (b - a) * (da / (da - db));
    }
    return out;
}

// Where the lamp's middle line (x = y = 0) meets it.
[[nodiscard]] std::optional<float> middle(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) noexcept {
    const float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (std::fabs(det) < 1e-9f) return std::nullopt;
    const float wb = (-a.x * (c.y - a.y) + (c.x - a.x) * a.y) / det;
    const float wc = (-(b.x - a.x) * a.y + a.x * (b.y - a.y)) / det;
    const float wa = 1.0f - wb - wc;
    if (wa < 0.0f || wb < 0.0f || wc < 0.0f) return std::nullopt;
    return wa * a.z + wb * b.z + wc * c.z;
}

} // namespace

float lamp_ahead_of_panes(const std::span<const glm::vec3> panes, const glm::mat4& lamp, const float half_size) noexcept {
    if (panes.size() < 3 || !(half_size > 0.0f)) return 0.0f;
    const glm::vec3 at{lamp[3]};
    const float around = std::sqrt(2.0f * half_size * half_size + lamp_pane_reach * lamp_pane_reach);
    const glm::mat4 to_lamp = glm::inverse(lamp);
    bool covered = false;
    float front = 0.0f;
    for (std::size_t t = 0; t + 2 < panes.size(); t += 3) {
        const auto low = (glm::min)((glm::min)(panes[t], panes[t + 1]), panes[t + 2]);
        const auto high = (glm::max)((glm::max)(panes[t], panes[t + 1]), panes[t + 2]);
        if (low.x > at.x + around || low.y > at.y + around || low.z > at.z + around || high.x < at.x - around || high.y < at.y - around ||
            high.z < at.z - around)
            continue;
        const std::array<glm::vec3, 3> p{glm::vec3{to_lamp * glm::vec4{panes[t], 1.0f}}, glm::vec3{to_lamp * glm::vec4{panes[t + 1], 1.0f}},
                                         glm::vec3{to_lamp * glm::vec4{panes[t + 2], 1.0f}}};
        const auto normal = glm::cross(p[1] - p[0], p[2] - p[0]);
        if (std::fabs(normal.z) < across * glm::length(normal)) continue;
        if (const auto z = middle(p[0], p[1], p[2]); z && *z > 0.0f && *z <= lamp_pane_reach) covered = true;
        Polygon part{.count = 3};
        std::copy(p.begin(), p.end(), part.points.begin());
        for (const int axis : {0, 1})
            for (const float sign : {1.0f, -1.0f}) part = cut(part, axis, sign, half_size);
        part = cut(cut(part, 2, 1.0f, lamp_pane_reach), 2, -1.0f, 0.0f);
        for (std::size_t i = 0; i < part.count; ++i) front = (std::max)(front, part.points[i].z);
    }
    return covered && front > 0.0f ? front + lamp_pane_gap : 0.0f;
}

} // namespace openrts::renderer
