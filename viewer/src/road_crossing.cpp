// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "road_crossing.hpp"

#include <algorithm>

namespace openrts::viewer {

RoadCrossingHold road_crossing_hold(const RoadCrossingCar& car, RoadCrossingChoice& choice, const RoadCrossingAhead& crossing,
                                    const bool rts) {
    if (crossing.state == 0) {
        if (choice.passes == crossing.item) choice.passes = 0;
        if (choice.stops == crossing.item) choice.stops = 0;
        return {};
    }
    if (rts) {
        const float gap = static_cast<float>(crossing.at - car.along) - 10.0f;
        if (gap <= -2.0f) return {};
        return {.hold = true, .gap = gap};
    }

    if (choice.passes == crossing.item) return {};
    const float half = (std::max)(crossing.half_width, 5.0f);
    const double entry = crossing.at - half;
    const double exit = crossing.at + half;
    // A car already on the crossing clears it: never stop on the rails
    // because the barriers came down around it. The car occupies
    // [along - length, along].
    const double rear = car.along - car.length;
    if (rear < exit && car.along > entry) return {};
    // Fully past the crossing: nothing to stop for.
    if (rear >= exit) return {};
    // The stop line is 10 m before the crossing edge. A car that has already
    // passed it stops before the rails, not on them.
    const double stop = entry - 10.0;
    const bool past_stop = car.along > stop;
    const double hold = past_stop ? entry - 1.0 : stop;
    const float gap = static_cast<float>(hold - car.along);
    if (choice.stops != crossing.item) {
        const float stopping = car.speed * car.speed / (2.0f * (std::max)(car.deceleration, 0.1f));
        if (stopping > (std::max)(gap, 0.0f)) {
            // Cannot stop where it should: it passes, as a driver already on
            // the way would, and does not change its mind.
            choice.passes = crossing.item;
            return {};
        }
        choice.stops = crossing.item;
    }
    if (past_stop || gap <= 0.0f) return {.hold = true, .now = true};
    return {.hold = true, .gap = gap};
}

void weigh_crossing_hold(RoadCarObstacle& obstacle, const RoadCrossingHold& hold, const float speed, const bool rts) {
    if (!hold.hold) return;
    if (hold.now) {
        obstacle.target = 0.0f;
        obstacle.free = 0.0f;
        obstacle.strongest = 1.0e9f;
        obstacle.now = true;
        return;
    }
    if (rts && hold.gap >= obstacle.free) return;
    const float braking = rts ? speed / (hold.gap + 2.01f) : speed / (std::max)(hold.gap, 0.5f);
    // A car standing at its line stays there: its braking is 0, which must
    // not lose to "nothing ahead" and let it start every other frame (it
    // crept 2 m past the line in a few minutes and drove on).
    if (braking > obstacle.strongest || speed <= 0.0f) {
        obstacle.target = 0.0f;
        obstacle.free = hold.gap;
        obstacle.strongest = braking;
    }
}

float road_car_speed(const float speed, const RoadCarObstacle& obstacle, const float acceleration, const float deceleration,
                     const float elapsed) {
    const float target = obstacle.target;
    float next = speed;
    if (target > speed) {
        next = (std::min)(target, speed + acceleration * elapsed);
    } else if (target < speed) {
        if (obstacle.now) {
            // Past the stop line: brake with the car's own deceleration to
            // stand before the rails.
            next = (std::max)(target, speed - deceleration * elapsed);
        } else if (obstacle.free > 0.0f) {
            const float time = (speed - target) / deceleration;
            const float stopping = speed * time - deceleration * time * time * 0.5f;
            if (stopping >= obstacle.free) next = (std::max)(target, speed - deceleration * elapsed);
        } else {
            // There already (RTS: up to 2 m past the line, or into the car
            // ahead): its speed at once.
            next = target;
        }
    }
    // Standing still at a stop line, not creeping up to it.
    if (target <= 0.0f && next < 0.3f) next = 0.0f;
    return next;
}

} // namespace openrts::viewer
