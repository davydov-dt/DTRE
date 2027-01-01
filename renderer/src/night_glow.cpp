// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/night_glow.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace openrts::renderer {

namespace {

// The shaders' to_linear.
[[nodiscard]] const std::array<float, 256>& linear_of() {
    static const auto table = [] {
        std::array<float, 256> t{};
        for (std::size_t i = 0; i < t.size(); ++i) t[i] = std::pow(static_cast<float>(i) / 255.0f, 2.2f);
        return t;
    }();
    return table;
}

[[nodiscard]] float luminance(const glm::vec3& c) { return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f; }

[[nodiscard]] bool has_pixels(const formats::AceRgbaImage& image) {
    return image.width > 0 && image.height > 0 && image.pixels.size() >= std::size_t{4} * image.width * image.height;
}

} // namespace

NightGlow night_glow(const formats::AceRgbaImage& day, const formats::AceRgbaImage& night) {
    NightGlow result;
    if (!has_pixels(day) || !has_pixels(night)) return result;
    // Up to 128 x 128 places of the night's picture, the day's at the same UV.
    const auto columns = (std::min)(night.width, 128u);
    const auto rows = (std::min)(night.height, 128u);
    const auto count = static_cast<std::size_t>(columns) * rows;
    const auto& linear = linear_of();
    std::vector<glm::vec3> lit(count);  // the night's colour
    std::vector<float> by_day(count);   // the day's luminance
    std::vector<float> ratios;
    ratios.reserve(count);
    std::size_t normals = 0;
    for (std::uint32_t y = 0; y < rows; ++y) {
        for (std::uint32_t x = 0; x < columns; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(columns);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(rows);
            const auto texel = [&](const formats::AceRgbaImage& image) {
                const auto px = (std::min)(static_cast<std::uint32_t>(u * static_cast<float>(image.width)), image.width - 1);
                const auto py = (std::min)(static_cast<std::uint32_t>(v * static_cast<float>(image.height)), image.height - 1);
                return image.pixels.data() + (static_cast<std::size_t>(py) * image.width + px) * 4;
            };
            const auto* n = texel(night);
            const auto* d = texel(day);
            const auto i = static_cast<std::size_t>(y) * columns + x;
            lit[i] = {linear[n[0]], linear[n[1]], linear[n[2]]};
            by_day[i] = luminance({linear[d[0]], linear[d[1]], linear[d[2]]});
            if (by_day[i] > 0.01f) ratios.push_back(luminance(lit[i]) / by_day[i]);
            const glm::vec3 way{n[0] / 127.5f - 1.0f, n[1] / 127.5f - 1.0f, n[2] / 127.5f - 1.0f};
            const float length = std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
            if (way.z > 0.5f && std::abs(length - 1.0f) < 0.15f) ++normals;
        }
    }
    // A normal map kept in NIGHT (a train post of Novokuznetsk): no picture.
    if (normals * 10 > count * 9) return result;
    // The walls: the darker quarter of the ratios (windows are the rest).
    if (!ratios.empty()) {
        const auto quarter = ratios.begin() + static_cast<std::ptrdiff_t>(ratios.size() / 4);
        std::nth_element(ratios.begin(), quarter, ratios.end());
        result.level = std::clamp(*quarter, 0.0f, 1.0f);
    }
    for (std::size_t i = 0; i < count; ++i) {
        const float n = luminance(lit[i]);
        const float over = n - by_day[i] * result.level * night_glow_margin - night_glow_floor;
        if (over <= 0.0f) continue;
        if (over >= night_glow_seen) result.shines = true;
        result.mean += lit[i] * (over / n);
    }
    result.mean = result.shines ? result.mean / static_cast<float>(count) : glm::vec3{0.0f};
    return result;
}

} // namespace openrts::renderer
