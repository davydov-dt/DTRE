// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// MSTS's map of the world, any point of it (docs/editor.md 3.3 and 3.4): a
// route place (its 2048 m tile and metres in it) from a latitude and a
// longitude and back. The map is the interrupted Goode homolosine
// projection of a sphere of 6370997 m (sinusoidal up to 40 deg 44' 11.8",
// Mollweide beyond it), its lobes' central meridians as MSTS cut them,
// tile (x, z)'s centre at the map's upper left corner plus (x + 16384) *
// 2048 m east and minus (16384 - z) * 2048 m south. The heightmap import
// places an image by its corners' latitudes and longitudes with it; the
// map overlays (3.4) are to use it too.

#include <cstdint>
#include <optional>

#include <openrts/formats/route_world.hpp>

namespace openrts::formats {

struct GeoPoint {
    double latitude = 0.0;  // degrees, + north
    double longitude = 0.0; // degrees, + east
};

// Where a place on the globe lies on the routes' map (y 0); nullopt off it.
[[nodiscard]] std::optional<RoutePosition> msts_route_position(double latitude, double longitude);
// The globe's place of a route point (metres from its tile's centre, x
// east, z north); nullopt off the map.
[[nodiscard]] std::optional<GeoPoint> msts_geo_point(std::int32_t tile_x, std::int32_t tile_z, double x, double z);

} // namespace openrts::formats
