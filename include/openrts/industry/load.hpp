// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The industries of an installed route, from its files.

#include <memory>
#include <vector>

#include <openrts/assets/route_pickups.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/industry/industries.hpp>

namespace openrts::formats {
struct RouteDatabase;
}

namespace openrts::industry {

// The route's pickups with the tracks they reach, by the game's own reach
// (viewer/src/cargo_view.cpp).
[[nodiscard]] std::vector<PlacedPickup> placed_pickups(const std::vector<assets::RoutePickup>& pickups, const simulation::TrackNetwork& network);
// The track's sidings and platforms.
[[nodiscard]] std::vector<LabelledTrack> labelled_tracks(const simulation::TrackNetwork& network, const formats::RouteDatabase& database);

// All of it: a second or a few on a large route, mostly its world files
// (`pickups`, when a walk over them found them already).
[[nodiscard]] Industries load_industries(const core::Vfs& vfs, const core::VirtualPath& route, const simulation::TrackNetwork& network,
                                         const formats::RouteDatabase& database, const formats::CargoKinds& kinds,
                                         const std::vector<formats::CargoObject>& objects);
[[nodiscard]] Industries load_industries(const std::vector<assets::RoutePickup>& pickups, const simulation::TrackNetwork& network,
                                         const formats::RouteDatabase& database, const formats::CargoKinds& kinds,
                                         const std::vector<formats::CargoObject>& objects);

// The industries with the cargo files they are read by: whole in itself,
// made once a route.
struct RouteIndustries {
    formats::CargoKinds kinds;
    formats::CargoDescriptions descriptions; // the cars' (RTSCargo.dat's WagonType)
    std::vector<formats::CargoObject> objects;
    Industries industries;
};
[[nodiscard]] std::shared_ptr<const RouteIndustries> load_route_industries(const core::Vfs& vfs, const core::VirtualPath& route,
                                                                           const simulation::TrackNetwork& network,
                                                                           const formats::RouteDatabase& database,
                                                                           const std::vector<assets::RoutePickup>& pickups);

} // namespace openrts::industry
