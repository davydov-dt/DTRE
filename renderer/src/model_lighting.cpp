// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/model_renderer.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

// Backend-independent part of the model renderer API.
namespace openrts::renderer {

glm::vec3 rts_sun_direction(const float azimuth_degrees, const float elevation_degrees) {
    const auto azimuth = glm::radians(azimuth_degrees);
    const auto elevation = glm::radians(elevation_degrees);
    return {
        std::sin(azimuth) * std::cos(elevation),
        -std::sin(elevation),
        -std::cos(azimuth) * std::cos(elevation),
    };
}

void LightRings::reset(const glm::vec3& camera, const float max_light_distance, const float view_distance) {
    for (auto& ring : lights) ring.clear();
    for (auto& ring : distances) ring.clear();
    all.clear();
    eye = camera;
    // Without MaxLightDistance RTS rings the lights by ViewDistance (0x408574).
    light_step = (max_light_distance > 0.0f ? max_light_distance : view_distance) / static_cast<float>(count);
    object_step = view_distance / static_cast<float>(count);
    placed_ = 0;
}

void LightRings::add(const ModelExtraLight& light, const glm::vec3& centre, const float reach) {
    all.push_back({light, centre, reach});
    const float distance = glm::distance(eye, centre);
    bool placed = false;
    for (std::size_t k = 0; k < count; ++k) {
        const float ring_centre = static_cast<float>(k + 1) * light_step;
        if (reach + light_step < std::abs(ring_centre - distance)) continue;
        auto& ring = lights[k];
        auto& ring_distances = distances[k];
        if (ring.size() < capacity) {
            ring.push_back(light);
            ring_distances.push_back(distance);
            placed = true;
            continue;
        }
        // Full: the farthest light, if it is farther than this one, gives way.
        const auto farthest = std::max_element(ring_distances.begin(), ring_distances.end());
        if (*farthest > distance) {
            const auto at = static_cast<std::size_t>(farthest - ring_distances.begin());
            ring[at] = light;
            ring_distances[at] = distance;
            placed = true;
        }
    }
    if (placed) ++placed_;
}

std::uint32_t LightRings::ring_for(const glm::vec3& centre, const float radius) const noexcept {
    if (lights[0].empty() || object_step <= 0.0f) return 0;
    const float distance = glm::distance(eye, centre) - radius;
    if (distance <= 0.0f) return 0;
    const auto ring = static_cast<std::size_t>(distance / object_step);
    return static_cast<std::uint32_t>((std::min)(ring, count - 1));
}

bool lies_on_surface(const std::span<const LabelTriangle> own, const std::span<const glm::vec3> opaque) {
    constexpr float reach = 0.03f;
    // Moller-Trumbore: the segment from `from` along `way` (its length) meets the triangle.
    const auto meets = [](const glm::vec3& from, const glm::vec3& way, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
        const glm::vec3 e1 = b - a, e2 = c - a;
        const glm::vec3 p = glm::cross(way, e2);
        const float det = glm::dot(e1, p);
        if (std::abs(det) < 1e-12f) return false;
        const float inv = 1.0f / det;
        const glm::vec3 s0 = from - a;
        const float u = glm::dot(s0, p) * inv;
        if (u < 0.0f || u > 1.0f) return false;
        const glm::vec3 q = glm::cross(s0, e1);
        const float v = glm::dot(way, q) * inv;
        if (v < 0.0f || u + v > 1.0f) return false;
        const float t_along = glm::dot(e2, q) * inv;
        return t_along >= 0.0f && t_along <= 1.0f;
    };
    // The drops could be on it: it shows through, and does not face up or
    // down (rain_on_glass: a roof light past 0.75).
    const auto takes_drops = [](const LabelTriangle& t) {
        const glm::vec3 n = glm::cross(t.b - t.a, t.c - t.a);
        const float length = glm::length(n);
        return t.shows_through && length >= 1e-10f && std::abs(n.y) <= 0.75f * length;
    };
    std::vector<const LabelTriangle*> voting;
    for (const auto& t : own)
        if (takes_drops(t)) voting.push_back(&t);
    if (voting.empty())
        for (const auto& t : own) voting.push_back(&t);
    // Up to 32 of them, spread over it.
    const std::size_t step = (std::max)(std::size_t{1}, voting.size() / 32);
    std::size_t samples = 0, hits = 0;
    for (std::size_t k = 0; k < voting.size(); k += step) {
        const auto& t = *voting[k];
        const glm::vec3 n = glm::cross(t.b - t.a, t.c - t.a);
        if (glm::length(n) < 1e-10f) continue;
        const glm::vec3 unit = glm::normalize(n);
        const glm::vec3 centre = (t.a + t.b + t.c) / 3.0f;
        ++samples;
        for (std::size_t o = 0; o + 2 < opaque.size(); o += 3) {
            if (meets(centre - unit * reach, unit * (2.0f * reach), opaque[o], opaque[o + 1], opaque[o + 2])) {
                ++hits;
                break;
            }
        }
    }
    return samples > 0 && hits * 10 >= samples * 6;
}

} // namespace openrts::renderer
