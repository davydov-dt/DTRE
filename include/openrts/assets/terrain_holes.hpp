// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// An MSTS tile's holes (_f.raw's bit 0x04: hidden quads, a tunnel's mouth,
// a pit) and what covers them, for the game's log: a hole that no model
// covers shows content missing (a tunnel's portal from a route that is not
// installed) or a stray bit. The game cuts the holes as the route's data
// says either way.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/terrain.hpp>

namespace openrts::assets {

// Hidden quads touching each other (sides or corners), in metres from the
// tile's centre (x east, z north). An own tile's: its hole cells (2 m).
struct TerrainHole {
    std::int32_t tile_x = 0, tile_z = 0;
    std::size_t quads = 0;
    double west = 0.0, east = 0.0, south = 0.0, north = 0.0;
    double quad_size = 8.0; // m: a quad's side (an own tile's cell's 2 m)
    [[nodiscard]] double centre_x() const noexcept { return 0.5 * (west + east); }
    [[nodiscard]] double centre_z() const noexcept { return 0.5 * (south + north); }
    [[nodiscard]] double area() const noexcept { return static_cast<double>(quads) * quad_size * quad_size; }
};

[[nodiscard]] std::vector<TerrainHole> terrain_holes(const formats::TerrainTile& tile, std::int32_t tile_x, std::int32_t tile_z);
[[nodiscard]] std::vector<TerrainHole> terrain_holes(const TerrainTile& tile);

// What stands at a hole: the models within `reach` metres of its quads,
// those the game has that may cover it (statics and collision objects:
// portals, buildings; not the track that runs into it) and those it has
// not (the track's too: a tunnel's tube), by `found` given a world object.
struct HoleCover {
    std::vector<std::string> present;
    std::vector<std::string> missing;
    // A model the game has stands there and none is missing (a missing
    // one, a tunnel's portal say, may be what covered it).
    [[nodiscard]] bool covered() const noexcept { return !present.empty() && missing.empty(); }
};
inline constexpr double hole_cover_reach = 40.0;

// `tiles`: the world tiles round the hole's (its own and its neighbours').
[[nodiscard]] HoleCover hole_cover(const TerrainHole& hole, std::span<const formats::WorldTile* const> tiles,
                                   const std::function<bool(const formats::WorldObjectPlacement&)>& found,
                                   double reach = hole_cover_reach);

// A route's holes no model covers (the editor's "Problems" list): its own
// tiles' (Terrain/<x>_<z>.terrain.json5.orc, a built route's), MSTS's
// _f.raw ones where it has none; with what is missing near each and the
// ground's height round it (m). `cancel` set: it stops (what it has so far).
struct UncoveredHole {
    TerrainHole hole;
    HoleCover cover;
    double height = 0.0;
};
[[nodiscard]] std::vector<UncoveredHole> uncovered_holes(const std::shared_ptr<const core::Vfs>& vfs, const core::VirtualPath& route,
                                                         const std::atomic<bool>* cancel = nullptr);

} // namespace openrts::assets
