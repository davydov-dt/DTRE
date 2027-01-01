// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The occupancy from where the trains stand on the game's track
// (docs/native-signalling-implementation.md, "Occupancy"): a train's place
// as the game has it, TDB vector nodes and metres along them, becomes the
// graph's edges under it (RouteBinding), the head's first, and the World's
// tick makes the sections' occupancy of them. Nothing is kept between the
// ticks: the occupancy is where the trains are now.

#include <openrts/signalling/route_infrastructure.hpp>
#include <openrts/signalling/world.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace openrts::signalling {

// A train on the game's track, from its rear end to its front (its first
// car's front).
struct TrainPlace {
    struct Span {
        std::uint32_t node = 0;      // a TDB vector node
        double low = 0.0, high = 0.0; // metres along it
        bool forward = true;         // the train's front is toward the node's end
    };
    TrainId train = TrainId::none;
    std::string number;
    std::uint8_t kind = 4;   // 0 passenger, 1 freight, 2 suburban, 3 shunting, 4 other
    bool standing = false;
    bool rear_first = false; // it runs (or will run) with its rear end ahead
    bool certain = true;     // false: where it is now is not known (its player went silent on the move)
    std::vector<Span> spans;
};

class OccupancyBuilder {
public:
    OccupancyBuilder(const Infrastructure& infra, const RouteBinding& binding);

    // The train's edges, its head's first; none when it stands off the graph.
    [[nodiscard]] TrainExtent extent(const TrainPlace& place) const;
    // Every train's extent into the field (its extents replaced).
    void build(std::span<const TrainPlace> places, Field& field) const;

private:
    const Infrastructure& infra_;
    const RouteBinding& binding_;
};

// A train's kind by its number, the CIS way (docs: "Train numbers"): 1–998
// passenger, 6001–6998 suburban (and 7001–7998), 1001–3998 freight; else
// `otherwise` (light engines, work trains, a number the server gave by
// itself).
[[nodiscard]] std::uint8_t train_kind_of_number(std::uint32_t number, std::uint8_t otherwise = 4) noexcept;

} // namespace openrts::signalling
