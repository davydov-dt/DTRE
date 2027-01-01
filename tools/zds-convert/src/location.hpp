// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where on the MSTS world a converted route lies: a place's latitude and
// longitude as MSTS's tile, by MSTS's map (the interrupted Goode
// homolosine projection of a sphere of 6370997 m, 2048 m tiles; the
// formulas as Open Rails's WorldLatLon reads them back). openRTS puts the sun
// by the latitude (renderer/src/rts_sky.cpp); every player of a network game
// needs the route made for the same place.

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace openrts::zds {

struct Place {
    const char* key;  // remembered, given on the command line (--place)
    const char* name; // shown (English, the interface translates it)
    double latitude, longitude; // degrees, + north and east
};

// Kyiv, Europe (Prague, its middle), Moscow.
[[nodiscard]] std::span<const Place> places();
[[nodiscard]] const Place* find_place(std::string_view key);

struct Tile {
    std::int32_t x{}, z{};
};

// The tile a place is in (nothing past the map).
[[nodiscard]] std::optional<Tile> msts_tile(double latitude, double longitude);

struct LatitudeLongitude {
    double latitude{}, longitude{};
};
// A tile's centre on the globe (nothing off the map).
[[nodiscard]] std::optional<LatitudeLongitude> msts_place(Tile tile);

} // namespace openrts::zds
