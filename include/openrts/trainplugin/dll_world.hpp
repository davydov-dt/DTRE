// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What a train's DLLs are told of the route each step (docs/car-architecture.md,
// step 5 part 2): the signals ahead, the speed limits, the track items
// (RTSGetTrackItems), ALSN's arrays, openRTS's КЛУБ's electronic map and the
// coordinate, worked out from the simulation's objects into a LegacyWorld.
// The viewer and the server alike: no window, no sounds (the caller adds the
// time, the keyboard, the tape and the SMS trigger pairs).

#include <cstdint>
#include <vector>

#include <openrts/formats/route_database.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/milepost.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/trainplugin/legacy_consist.hpp>

namespace openrts::trainplugin {

// The route's, shared by its trains (any of them null: not there, not ready).
struct DllRoute {
    const simulation::SignalSystem* signals = nullptr;
    const simulation::SpeedLimits* limits = nullptr;
    // The route database's signal units on the TDB signal items as RTS hangs
    // them (RTSSignalData for ALSN): the database, and the unit by TDB item
    // (-1 none).
    const formats::RouteDatabase* route_database = nullptr;
    const std::vector<std::int32_t>* item_unit = nullptr;
    // openRTS's КЛУБ's electronic map; null: none, or the ЭК off.
    const simulation::ElectronicMap* electronic_map = nullptr;
};

// The train the DLLs drive.
struct DllTrainPlace {
    const simulation::Train* train = nullptr;
    // The limit in force and ahead (SpeedLimits::evaluate, with a scenario's
    // own SetSpeedLimit), its speed category for the ЭК's way.
    simulation::SpeedLimit limit;
    simulation::TrainCategory category = simulation::TrainCategory::other;
    // Driven from its rear cab (the train runs the other way, RTS train +4
    // bit 0x40): ALSN's signal and the ЭК's map from the rear end.
    bool from_rear = false;
    // The codes in the rails under its ends, where openRTS's signalling
    // codes them (signalling/coding.hpp).
    simulation::RailCodes rails;
    // The farthest RTSGetTrackItems asked for in the last step (5000 m at least).
    float items_wanted = 0.0f;
};

class DllWorldFeed {
public:
    // Sets `world`'s route_speed_limit, track items (and tdb, items_range),
    // milepost, route / signal / event limits, next limit, signals_ahead,
    // ALSN's arrays, route_database and electronic_map for `place`.
    void feed(LegacyWorld& world, const DllRoute& route, const DllTrainPlace& place);
    // How far the item list's walks went (0 ahead, 1 behind), m.
    [[nodiscard]] double items_searched(const int way) const noexcept { return items_searched_[way == 0 ? 0 : 1]; }
    [[nodiscard]] const simulation::MilepostState& milepost() const noexcept { return milepost_; }

private:
    double items_searched_[2]{};
    // The train's coordinate (Engine::CurrentMilepost): worked out once, then
    // while it moves; anew for another train.
    simulation::MilepostState milepost_;
    const simulation::Train* milepost_train_ = nullptr;
};

} // namespace openrts::trainplugin
