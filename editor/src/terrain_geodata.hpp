// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Relief from geodata (docs/editor.md, stage 7): the Ground window's part
// of it, kept by TerrainTools (terrain_geodata.cpp). The loading and the
// readers are dem.hpp's; here the request's settings as the window has
// them, the loader, the choice in the picture and the map window's view.

#include "terrain_tools.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/editor/dem.hpp>
#include <openrts/editor/overlays.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

struct TerrainTools::GeoState {
    // The settings (source, files, offset, smoothing, cache...).
    DemRequest request;
    std::unique_ptr<DemLoader> loader = std::make_unique<DemLoader>();
    DemFetch fetch; // the tests'
    // The load under way: for which project, its area, whether the project
    // had no ground before it.
    std::string loading_for;
    std::vector<TerrainKey> loading_tiles;
    bool first_ground = false;
    // Where the project was on the globe as the load was asked for; `tied`:
    // by the map's click, to be written with the relief (`pending` then).
    formats::RouteGeo loading_geo;
    bool loading_tied = false;
    // The project's place chosen by a click on the map and not written yet
    // (TerrainTools::place_open).
    std::optional<formats::GeoAnchor> pending;
    // The result shown (its image moved into the preview).
    std::optional<DemResult> shown;
    std::string status;
    // Run just before the step's commit (the route's start and its place on
    // the globe set in it).
    std::function<void()> before_commit;
    // The view goes to the relief once it shows (far from it); `far`: the
    // view could not go there (past its reach); `reopen`: the first ground
    // applied there, the route offered to open there.
    bool move_camera = false;
    bool far = false;
    bool reopen = false;

    // The picture: the tiles a drag marks, the one under the cursor.
    std::vector<TerrainKey> marked;
    bool marking = false;
    std::optional<TerrainKey> hovered;

    // The map window: its centre and zoom (Web Mercator), the tiles shown.
    bool map_open = false;
    bool map_placed = false;
    double latitude = 50.0, longitude = 20.0, zoom = 4.0;
    std::unique_ptr<TileCache> map_tiles;
    std::vector<TileKey> wanted;
    // Chosen on the map: tiles (a click), or a box dragged (its tiles).
    std::vector<TerrainKey> chosen;
    std::optional<GeoBox> box;
    bool clip = false; // only inside the box
    std::optional<std::array<double, 2>> drag_from; // the press, latitude and longitude
    bool dragging = false;
    std::string map_note; // why the choice is refused ("" it is fine)
    // The project's ground (its tiles: outlined on the map), read once a project.
    std::vector<TerrainKey> project_tiles;
    bool on_msts = false; // some of it lies on MSTS's map
    std::string project_tiles_of;
    std::vector<std::array<formats::GeoPoint, 4>> project_corners; // each tile's corners
    std::string corners_of; // project_tiles_of they were worked out for
    formats::RouteGeo corners_geo;
    // What of the globe the map showed last.
    std::optional<GeoBox> map_seen;

    // "Change...": the project's place as typed, or picked by a click.
    bool anchor_open = false;
    int anchor_map = 0; // 0 a point of its own, 1 MSTS's map
    int anchor_tile[2]{};
    char anchor_place[160]{};
    bool anchor_pick = false;
    std::string anchor_error;

    // The fields as typed.
    char files[2048]{};
    char place[160]{};
    char cache[1024]{};
    std::string place_error;
    std::optional<std::uint64_t> cache_bytes;
};

} // namespace openrts::editor
