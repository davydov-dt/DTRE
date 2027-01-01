// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "location.hpp"

#include <array>
#include <cmath>
#include <numbers>

namespace openrts::zds {
namespace {

constexpr double radius = 6370997.0;
constexpr double tile_size = 2048.0;
// The map's upper left corner: -180 degrees, +90 degrees.
constexpr double left = -20013965.0;
constexpr double top = 8674008.0;
constexpr std::int32_t tile_offset = 16385;
// Sinusoidal up to 40 deg 44' 11.8", Mollweide beyond it, moved by this to
// meet it.
constexpr double sinusoidal_edge = 0.710987989993;
constexpr double mollweide_shift = 0.0528035274542;
constexpr double mollweide_x = 0.900316316158;
constexpr double degrees = std::numbers::pi / 180.0;

// The lobe's central meridian, by MSTS's interruptions: north of the
// equator -100 degrees west of -40, 30 east of it; south of it -160, -60,
// 20 and 140 (west of -100, -20 and 80).
[[nodiscard]] double central_meridian(const double latitude, const double longitude) {
    if (latitude >= 0.0) return longitude <= -40.0 ? -100.0 : 30.0;
    if (longitude <= -100.0) return -160.0;
    if (longitude <= -20.0) return -60.0;
    if (longitude <= 80.0) return 20.0;
    return 140.0;
}

[[nodiscard]] double central_meridian_at(const double x, const double y) {
    if (y >= 0.0) return x <= radius * -40.0 * degrees ? -100.0 : 30.0;
    if (x <= radius * -100.0 * degrees) return -160.0;
    if (x <= radius * -20.0 * degrees) return -60.0;
    if (x <= radius * 80.0 * degrees) return 20.0;
    return 140.0;
}

constexpr std::array<Place, 3> known{{
    {"kyiv", "Kyiv", 50.4501, 30.5234},
    {"europe", "Europe (Prague)", 50.0755, 14.4378},
    {"moscow", "Moscow", 55.7558, 37.6173},
}};

} // namespace

std::span<const Place> places() { return known; }

const Place* find_place(const std::string_view key) {
    for (const auto& place : known)
        if (key == place.key) return &place;
    return nullptr;
}

std::optional<Tile> msts_tile(const double latitude, const double longitude) {
    if (!(std::abs(latitude) < 90.0) || !(std::abs(longitude) <= 180.0)) return std::nullopt;
    const double centre = central_meridian(latitude, longitude);
    const double phi = latitude * degrees, lambda = (longitude - centre) * degrees;
    double x{}, y{};
    if (std::abs(phi) < sinusoidal_edge) {
        y = radius * phi;
        x = radius * lambda * std::cos(phi);
    } else {
        // Mollweide: 2t + sin 2t = pi sin(phi), by Newton's steps.
        double t = phi;
        for (int i = 0; i < 50; ++i) {
            const double step = (2.0 * t + std::sin(2.0 * t) - std::numbers::pi * std::sin(phi)) / (2.0 + 2.0 * std::cos(2.0 * t));
            t -= step;
            if (std::abs(step) < 1e-14) break;
        }
        y = std::numbers::sqrt2 * radius * std::sin(t) - mollweide_shift * radius * (phi >= 0.0 ? 1.0 : -1.0);
        x = mollweide_x * radius * lambda * std::cos(t);
    }
    x += radius * centre * degrees;
    // A tile's centre: left + (x + 16385 - 1) * 2048, top - (16385 - z - 1) * 2048.
    return Tile{static_cast<std::int32_t>(std::lround((x - left) / tile_size)) + 1 - tile_offset,
                static_cast<std::int32_t>(std::lround((y - top) / tile_size)) + tile_offset - 1};
}

std::optional<LatitudeLongitude> msts_place(const Tile tile) {
    const double x = left + (tile.x + tile_offset - 1) * tile_size;
    const double y = top - (tile_offset - tile.z - 1) * tile_size;
    const double centre = central_meridian_at(x, y);
    const double east = x - radius * centre * degrees;
    double phi{}, lambda{};
    if (std::abs(y) < radius * sinusoidal_edge) {
        phi = y / radius;
        lambda = east / (radius * std::cos(phi));
    } else {
        const double argument = (y + mollweide_shift * radius * (y >= 0.0 ? 1.0 : -1.0)) / (std::numbers::sqrt2 * radius);
        if (std::abs(argument) > 1.0) return std::nullopt;
        const double t = std::asin(argument);
        lambda = east / (mollweide_x * radius * std::cos(t));
        const double sine = (2.0 * t + std::sin(2.0 * t)) / std::numbers::pi;
        if (std::abs(sine) > 1.0) return std::nullopt;
        phi = std::asin(sine);
    }
    const double longitude = centre + lambda / degrees;
    if (longitude < -180.0 || longitude > 180.0) return std::nullopt;
    return LatitudeLongitude{phi / degrees, longitude};
}

} // namespace openrts::zds
