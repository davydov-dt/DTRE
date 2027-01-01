// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <vector>

#include <openrts/formats/route_database.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::viewer {

// The switches a driver on foot throws in a network game and in a scenario:
// the hand ones by their shape (tsection's ManualJunctionShape) and those of
// a works past a station's edge, which no dispatcher's console has
// (signalling::RouteStations::works; the dispatchers among the testers,
// 2026-12-29). Those are found in the background: the route's stations are
// derived for them.
class HandSwitches {
public:
    [[nodiscard]] bool sought() const noexcept { return sought_; }
    // `network` outlives this.
    void seek(const simulation::TrackNetwork& network, std::shared_ptr<const formats::RouteDatabase> database);
    [[nodiscard]] bool by_hand(const simulation::TrackNetwork& network, std::uint32_t node);

private:
    void take_found();
    bool sought_ = false;
    std::future<std::vector<std::uint32_t>> finding_;
    std::vector<std::uint32_t> works_; // sorted
};

} // namespace openrts::viewer
