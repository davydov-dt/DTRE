// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The route's level crossings, for their sign across the tracks of the station
// diagrams (docs/native-signalling-implementation.md, "The diagram"; a tester
// 2026-12-28: a crossing in a station's throat was not on its console). Here is
// only where they are drawn: when one closes is the interlocking's
// (Infrastructure::road_crossings, crossing_watch.hpp).
//
// The track database's LevelCrItem says where a crossing meets a track and no
// more: no name, no link to the items on the other tracks. The world's LevelCr
// objects tie them together, and only their model tells a crossing from the
// gates of a depot, which the routes make of the same object.

#include <openrts/diagram/builder.hpp>
#include <openrts/diagram/layout.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace openrts::formats {
struct TrackDatabase;
struct WorldObjectPlacement;
}

namespace openrts::signalling {

struct RouteCrossing {
    struct Place {
        std::uint32_t tdb = 0; // the vector node
        double metres = 0.0;   // along it
    };
    std::vector<Place> places;        // a track of it each, by node and metres
    std::vector<std::size_t> objects; // of the world's objects given, those that make it
};

// Whether a LevelCr is a crossing by its model's file: gates over a track («vorota») and a car retarder
// («zamedl») are not.
[[nodiscard]] bool crossing_model(std::string_view file);

// Objects with rail items this near each other, metres, are one crossing: the two sides of a road, a
// barrier with a model of its own. Two items of a crossing this near along one track are one place.
inline constexpr double crossing_reach = 12.0;
inline constexpr double crossing_width = 15.0;

// The crossings by the world's LevelCr objects (the others in `objects` are passed over).
[[nodiscard]] std::vector<RouteCrossing> route_crossings(const formats::TrackDatabase& tdb, std::span<const formats::WorldObjectPlacement> objects);

// The same for the diagram's builder (Slice::roads): it draws a station's columns so that a road over several
// tracks can be one straight line.
[[nodiscard]] std::vector<diagram::Slice::Road> crossing_roads(std::span<const RouteCrossing> crossings);

// The crossings' signs on a drawn station: `built` has the places of its pieces on the track, `shown` is the
// diagram as the console draws it. The road meets a track between the same signals and switches as on the
// ground; along that stretch it keeps off the signals and the names. It is one straight line over all its
// tracks where their stretches have a column in common, joints passed over where it needs that; else, the
// joints kept to, on tracks near one another it takes one column where the stretches allow, or leans to the
// next one's (diagram::LevelCrossing::goes_on). A sign's `id` is the crossing's place in `crossings`.
[[nodiscard]] std::vector<diagram::LevelCrossing> crossing_signs(const diagram::BuildResult& built, const diagram::Layout& shown,
                                                                  std::span<const RouteCrossing> crossings);

} // namespace openrts::signalling
