// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Train timetables (docs/timetables.md): which trains run, of what kind and
// make, and when each is at which station: arrivals, departures, passings,
// passenger and technical stops.
//
// A library of its own, openrts_timetables: it knows no interlocking, no
// track database, no simulation and no window. A timetable names stations and
// their tracks by their words alone, so anything that has such names can use
// it: the dispatchers' trainer and its train graph (signalling/sim,
// dispatch/), and later the game's server, the passengers (docs/passengers.md)
// and the mods' API. Those are its consumers; it depends on none of them.
//
// The file is JSON5 (docs/timetables.md, "The file"):
//
//   {
//     kind: "openrts-timetable", format: 1,
//     name: "Кубань, будни", route: "Kuban_RTS",
//     stations: ["Краснодар-1", "Краснодар-2", …],     // the line's, in the odd direction's order
//     trains: [
//       {number: "6001", category: "suburban", direction: "odd",
//        length: 220, cars: 10, mass: 560, power: 4000, speed: 120,
//        calls: [
//          {station: "Краснодар-1", track: "4", departure: "08:00"},
//          {station: "Краснодар-2", arrival: "08:05", departure: "08:06"},
//          {station: "Витаминкомбинат", pass: "08:12"},
//          {station: "Титаровка", arrival: "08:14:30", departure: "08:20", stop: "technical", dwell: 120},
//        ]},
//     ],
//   }
//
// Times are the clock of the day; a train that runs over midnight goes on
// past 24:00 ("24:10").

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::timetables {

inline constexpr int format_version = 1;
inline constexpr std::string_view file_kind = "openrts-timetable";

// A train's category. The order is the dispatchers' consoles' train kinds
// (signalling/sim/line.hpp, TrainPlan::kind), so a consumer casts.
enum class Category : std::uint8_t { passenger = 0, freight = 1, suburban = 2, shunting = 3, other = 4 };
inline constexpr std::size_t category_count = 5;

[[nodiscard]] const char* category_word(Category category) noexcept; // the file's word: "passenger"…
[[nodiscard]] std::optional<Category> category_from(std::string_view word) noexcept;
// By the number, as the testers gave the numbering (2026-12-18): 301–698 a
// passenger train, 2001–2998 a freight one, 6001–6998 a suburban one; any
// other number: `other` (a file names such a train's category itself).
[[nodiscard]] Category category_of_number(std::string_view number) noexcept;
// +1: an odd number, -1: an even one, 0: no digits at its end.
[[nodiscard]] int parity_of_number(std::string_view number) noexcept;

enum class CallKind : std::uint8_t {
    pass,      // no stop: `departure_s` is when it passes
    passenger, // a stop for passengers
    technical, // a technical stop: a crossing, an overtaking, a crew's change, the brakes' test
};
[[nodiscard]] const char* call_word(CallKind kind) noexcept;

// A train at a station.
struct Call {
    std::string station;
    std::string track;             // the station's track by its number ("3", "II"); empty: none named
    std::int32_t arrival_s = -1;   // the clock, seconds; -1: none (a pass; the station it starts at)
    std::int32_t departure_s = -1; // -1: none (the station it ends at); a pass: when it passes
    CallKind kind = CallKind::pass;
    std::int32_t min_dwell_s = 0;  // the least it must stand (boarding, the operations); 0: none set
    std::string note;
    friend bool operator==(const Call&, const Call&) = default;

    [[nodiscard]] bool stops() const noexcept { return kind != CallKind::pass; }
    // When it is first there, and when it is last there.
    [[nodiscard]] std::int32_t first_s() const noexcept { return arrival_s >= 0 ? arrival_s : departure_s; }
    [[nodiscard]] std::int32_t last_s() const noexcept { return departure_s >= 0 ? departure_s : arrival_s; }
};

// What a train is made of, as far as a timetable says. 0: not said (taken by
// the category: running.hpp, dynamics_of).
struct Composition {
    std::int32_t length_m = 0;
    std::int32_t cars = 0;
    std::int32_t mass_t = 0;   // the whole train's
    std::int32_t power_kw = 0; // at the wheels, all its locomotives together
    std::int32_t vmax_kmh = 0;
    friend bool operator==(const Composition&, const Composition&) = default;
};

struct Train {
    std::string number;
    std::optional<Category> category; // none: by the number
    int direction = 0;                // +1 the odd way, -1 the even one, 0: not said (by its calls' order on the line, else by its number)
    Composition composition;
    std::vector<Call> calls; // in its order
    std::string source;      // where it came from: "" by hand, "generated", "activity: <name>"
    std::string note;
    friend bool operator==(const Train&, const Train&) = default;

    [[nodiscard]] Category kind() const noexcept { return category ? *category : category_of_number(number); }
    [[nodiscard]] const Call* call_at(std::string_view station) const noexcept;
};

struct Timetable {
    std::string name;
    std::string route;                 // what it is for, as its consumer names it (a route's folder, a line's name)
    std::vector<std::string> stations; // the line's stations in the odd direction's order; empty: not said
    std::vector<Train> trains;
    std::string note;
    friend bool operator==(const Timetable&, const Timetable&) = default;

    [[nodiscard]] const Train* find(std::string_view number) const noexcept;
    // A train's way along `stations` (+1, -1), where it says none: by the order of its first two
    // calls there, else by its number's parity (odd: +1). 0: nothing tells.
    [[nodiscard]] int direction_of(const Train& train) const noexcept;
};

// "08:15", "08:15:30", "24:10"; none: -1.
[[nodiscard]] std::string clock_text(std::int32_t seconds);
[[nodiscard]] std::optional<std::int32_t> clock_from(std::string_view text) noexcept;

struct ReadResult {
    std::optional<Timetable> timetable;
    std::string error;              // in the interface's language, with the place in the file
    std::vector<std::string> notes; // what was read but is odd
    [[nodiscard]] bool ok() const noexcept { return timetable.has_value(); }
};
[[nodiscard]] ReadResult read(std::string_view text);
// The file's text: a train a block, a call a line, to be edited by hand.
[[nodiscard]] std::string write(const Timetable& timetable);
[[nodiscard]] ReadResult load(const std::filesystem::path& file);
[[nodiscard]] bool save(const std::filesystem::path& file, const Timetable& timetable, std::string* error = nullptr);

// What is wrong with a timetable in itself, whatever line it is for.
struct Issue {
    enum class Kind : std::uint8_t {
        no_calls,         // a train with no call
        same_number,      // two trains of one number
        time_order,       // a time before the one before it
        no_time,          // a call with no time at all
        unknown_station,  // a station that is not among the line's (`stations` given)
        station_order,    // the calls do not follow the line's order one way
        short_dwell,      // it stands less than its least time
        station_unserved, // a station of the line no train calls at or passes
        no_category,      // the number tells no category and the file names none
    };
    Kind kind = Kind::no_calls;
    bool error = false; // else a remark
    std::string train;
    std::string station;
    std::string text; // in the interface's language
};
// `stations`: the line's, in order (empty: the timetable's own list, if it has one).
[[nodiscard]] std::vector<Issue> check(const Timetable& timetable, std::span<const std::string> stations = {});

} // namespace openrts::timetables
