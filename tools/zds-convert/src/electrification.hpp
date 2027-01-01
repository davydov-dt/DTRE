// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The electrification of a converted route, as RTS's route extensions
// editor keeps it (<RouteID>.electrotype and <RouteID>.electrodb,
// docs/electrification.md), from ZDS's current of each element of the main
// tracks (route1/2.trk: 0, 3 kV DC or 25 kV AC):
// - a dead run between live elements up to 2 km long is a neutral section:
//   its wire stays, unfed (electrosection 0); a longer one, or one at a
//   track's end, has no wire;
// - a live stretch of one kind of current on track 1 between such runs is
//   cut into electrosections of at most 60 km (AC) or 20 km (DC), each fed
//   by a substation of its own in its middle (at the station nearest to it
//   when one is within a quarter of the section), 27.5 kV 50 Hz or 3.3 kV
//   with RTS's routes' voltage drop;
// - track 2 takes the section of track 1's nearest live element of its
//   kind (a section of its own where track 1 has none of that kind).

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::zds {

// A vector node of the track database: the elements of one main track on
// it, in order, each with where it starts on the node and its length.
struct NodeElements {
    std::uint32_t node{}; // TrackNode number
    std::size_t track{};  // 0: track 1, 1: track 2
    struct Element {
        std::size_t index{}; // 0-based, in the track's numbering
        double offset{}, length{};
    };
    std::vector<Element> elements;
    double length{};
};

struct ElectrificationInput {
    std::array<std::vector<std::int32_t>, 2> voltage; // ZDS's, an element each (the sign is the poles' side)
    std::array<std::vector<double>, 2> along;         // each element's start along its line, m, and the last one's end
    std::array<std::vector<glm::dvec3>, 2> at;        // each element's start, MSTS axes from the origin tile's centre
    std::array<std::vector<std::int64_t>, 2> ordinate; // ZDS's picket of each element, m (substations' names)
    struct Station {
        std::string name;
        std::array<std::int32_t, 2> element{}; // on track 1 and track 2
    };
    std::vector<Station> stations;
    std::vector<NodeElements> nodes;
    std::int32_t origin_tile_x{}, origin_tile_z{};
};

struct Electrification {
    std::string types;    // <RouteID>.electrotype's text (UTF-8, CR LF)
    std::string database; // <RouteID>.electrodb's
    std::size_t substations{}, sections{}, nodes{};
    bool ac = false, dc = false;
    [[nodiscard]] bool empty() const noexcept { return database.empty(); }
};

// Nothing (empty) when no element has current.
[[nodiscard]] Electrification make_electrification(const ElectrificationInput& input);

} // namespace openrts::zds
