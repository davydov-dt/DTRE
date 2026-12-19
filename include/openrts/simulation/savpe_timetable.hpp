#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/simulation/savpe.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/train_route.hpp>

// openRTS's САВПЭ, stage 4 (docs/savpe.md): a timetable made in the game
// for the train's path. The running times come from the permanent limits
// along the path (the speed posts and the switches taken off the
// straight), the train speeding up and slowing down at one rate for every
// train; the player ticks the stops, sets the standing (in steps of 30 s),
// the start and the train's number. openRTS keeps them in a file of its
// own per route (the route's files untouched); the number entered on the
// САВПЭ's keys takes one again.
namespace openrts::simulation {

class TrackNetwork;

// One stop of the path in a timetable: every platform the path passes,
// ticked or not.
struct SavpeTimetableStop {
    std::string name;
    float km = -1.0f;
    bool station = false;
    bool stops = true; // ticked: the train stops there; else it passes at speed
    int standing = 30; // s
    double arrival = -1.0, departure = -1.0; // s of the day, -1: none (passed, the first's arrival, the last's departure)
};

struct SavpeTimetable {
    std::uint32_t number{};
    std::string path;    // the path it was made on (its .pat file)
    bool strict = true;  // strict: the limit less 10 km/h, 0.6 m/s²; else easy: less 20 km/h, 0.45 m/s²
    double start{};      // s of the day: the departure from the first stop
    std::vector<SavpeTimetableStop> stops;
};

// How the timetable's train is driven: its speed up and down (m/s²) and
// how far under the limit it runs (m/s).
struct SavpeDriving {
    float acceleration{};
    float under{};
};
inline constexpr SavpeDriving savpe_strict{0.6f, 10.0f / 3.6f};
inline constexpr SavpeDriving savpe_easy{0.45f, 20.0f / 3.6f};
[[nodiscard]] constexpr SavpeDriving savpe_driving(const bool strict) noexcept { return strict ? savpe_strict : savpe_easy; }
inline constexpr int savpe_standing_step = 30;   // s
inline constexpr int savpe_halt_standing = 30;   // s at a halt (о.п.)
inline constexpr int savpe_station_standing = 60; // s at a station
inline constexpr int savpe_standing_most = 600;   // s

// The permanent limits along the route: from `at` metres along it on, the
// speed (m/s; the speed posts' without the routes' +3 km/h); `turns` the
// switches taken off the straight (their speed at that point).
struct SavpeLimit {
    double at{};
    float speed{};
};
struct SavpeLimits {
    std::vector<SavpeLimit> posts; // by `at`
    std::vector<SavpeLimit> turns; // by `at`
};
[[nodiscard]] SavpeLimits savpe_route_limits(const TrackNetwork& network, const SpeedLimits& limits, const TrainRoute& route,
                                             TrainCategory category);

// Seconds from standing at `from` to standing at `to` (metres along the
// route), the train `train_length` m long at most `max_speed` (m/s, 0: no
// own limit): a lower limit from its front on, a higher one once all of it
// has passed, as the train obeys them.
[[nodiscard]] double savpe_running_time(const SavpeLimits& limits, double from, double to, double train_length, float max_speed,
                                        SavpeDriving driving);

// A new timetable of the path's stops: all ticked, standing 30 s at a
// halt, 60 s at a station.
[[nodiscard]] SavpeTimetable savpe_new_timetable(const std::vector<SavpeStop>& stops);
// Its times from its start: each ticked stop its arrival and departure
// (`along`: each stop's far end, metres along the route).
void savpe_make_times(SavpeTimetable& timetable, const std::vector<double>& along, const SavpeLimits& limits, double train_length,
                      float max_speed);

// A suburban train's number: four digits from 6 or 7, odd with the
// kilometres rising along its way, even with them falling (`direction`:
// savpe_direction).
enum class SavpeNumberCheck : std::uint8_t { fits, not_four_digits, not_suburban, odd_wanted, even_wanted };
[[nodiscard]] SavpeNumberCheck savpe_check_number(std::uint32_t number, int direction) noexcept;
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

// "hh:mm:ss" of a time of day; "-" for none (< 0).
[[nodiscard]] std::string savpe_clock_text(double seconds);
// "hh:mm" or "hh:mm:ss" back; -1 when it is not one.
[[nodiscard]] double savpe_parse_clock(std::string_view text);

} // namespace openrts::simulation
