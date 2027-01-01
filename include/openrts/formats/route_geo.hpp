// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where a route is on the globe (docs/editor.md, stage 7): a route place
// from a latitude and a longitude and back. Either MSTS's map of the world
// (msts_geo.hpp: every RTS and MSTS route's; undistorted only by its central
// meridian of 30 degrees east, turned and stretched away from it), or a
// point of the route's own (GeoAnchor): the oblique stereographic projection
// round it, conformal, a metre of the route a metre of the ground at the
// point, north up there. Its scale grows as d^2 / 4 R^2: 0.06 % 300 km from
// the point, 0.6 % at 1000 km, past which it gives nothing.

#include <cstdint>
#include <optional>

#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/route_world.hpp>

namespace openrts::formats {

struct Ellipsoid {
    double semi_major = 6378137.0; // metres
    double inverse_flattening = 298.257223563;
};
inline constexpr Ellipsoid wgs84{};

// The oblique stereographic projection of an ellipsoid (EPSG's method 9809,
// Guidance Note 7-2: by way of the conformal sphere), metres east and north
// of its origin.
class ObliqueStereographic {
public:
    ObliqueStereographic() = default;
    ObliqueStereographic(const GeoPoint& origin, const Ellipsoid& ellipsoid, double scale);
    struct Point {
        double east = 0.0;
        double north = 0.0;
    };
    [[nodiscard]] Point forward(const GeoPoint& at) const;
    [[nodiscard]] GeoPoint inverse(const Point& at) const; // longitude within -180..180

private:
    [[nodiscard]] double conformal(double latitude) const; // radians in, the sphere's isometric latitude
    double e_ = 0.0;          // the ellipsoid's eccentricity
    double n_ = 1.0;          // the sphere's longitudes to the ellipsoid's
    double shift_ = 0.0;      // half the logarithm of EPSG's c
    double longitude_ = 0.0;  // the origin's, degrees
    double sine_ = 0.0, cosine_ = 1.0; // of the origin's latitude on the sphere
    double twice_ = 1.0;      // 2 R k
};

// A route's place on the globe. Made of nothing (or of an anchor that is no
// good: GeoAnchor::valid): MSTS's map.
class RouteGeo {
public:
    RouteGeo() = default;
    explicit RouteGeo(const std::optional<GeoAnchor>& anchor);

    // The route's own point (nullopt: MSTS's map).
    [[nodiscard]] const std::optional<GeoAnchor>& anchor() const noexcept { return anchor_; }
    // Where a place on the globe lies on the route (y 0); nullopt off its map.
    [[nodiscard]] std::optional<RoutePosition> route_position(double latitude, double longitude) const;
    // The globe's place of a route point (metres from its tile's centre, x
    // east, z north); nullopt off the map.
    [[nodiscard]] std::optional<GeoPoint> geo_point(std::int32_t tile_x, std::int32_t tile_z, double x, double z) const;

    // The farthest from the route's own point (metres) it gives places for.
    static constexpr double farthest = 1'000'000.0;

    bool operator==(const RouteGeo& other) const noexcept { return anchor_ == other.anchor_; }

private:
    std::optional<GeoAnchor> anchor_;
    ObliqueStereographic projection_;
};

} // namespace openrts::formats
