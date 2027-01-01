// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A timetable against a line (docs/timetables.md): the line as a timetable
// sees it (its stations in order, the running times between them), the
// conflicts of the planned threads, a late train's forecast, and a
// timetable made from the running times where a route gives none.
//
// The line's model is plain data a consumer fills: the trainer from its
// interlocking's graph and the route's speeds and grades, a server from its
// own track. Nothing here knows where the numbers came from.

#include <openrts/timetables/running.hpp>
#include <openrts/timetables/timetable.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::timetables {

struct LineStation {
    std::string name;
    std::int64_t at_mm = 0;                // its axis along the line
    std::vector<std::string> tracks;       // its tracks' numbers; empty: not known
    std::vector<std::string> main_tracks;  // those of them that are main
    bool platform = false;                 // people board there
};

// The stretch between a station and the next one.
struct LineStretch {
    int tracks = 2;               // 1: one track for both ways
    std::int32_t headway_s = 360; // the least time between two trains one after the other
    // [category][0: the odd way, 1: the even one]; a run of 0: no norm.
    std::array<std::array<RunNorm, 2>, category_count> norms{};
};

struct LineModel {
    std::string name;
    std::vector<LineStation> stations; // in the odd direction's order
    std::vector<LineStretch> stretches; // one fewer

    [[nodiscard]] int index(std::string_view station) const noexcept; // -1: not of the line
    // From stations[from] to stations[to] (neighbours or not), seconds; 0: a stretch on the way has no norm.
    [[nodiscard]] std::int32_t run_s(int from, int to, Category category, bool from_stop, bool to_stop) const noexcept;
    [[nodiscard]] std::vector<std::string> station_names() const;
};

// A train's times at every station from its first call to its last, those
// it names none for found by the distance between its neighbours' times.
struct ThreadPoint {
    int station = -1;              // the line's index
    std::int32_t arrival_s = -1;   // -1 with a departure: it passes
    std::int32_t departure_s = -1;
    bool stops = false;
    bool named = false;            // the train has a call there
    std::string track;
};
[[nodiscard]] std::vector<ThreadPoint> thread_of(const Train& train, const LineModel& line);

struct Conflict {
    enum class Kind : std::uint8_t {
        station_track, // two trains on one track of a station at once
        headway,       // one after the other on a stretch closer than the headway
        overtaking,    // one passes the other between two stations
        opposing,      // two trains against each other on a stretch of one track
        too_fast,      // a thread quicker than the train can run the stretch
    };
    Kind kind = Kind::headway;
    std::string a, b;    // the trains' numbers (b empty: the train's own)
    std::string station; // where: the station, or the stretch's first one
    std::string to;      // a stretch's other station
    std::int32_t at_s = 0;
    std::int32_t seconds = 0; // by how much (the gap that is short, the time that lacks)
    std::string text;    // in the interface's language
};
[[nodiscard]] std::vector<Conflict> conflicts(const Timetable& timetable, const LineModel& line);
[[nodiscard]] const char* conflict_word(Conflict::Kind kind) noexcept;

// Whole minutes off the plan as a console shows them: above zero late.
[[nodiscard]] int late_minutes(std::int64_t actual_s, std::int64_t planned_s) noexcept;

// The rest of a train's thread when it left (or passed) its call `from` at
// `actual_s`: a late train runs each stretch in its running time, stands no
// longer than it must (min_dwell_s; without one, a minute at most of what it
// was given) and leaves no stop before its time. The calls after `from`,
// with their new times.
[[nodiscard]] std::vector<Call> forecast(const Train& train, std::size_t from, std::int32_t actual_s, const LineModel& line);

// A timetable made for a line from its running times.
struct GenerateOptions {
    std::int32_t from_s = 8 * 3600; // the first trains
    std::int32_t to_s = 12 * 3600;  // none starts after
    // A train a way every so many seconds; 0: none of that category.
    std::int32_t suburban_every_s = 3600;
    std::int32_t passenger_every_s = 7200;
    std::int32_t freight_every_s = 3600;
    std::int32_t suburban_dwell_s = 60;
    std::int32_t passenger_dwell_s = 180;
    std::int32_t technical_dwell_s = 900;
    int passenger_tracks = 6;        // a passenger train stops where people board and the station has so many tracks
    std::int64_t technical_every_mm = 120'000'000; // a freight train's technical stop about so often along the line
    std::int32_t round_s = 30;       // the times are made whole to this, upwards
    std::string route;
    std::string name;
};
[[nodiscard]] Timetable generate(const LineModel& line, const GenerateOptions& options = {});

} // namespace openrts::timetables
