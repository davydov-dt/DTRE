// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <optional>
#include <span>
#include <string>
#include <vector>

#include <openrts/simulation/timetable.hpp>

#include <openrts/simulation/dispatcher.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/train.hpp>

// Traffic trains as RTS runs them (docs/traffic.md; the analysis in
// docs/reverse/traffic.md). A traffic train is one rigid body following its
// path (Train::set_kinematic): no traction, brakes, air or couplers, so many
// of them cost little. Each step RTS's controller (0x424488) picks the
// acceleration from the speed the train may run at and the targets ahead
// (where it must stand, or be down to a lower speed). Nothing here depends
// on the viewer, so a server can run traffic the same way.
namespace openrts::simulation {

// A TrafficLimitsTable entry: curves tighter than `radius` m at `speed` m/s.
struct TrafficCurveLimit {
    float radius{};
    float speed{};
};

// RTS's table when a scenario has none (0x407588): below 6000 m 75 m/s,
// 5000 55, 3500 45, 2500 38, 2000 32, 1500 28, 1000 25, 600 17, 300 11,
// 200 7.
[[nodiscard]] const std::vector<TrafficCurveLimit>& rts_traffic_limits();
// The speed for a curve of `radius` m (RTS 0x424488: the entries in turn,
// the last one with a larger radius wins); -1: none applies.
[[nodiscard]] float traffic_curve_speed(std::span<const TrafficCurveLimit> table, double radius);

struct TrafficSettings {
    float max_speed{};         // TrainMaxSpeed, m/s; must be positive
    float acceleration{};      // TrainAcceleration MaxAcc, m/s^2; must be positive
    float deceleration{};      // MaxDec; not positive: the acceleration (RTS 0x4EF740)
    float efficiency = 1.0f;   // TrainEfficiency: the limits it keeps to are times this
    float finish_speed{};      // FinishSpeed: the speed it runs off its path's end at
    float route_limit = -1.0f; // the route's SpeedLimit (.trk): RTS's cap over all, m/s
    bool ignore_signals = false;      // TrainFlags IGNORE_SIGNALS
    bool ignore_speed_limits = false; // TrainFlags IGNORE_SPEED_LIMITS
    std::vector<TrafficCurveLimit> curve_limits = rts_traffic_limits();

    [[nodiscard]] float braking() const noexcept { return deceleration > 0.0f ? deceleration : acceleration; }
    // Empty when the train can run as traffic, else why not (RTS: message
    // 0x88, the train is not placed).
    [[nodiscard]] std::string problem() const;
};

// Something ahead the train must be down to `speed` at, `distance` m from
// its leading end.
struct TrafficTarget {
    float speed{};
    double distance{};
    bool train = false; // the end of another train ahead (RTS brakes harder for it)
};

struct TrafficOrders {
    int direction = 1;   // +1: run towards the train front, -1: backwards
    bool hold = false;   // stand (waiting, no path)
    float limit = -1.0f; // m/s it may run at here (already times the efficiency); -1: its own maximum only
    std::vector<TrafficTarget> targets;
    // Its wait at a waiting point is over: the dispatcher is to pass the
    // mark (Dispatcher::pass_mark), told by the caller in the world's own
    // phase, not from the train's (docs/net-protocol-v2.md, "State
    // ownership").
    bool pass_mark = false;
    bool gently = false; // it speeds up and slows down no quicker than a train pushed up a hump (traffic.cpp)
};

class TrafficDriver {
public:
    explicit TrafficDriver(TrafficSettings settings);
    // Once per train step, before Train::step: picks the acceleration and
    // sets it on the (kinematic) train.
    void step(double dt, Train& train, const TrafficOrders& orders);
    [[nodiscard]] TrafficSettings& settings() noexcept { return settings_; }
    [[nodiscard]] const TrafficSettings& settings() const noexcept { return settings_; }
    [[nodiscard]] float acceleration() const noexcept { return acceleration_; } // m/s^2 along its way
    [[nodiscard]] float target_speed() const noexcept { return allowed_; }      // what it may run at now
    // The seeming throttle 0.1 (idle) .. 1 that RTS works out from the
    // acceleration for the engines' sounds and diesels (0x424488).
    [[nodiscard]] float throttle() const noexcept { return throttle_; }

private:
    TrafficSettings settings_;
    float acceleration_ = 0.0f;
    float allowed_ = 0.0f;
    float throttle_ = 0.1f;
};

// How short of where it must stand a traffic train stops: the end of its
// reserved way or a signal at danger (RTS: the reservation end less 10 m),
// and a waiting, reverse or end point of its path (RTS runs up to it).
inline constexpr double traffic_stop_margin = 10.0;
inline constexpr double traffic_point_margin = 1.0;

// What a traffic train following its dispatcher path must keep to this
// step: the end of its reserved way, its waiting points (for their time,
// `wait_left` keeps the count, then the dispatcher passes the point), the
// end of its path at FinishSpeed, signals, speed posts, the curves ahead
// (TrafficLimitsTable, 3 km as RTS), and another train ahead on its way
// (`trains`: the others).
// A traffic train stopping at every platform its path passes (Track
// control's "stops at platforms", testers 2026-11-27): its head 5 m short of
// the platform's far end, standing `wait` s, then on; platforms under 30 m
// (a stopping point's sign, a halt's patch) passed. The state it keeps.
struct TrafficPlatformStops {
    const void* route = nullptr; // the route its platforms were found on
    std::uint64_t route_made = 0; // its number (TrainRoute::made)
    std::vector<PlatformPass> passes;
    std::size_t next = 0;
    float wait_left = -1.0f;
};
// Adds the next platform's stop to `orders` (or holds it there).
void platform_stop_orders(const Train& train, const Dispatcher& dispatcher, float wait, TrafficPlatformStops& state, TrafficOrders& orders);

[[nodiscard]] TrafficOrders traffic_orders(const Train& train, const Dispatcher& dispatcher, const SignalSystem* signals,
                                           const SpeedLimits& limits, TrainCategory category, const TrafficSettings& settings,
                                           float& wait_left, std::span<Train* const> trains = {});

// A way off the map (docs/server.md, "Points where trains leave"): a place
// on a vector node and the way out along it.
struct TrafficExit {
    std::uint32_t node{};
    double offset{};
    bool forward = true;
};

// A traffic train with no path: the network game's TRAFFIC train the server
// drives (docs/server.md, "Traffic"; RTS's ДСП: "Начать движение",
// "Изменить направление"). It goes while `go`, its front leading or its rear
// (`rear_first`), the way the junctions lie; `end`: where it must stand
// besides, m ahead of its leading end (the end of the route laid for it).
// `exits`: with one on its way the end of the track and the signals past it
// do not hold it, it runs off the map there.
struct TrafficLine {
    bool go = false;
    bool rear_first = false;
    std::optional<double> end;
    std::span<const TrafficExit> exits;
    bool pushes = false;       // it does not slow down for the cars it has let go down a hump
    std::optional<float> most; // m/s, by the hump signal it is pushed under (GameServer::hump_speed)
    bool gently = false;       // ... and it changes its speed as a long train there does: TrafficOrders::gently
};
// What such a train keeps to this step: it stands while not going, or held
// by chocks or a handbrake (RTS's server braked a train with them at its
// deceleration); else as traffic_orders, the way ahead instead of a path:
// the end of the track or a trailing junction set against it (10 m short),
// `end` (1 m short), a signal at danger, the signals' and speed posts'
// speeds, the curves within its look-ahead and another train's end
// (`trains`: the others). Its leading end must be the one it goes with
// (Train::set_rear_leads, step_traffic does so standing).
[[nodiscard]] TrafficOrders traffic_line_orders(const Train& train, const TrafficLine& line, const SignalSystem* signals,
                                                const SpeedLimits& limits, TrainCategory category, const TrafficSettings& settings,
                                                std::span<Train* const> trains = {});

// Settings for a train with no scenario values (Track control's AI
// trains): its engines' lowest MaxVelocity (else the route's limit, else
// 33 m/s), 0.4 m/s^2 up and 0.5 down (openRTS's values; RTS asks the
// dispatcher for none).
[[nodiscard]] TrafficSettings default_traffic_settings(const Train& train, float route_limit);

// The seeming throttle 0.1 (idle) .. 1 RTS works out for a traffic train's
// engines (0x424488) from its acceleration and speed along its way, m/s^2
// and m/s, by its settings' MaxAcc and top speed (TrafficDriver::throttle;
// a client works out the server's TRAFFIC train's the same way).
[[nodiscard]] float traffic_throttle(float acceleration, float speed, const TrafficSettings& settings);

} // namespace openrts::simulation
