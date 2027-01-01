// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The trainer's timetable (docs/timetables.md, "The trainer"): what a
// workplace needs of a timetable beside the consoles' own windows.
//
// - A real route as the trainer's line (route): its timetable is a file of
//   its own in the АРМ's folder, timetables/<route>.timetable.json5, in the
//   timetables' library's format, independent of the interlocking. Where
//   there is none yet it is made, from the route's scenarios where they hold
//   a timetable and from the line's running times for the rest, and written
//   there to be edited; it is read again each time the route is opened. The
//   line gets its running times (the graph's «+N мин») and the scenario that
//   runs the timetable's trains as trains.
// - A session (begin, update): the plan of each of its trains, where each is
//   expected by how it runs, and the forecast alarms: a train much behind its
//   plan, two trains that will meet where they cannot. Told to the consoles'
//   Client, which draws them on the train graph (line_desk.cpp). A trainer's
//   own line has the same from its scenario's trains and its running times.
// - Two windows: «Расписание» (the trains, how each keeps its plan, the
//   conflicts, the session's start) and «Данные маршрута» (what the route's
//   data lacks for all that).

#include <openrts/dispatch/client.hpp>
#include <openrts/signalling/sim/line.hpp>
#include <openrts/signalling/sim/simulator.hpp>
#include <openrts/signalling/sim/timetable_line.hpp>
#include <openrts/timetables/analysis.hpp>
#include <openrts/timetables/timetable.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::dispatch {

[[nodiscard]] std::string timetable_window_name(); // "…###timetable"
[[nodiscard]] std::string route_data_window_name(); // "…###routedata"

class TimetableDesk {
public:
    // A real route becomes the trainer's line: `own` gets its running times and the scenario of its
    // timetable (its controls stay). `folder`: the АРМ's folder (empty: no file is read or written).
    // `start_s`: the session's start by the clock; none: ten minutes before the first train.
    void route(signalling::sim::Line& own, const std::filesystem::path& folder, const std::string& route_name, std::optional<std::int32_t> start_s = {});
    // A session begins on the trainer's line (null: a server's line, no timetable here).
    void begin(std::shared_ptr<const signalling::sim::Line> line, const signalling::sim::Simulator* simulator);
    // Once a frame: the plans, the forecasts and the alarms told to the consoles.
    void update(Client& client, const signalling::sim::Simulator* simulator);
    // The two windows. What they ask of the host is left in `asked`.
    void draw(bool* timetable_open, bool* data_open);

    struct Asked {
        bool reread = false;                  // the route's file read again, the session anew
        std::optional<std::int32_t> start_s;  // the session anew from this time of the clock
    };
    Asked asked;

    // Is the line a real route with a timetable of its own file?
    [[nodiscard]] bool on_route() const { return !route_.empty(); }
    // A line for the journal: what the route's data lacks; empty: nothing to say.
    [[nodiscard]] std::string data_line() const;
    // ... and what the timetable is.
    [[nodiscard]] std::string timetable_line() const;

private:
    struct SessionTrain {
        timetables::Train train; // its calls by the clock
        std::uint8_t kind = 0;
        std::vector<signalling::PlannedStop> plan;
        std::int32_t length_m = 0, mass_t = 0, speed_kmh = 0;
    };
    void forecast(Client& client);

    // The route's.
    std::string route_;
    std::filesystem::path file_;
    timetables::Timetable timetable_;
    std::string source_;              // where the timetable came from, in words
    std::vector<std::string> notes_;  // of the reading, the import, the trains left out
    std::vector<timetables::Issue> checks_;
    std::vector<timetables::Conflict> plan_conflicts_;
    std::string profile_note_;

    // The session's.
    std::shared_ptr<const signalling::sim::Line> line_;
    timetables::LineModel model_;
    std::vector<signalling::sim::DataIssue> issues_;
    std::vector<SessionTrain> trains_;
    std::int64_t start_s_ = 0;
    std::size_t plans_seen_ = 0;
    std::int64_t told_s_ = -1;
    std::vector<TimetableTrain> told_;
    std::vector<TimetableAlarm> alarms_;
    bool announced_ = false;
    char start_text_[16] = "";
};

} // namespace openrts::dispatch
