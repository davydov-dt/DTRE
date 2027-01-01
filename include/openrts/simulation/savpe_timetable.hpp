// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/simulation/savpe.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/train_route.hpp>

// openRTS's САВПЭ, stage 4 (docs/savpe.md): a timetable made in the game
// for the train's path. The running times come from the permanent limits
// along the path (the speed posts and the switches taken off the
// straight), a multiple unit speeding up and slowing down at one rate, a
// loco-hauled passenger train by its locomotives' traction and the grades
// (2026-12-23, testers); the player ticks the stops, sets the standing (in
// steps of 30 s), the start and the train's number. openRTS keeps them in a
// file of its own per route (the route's files untouched); the number
// entered on the САВПЭ's keys takes one again.
namespace openrts::formats {
struct WagonDefinition;
}

namespace openrts::simulation {

class TrackNetwork;
struct MapSignal;

// The train a timetable's times are worked out for (2026-12-23, testers: a
// passenger train speeds up far slower than a multiple unit).
enum class SavpeTrainKind : std::uint8_t { multiple_unit, passenger };

// A loco-hauled passenger train as its running times take it: the traction
// of its engines that pull (each one's MaxForce up to MaxPower / v, as
// the keyboard controller's; no adhesion limit, testers 2026-12-23), the
// whole train's mass and running resistance (each car's Friction as the
// train's step takes it, running_resistance). Saved with the timetable, so
// it keeps what its times were worked out with.
struct SavpeHauled {
    std::string locomotive; // the first engine that pulls (its name, shown and saved)
    int cars{};             // the cars it hauls (the engines that pull not counted)
    float mass{};           // kg, the whole train's
    float force{};          // N, the engines' MaxForce summed (the maker lets it be typed over)
    float power{};          // W, their MaxPower summed
    // The train's running resistance, N, at 0, 1, 2 ... × savpe_resistance_step.
    std::vector<float> resistance;
    [[nodiscard]] bool usable() const noexcept { return mass > 0.0f && force > 0.0f && power > 0.0f; }
    // N at `speed` (m/s): between the steps; past the last along its last step.
    [[nodiscard]] float resistance_at(float speed) const noexcept;
    // N of traction at `speed` (m/s): the force up to the power's hyperbola
    // (P / v, v at least 0.5 m/s), times `share`.
    [[nodiscard]] float traction_at(float speed, float share) const noexcept;
};
inline constexpr float savpe_resistance_step = 10.0f / 3.6f; // m/s
inline constexpr std::size_t savpe_resistance_steps = 21;    // 0 .. 200 km/h
// An engine that pulls: MaxPower 10 kW and more (the brake journal's
// tape::traction_power_w: RTS content gives a coach made an engine 0.1 hp,
// a cab car 1 kW).
inline constexpr float savpe_traction_power = 10000.0f; // W
// The rotating masses (wheelsets, motors' armatures) on top of a passenger
// train's mass: γ = 0.06, its usual share (the train's step has none).
inline constexpr float savpe_rotating_mass = 0.06f;
// A passenger train (testers' runs, 2026-12-24): it speeds up at this rate
// (m/s²), no quicker than its traction allows, and slows down at one rate.
inline constexpr float savpe_passenger_acceleration_strict = 0.15f;
inline constexpr float savpe_passenger_braking_strict = 0.4f;
inline constexpr float savpe_passenger_acceleration_easy = 0.1f;
inline constexpr float savpe_passenger_braking_easy = 0.25f;
// A loco-hauled train too weak for a grade is taken to crawl at this speed
// there (m/s), not to stall: a timetable is no check of the load.
inline constexpr float savpe_crawl = 5.0f / 3.6f;
// The cars' definitions in order (the driven train's): its engines that pull,
// their traction, the whole train's mass and resistance; none without an
// engine that pulls. Whether the train is loco-hauled at all (not a multiple
// unit) the caller tells (tape::multiple_unit).
[[nodiscard]] std::optional<SavpeHauled> savpe_hauled(const std::vector<const formats::WagonDefinition*>& cars);

// One stop of the path in a timetable: every platform the path passes,
// ticked or not.
struct SavpeTimetableStop {
    std::string name;
    float km = -1.0f;
    bool station = false;
    bool stops = true; // ticked: the train stops there; else it passes at speed
    int standing = 30; // s
    double arrival = -1.0, departure = -1.0; // s of the day, -1: none (passed, the first's arrival, the last's departure)
    // The arrival set by hand (s of the day, 0..86399; -1: worked out from
    // the limits): the departure is it and the standing (2026-12-20,
    // testers: the arrival could not be changed). Saved as an `arrive` line
    // after the stop's (older openRTS skips it).
    double set_arrival = -1.0;
    // Worked out with the times (savpe_make_times, not saved): the earliest
    // arrival the limits allow; a hand-set one before it cannot be kept to.
    double earliest = -1.0;
    // Not ticked, between the first and the last ticked one: when the train
    // goes through it (its far end, s of the day), for the player alone
    // (testers 2026-12-28). Saved as a `pass` line after the stop's (older
    // openRTS skips it).
    double passing = -1.0;
    [[nodiscard]] bool too_early() const noexcept { return set_arrival >= 0.0 && arrival >= 0.0 && earliest >= 0.0 && arrival + 0.5 < earliest; }
};

struct SavpeTimetable {
    std::uint32_t number{};
    std::string path;    // the path it was made on (its .pat file)
    bool strict = true;  // strict: 10 km/h under the allowed speed, 0.6 m/s²; else easy: 20 km/h under, 0.45 m/s²
    double start{};      // s of the day: the departure from the first stop
    std::vector<SavpeTimetableStop> stops;
    // An express (testers 2026-12-22): its welcome "с остановками" and the
    // stops it makes; only with more stops passed than made between its
    // first and its last (savpe_express_allowed). Saved as an `express`
    // line (older openRTS skips it).
    bool express = false;
    // The train its times are worked out for (2026-12-23): a passenger one
    // by `hauled`'s traction (a multiple unit's rate when it has none).
    // Saved as `kind`, `hauled` and `resistance` lines (older openRTS
    // skips them).
    SavpeTrainKind kind = SavpeTrainKind::multiple_unit;
    std::optional<SavpeHauled> hauled;
    // How it is announced (testers 2026-12-27), each train its own way: the
    // route's other voice (savpe_other_voices; empty: the main one), "двери
    // закрываются" before the next stop's name. Saved as `voice` and `doors`
    // lines, only when they are not the usual (older openRTS skips them).
    std::string voice;
    bool doors_first = false;
    // Arriving, the stop's name alone, no "следующая" (testers 2026-12-28;
    // off). Saved as an `arrival` line when so (older openRTS skips it).
    bool arrival_alone = false;
    // The last stop told of ahead ("перед конечной"), 200 m before its
    // platform; not: at the platform (testers 2026-12-28; both once more
    // after the stop, SavpeDevice::terminus_before). Saved as a `terminus`
    // line when not.
    bool terminus_ahead = true;
};
// The stops between a timetable's first and its last ticked one: made
// (ticked) and passed (not).
struct SavpeStopCounts {
    std::size_t made{};
    std::size_t passed{};
};
[[nodiscard]] SavpeStopCounts savpe_stop_counts(const SavpeTimetable& timetable) noexcept;
[[nodiscard]] inline bool savpe_express_allowed(const SavpeTimetable& timetable) noexcept {
    const auto counts = savpe_stop_counts(timetable);
    return counts.passed > counts.made;
}

// How the timetable's train is driven: its speeding up (m/s²) and how far
// under the limit, or its own top speed when that is lower, it runs (m/s;
// testers 2026-12-25); a passenger train its own slowing down
// (m/s², a multiple unit's the same as up), and with its SavpeHauled
// (savpe_running_time) the share of its traction that caps `acceleration`.
struct SavpeDriving {
    float acceleration{};
    float under{};
    float traction = 1.0f;
    float braking{};
};
// A multiple unit's at most, whatever the posts and the train allow: a
// suburban train is not let faster (testers 2026-12-25).
inline constexpr float savpe_suburban_speed = 120.0f / 3.6f;
inline constexpr SavpeDriving savpe_strict{0.6f, 10.0f / 3.6f};
inline constexpr SavpeDriving savpe_easy{0.45f, 20.0f / 3.6f};
inline constexpr SavpeDriving savpe_passenger_strict{savpe_passenger_acceleration_strict, 10.0f / 3.6f, 1.0f, savpe_passenger_braking_strict};
inline constexpr SavpeDriving savpe_passenger_easy{savpe_passenger_acceleration_easy, 20.0f / 3.6f, 1.0f, savpe_passenger_braking_easy};
[[nodiscard]] constexpr SavpeDriving savpe_driving(const bool strict, const SavpeTrainKind kind = SavpeTrainKind::multiple_unit) noexcept {
    if (kind == SavpeTrainKind::passenger) return strict ? savpe_passenger_strict : savpe_passenger_easy;
    return strict ? savpe_strict : savpe_easy;
}
// More on the way to the first stop after the start (the brakes are tried on
// the move) and to the last (it arrives at a red signal), s (testers 2026-12-26).
inline constexpr double savpe_brake_test = 60.0;
inline constexpr double savpe_red_ahead = 60.0;
inline constexpr int savpe_standing_step = 30;   // s
inline constexpr int savpe_halt_standing = 30;   // s at a halt (о.п.)
inline constexpr int savpe_station_standing = 60; // s at a station
inline constexpr int savpe_standing_most = 86370; // s: under a day, the clock's own round (testers 2026-12-25: no 10 min limit)
// A standing time as the maker shows it: "0:30", "12:30", "1:05:00".
[[nodiscard]] std::string savpe_standing_text(int seconds);

// The permanent limits along the route: from `at` metres along it on, the
// speed (m/s; the speed posts' without the routes' +3 km/h); `turns` the
// switches taken off the straight (their speed at that point).
struct SavpeLimit {
    double at{};
    float speed{};
};
// A switch taken off the straight: its place, its speed, and where that
// speed holds from: the train signal before it (the one that shows the way
// off the straight), else the switch itself (`from` < 0).
struct SavpeTurn {
    double at{};
    float speed{};
    double from = -1.0;
};
// A train signal at most so far before a switch guards it, m.
inline constexpr double savpe_guard_reach = 1500.0;
// The track's height (m) at `at` metres along the route.
struct SavpeHeight {
    double at{};
    double height{};
};
struct SavpeLimits {
    std::vector<SavpeLimit> posts; // by `at`
    std::vector<SavpeTurn> turns;  // by `at`
    // The profile: the track's height at every joint of its sections (a
    // section is of one grade), by `at`; empty: flat. Only a loco-hauled
    // train's times take it.
    std::vector<SavpeHeight> heights;
};
// `signals`: the route's train signals (map_signals), for the switches'
// SavpeTurn::from; without them a switch's speed holds at the switch.
[[nodiscard]] SavpeLimits savpe_route_limits(const TrackNetwork& network, const SpeedLimits& limits, const TrainRoute& route,
                                             TrainCategory category, std::span<const MapSignal> signals = {});

// Seconds from standing at `from` to standing at `to` (metres along the
// route), the train `train_length` m long at most `max_speed` (m/s, 0: no
// own limit): a lower limit from its front on, a higher one once all of it
// has passed, as the train obeys them. With `hauled` (usable) it speeds up
// by its traction against its resistance and the grade under its length,
// a = (F(v) − W(v) − grade) / (m (1 + γ)), and slows down at
// `driving.braking`; without, at `driving.acceleration` both ways.
[[nodiscard]] double savpe_running_time(const SavpeLimits& limits, double from, double to, double train_length, float max_speed,
                                        SavpeDriving driving, const SavpeHauled* hauled = nullptr);
// The same run's seconds from its start to each place of `through` (metres
// along the route, rising, between the two), the whole run's last.
[[nodiscard]] std::vector<double> savpe_running_times(const SavpeLimits& limits, double from, double to, double train_length, float max_speed,
                                                      SavpeDriving driving, const SavpeHauled* hauled, std::span<const double> through);

// A new timetable of the path's stops: all ticked, standing 30 s at a
// halt, 60 s at a station.
[[nodiscard]] SavpeTimetable savpe_new_timetable(const std::vector<SavpeStop>& stops);
// Its times from its start: each ticked stop its arrival and departure
// (`along`: each stop's far end, metres along the route), with
// savpe_brake_test and savpe_red_ahead on the first and the last way (a
// stop's `earliest` is without them). A stop's arrival
// set by hand is kept (the day it falls in: the one nearest the earliest
// arrival), the times after it go on from there. A passenger train with
// its traction (`kind`, `hauled`) runs by it, else as a multiple unit.
// Between them the stops not ticked get their `passing`: the run's time
// there, the brakes tried before it, the red signal after it, the rest of
// the way's time to spare (its rounding, an arrival set by hand) spread
// over the run evenly.
void savpe_make_times(SavpeTimetable& timetable, const std::vector<double>& along, const SavpeLimits& limits, double train_length,
                      float max_speed);
// A worked-out arrival on the timetable's 30 s (testers 2026-12-21): down
// when less than 5 s past one, else up (14:05:03 to 14:05:00, 14:05:12 to
// 14:05:30).
[[nodiscard]] double savpe_round_arrival(double seconds) noexcept;

// A suburban train's number: four digits from 6 or 7; odd when
// `direction` > 0, even when < 0, either when 0 (the line's odd way times
// savpe_direction: the kilometres alone say nothing of it). A passenger
// train's (behind a locomotive): 1 to 998, or a suburban one.
enum class SavpeNumberCheck : std::uint8_t { fits, not_four_digits, not_suburban, odd_wanted, even_wanted, not_passenger };
[[nodiscard]] SavpeNumberCheck savpe_check_number(std::uint32_t number, int direction,
                                                  SavpeTrainKind kind = SavpeTrainKind::multiple_unit) noexcept;
// +1 the kilometres rise from the first stop to the last, -1 they fall, 0 not known.
[[nodiscard]] int savpe_direction(const std::vector<SavpeStop>& stops) noexcept;

// The route's file of timetables (UTF-8 text, a block a train).
[[nodiscard]] std::string savpe_write_timetables(const std::vector<SavpeTimetable>& timetables);
[[nodiscard]] std::vector<SavpeTimetable> savpe_read_timetables(std::string_view text);

// A saved timetable on the path's stops as they are now: per stop of the
// path the timetable's stop (its index) or -1; `missing` gets the names of
// the timetable's stops the path no longer has.
[[nodiscard]] std::vector<int> savpe_match_stops(const SavpeTimetable& timetable, const std::vector<SavpeStop>& stops,
                                                 std::vector<std::string>* missing = nullptr);
// The path's stops the timetable leaves out (unticked in the maker),
// between its first and its last ticked stop (before the start and after
// the end are not left out), in order; `matched` as savpe_match_stops gives
// it for `stops`.
// A timetable's stops matched to the path's take the path's names (one made
// before a station stopped at twice was told by its platforms' names,
// 2026-12-21). True if a name changed.
bool savpe_take_names(SavpeTimetable& timetable, const std::vector<SavpeStop>& stops);

[[nodiscard]] std::vector<SavpeStop> savpe_left_out(const SavpeTimetable& timetable, const std::vector<SavpeStop>& stops,
                                                    const std::vector<int>& matched);

// "hh:mm:ss" of a time of day; "-" for none (< 0).
[[nodiscard]] std::string savpe_clock_text(double seconds);
// "hh:mm" or "hh:mm:ss" back; -1 when it is not one.
[[nodiscard]] double savpe_parse_clock(std::string_view text);

} // namespace openrts::simulation
