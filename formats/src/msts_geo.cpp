// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/msts_geo.hpp>

#include <cmath>
#include <numbers>

namespace openrts::formats {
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

// A tile's centre on the map (metres).
[[nodiscard]] double centre_x(const std::int32_t tile_x) {
    return left + (static_cast<double>(tile_x) + tile_offset - 1) * tile_size;
}
[[nodiscard]] double centre_y(const std::int32_t tile_z) {
    return top - (tile_offset - static_cast<double>(tile_z) - 1) * tile_size;
}

} // namespace

std::optional<RoutePosition> msts_route_position(const double latitude, const double longitude) {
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
    RoutePosition place;
    place.tile_x = static_cast<std::int32_t>(std::lround((x - left) / tile_size)) + 1 - tile_offset;
    place.tile_z = static_cast<std::int32_t>(std::lround((y - top) / tile_size)) + tile_offset - 1;
    place.x = x - centre_x(place.tile_x);
    place.z = y - centre_y(place.tile_z);
    return place;
}

std::optional<GeoPoint> msts_geo_point(const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double z) {
    const double mx = centre_x(tile_x) + x;
    const double my = centre_y(tile_z) + z;
    const double centre = central_meridian_at(mx, my);
    const double east = mx - radius * centre * degrees;
    double phi{}, lambda{};
    if (std::abs(my) < radius * sinusoidal_edge) {
        phi = my / radius;
        lambda = east / (radius * std::cos(phi));
    } else {
        const double argument = (my + mollweide_shift * radius * (my >= 0.0 ? 1.0 : -1.0)) / (std::numbers::sqrt2 * radius);
        if (std::abs(argument) > 1.0) return std::nullopt;
        const double t = std::asin(argument);
        lambda = east / (mollweide_x * radius * std::cos(t));
        const double sine = (2.0 * t + std::sin(2.0 * t)) / std::numbers::pi;
        if (std::abs(sine) > 1.0) return std::nullopt;
        phi = std::asin(sine);
    }
    const double longitude = centre + lambda / degrees;
    if (longitude < -180.0 || longitude > 180.0) return std::nullopt;
    return GeoPoint{phi / degrees, longitude};
}

} // namespace openrts::formats
