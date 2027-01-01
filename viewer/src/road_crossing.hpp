// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// How a road car meets a level crossing on its road (RTS's 0x49396C, and
// openRTS's approach mode), apart from RoadTraffic so a test can drive a car
// up to a lit crossing (tests/road_crossing_test.cpp). See
// docs/world-objects.md, "Road traffic".

#include <cstdint>

namespace openrts::viewer {

// The car as the crossing rule reads it.
struct RoadCrossingCar {
    double along{};       // its front, m along its road
    float length{};       // m
    float speed{};        // m/s
    float deceleration{}; // m/s², the type's CarDeceleration
};

// What a car has decided about a lit crossing, by the crossing's item (the
// approach mode only). It decides once, when it first sees the crossing lit
// before it: it stops if it can stop at the line with its own deceleration,
// else it passes. Deciding later would not do: the cars brake at the last
// moment, so each would find itself too close and pass. Both are forgotten
// when that crossing opens.
struct RoadCrossingChoice {
    std::uint32_t passes{};
    std::uint32_t stops{};
};

// One crossing on the car's road.
struct RoadCrossingAhead {
    std::uint32_t item{};
    double at{};          // its road item, m along the road
    float half_width{};   // m from the item to either edge (at least 5 m is used)
    std::uint8_t state{}; // CrossingView::road_state: 0 open, 1 the lights, 2 closed
};

// Whether the car has to stand still for that crossing, and where.
struct RoadCrossingHold {
    bool hold = false;
    // The approach mode, a car already past the stop line: brake at once
    // with its deceleration, to stand before the rails.
    bool now = false;
    // m from its front to the stop line. RTS: up to 2 m past it (negative),
    // where it stops at once.
    float gap = 0.0f;
};

// `rts`: RTS's rule. Any lit crossing holds the car at a line 10 m before
// the road item; a car up to 2 m past the line stops there at once, one
// further on drives on. Otherwise the approach mode: the line is 10 m before
// the crossing's edge, and the car's choice decides.
[[nodiscard]] RoadCrossingHold road_crossing_hold(const RoadCrossingCar& car, RoadCrossingChoice& choice,
                                                  const RoadCrossingAhead& crossing, bool rts);

// The obstacle a car brakes for this frame, as 0x49396C weighs them: the one
// asking the hardest braking (speed / distance) wins. Starts as RTS's 100 m
// look-ahead at the car's own target speed.
struct RoadCarObstacle {
    float target{};          // m/s to have there
    float free = 100.0f;     // m to it; zero or less: there now
    float strongest = 0.0f;  // the hardest braking asked so far
    bool now = false;        // brake at once with the car's deceleration
};

// Weighs a crossing's hold. RTS looks only within `free`; the approach mode
// weighs a crossing the car has decided to stop for at any distance, so it
// starts braking in time (RTS's cars brake 1 m/s² by default and need 200 m
// from 20 m/s).
void weigh_crossing_hold(RoadCarObstacle& obstacle, const RoadCrossingHold& hold, float speed, bool rts);

// One step of a car's speed towards the obstacle (0x49396C): it speeds up by
// its acceleration, brakes by its deceleration once its stopping distance
// reaches the obstacle, takes the obstacle's speed at once when already
// there (RTS), brakes at once when `now`, and stands still rather than creep
// up to a stop.
[[nodiscard]] float road_car_speed(float speed, const RoadCarObstacle& obstacle, float acceleration, float deceleration,
                                   float elapsed);

} // namespace openrts::viewer
