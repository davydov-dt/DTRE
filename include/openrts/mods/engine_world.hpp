// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The engine's track for stage 2's modules (docs/mods-api.md §6.5, §6.6):
// what the server (server/src/session_mods.cpp) and the game
// (viewer/src/game_mods_world.cpp) both read of simulation's TrackNetwork,
// SignalSystem and StationRoutes, in WorldData's terms. A library of its
// own (openrts_mods_engine): the mods' host itself never sees the engine.
//
// The track here is the route's TDB as simulation/ has it; the editor's new
// track model is to give the same WorldData when it runs routes.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/route_geo.hpp>
#include <openrts/mods/world_data.hpp>
#include <openrts/simulation/track_geometry.hpp>

namespace openrts::formats {
struct WagonDefinition;
} // namespace openrts::formats

namespace openrts::simulation {
class TrackNetwork;
class SignalSystem;
class StationRoutes;
} // namespace openrts::simulation

namespace openrts::mods::engine {

// A route point as Vector has it (tile x * 2048 + x, y, tile z * 2048 + z)
// and back.
[[nodiscard]] Point to_point(const simulation::TrackPoint& p);
[[nodiscard]] simulation::TrackPoint to_track_point(const Point& p);

// A place on a vector node, its position with it.
[[nodiscard]] TrackPlace place_on(const simulation::TrackNetwork& network, std::uint32_t node, double offset, bool forward);
// The track nearest to `p` within 50 m.
[[nodiscard]] std::optional<TrackPlace> locate(const simulation::TrackNetwork& network, const Point& p);

// The junctions; `locked`: the dispatcher's lock of one (none: never).
[[nodiscard]] std::vector<SwitchData> switches(const simulation::TrackNetwork& network,
                                               const std::function<bool(std::uint32_t node)>& locked = {});
// The signals, one by TDB item (its first head); names by item.
[[nodiscard]] std::vector<SignalData> signals(const simulation::SignalSystem& system, const simulation::TrackNetwork& network,
                                              const std::map<std::uint32_t, std::string>& names);
// The TDB's platforms: a platform item and the one linked to it on the
// same node, by the lower item's id.
[[nodiscard]] std::vector<PlatformData> platforms(const simulation::TrackNetwork& network);
[[nodiscard]] std::vector<std::string> stations(const simulation::StationRoutes& routes);
[[nodiscard]] std::vector<StationRouteData> station_routes(const simulation::StationRoutes& routes, std::string_view station);
// A car's mod components as its definition has them (§6.4): the stock
// rules' (level 1), then its file's ORTSComponents (level 2).
[[nodiscard]] std::vector<CarComponentSpec> car_components(const formats::WagonDefinition& definition);
// Latitude and longitude, by where the route is on the globe.
[[nodiscard]] std::optional<std::pair<double, double>> lat_lon(const Point& p, const formats::RouteGeo& route);

} // namespace openrts::mods::engine
