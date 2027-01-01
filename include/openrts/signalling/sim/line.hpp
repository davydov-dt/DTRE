// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The simulator's line (arm/demo/sim-line.json5): the stations as diagram
// layouts, the infrastructure built from them (plan.hpp), and the scenario a
// session starts with: the clock, the rules, who holds each station, the
// trains and when they come.

#include <openrts/core/json5.hpp>
#include <openrts/diagram/layout.hpp>
#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/profile.hpp>
#include <openrts/signalling/schedule.hpp>
#include <openrts/signalling/state.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::signalling::sim {

// The users of a simulator's session: the person at the АРМ, and the bots.
inline constexpr std::uint32_t player_user = 1;
inline constexpr std::uint32_t dnc_bot_user = 9000;
inline constexpr std::uint32_t dsp_bot_user = 9100; // + the station's index

struct TrainPlan {
    std::string number;
    std::uint8_t kind = 1; // 0 passenger, 1 freight, 2 suburban, 3 shunting, 4 other
    std::int8_t dir = +1;
    std::uint32_t at_s = 0; // it appears then, seconds after the start
    std::string where;      // a section's key: it stands there; empty: it comes from the line's end
    std::int32_t length_m = 300;
    std::int32_t speed_kmh = 80;
    struct Stop {
        std::string station;
        std::uint32_t dwell_s = 60;
        // The train's timetable there (format 3 on; none of it: a stop of `dwell_s`, as before), seconds
        // after the session's start. A stop is not left before `depart_s`; `pass`: no stop at all, only
        // the time it is due to pass (its normative graph); `end`: its run ends there, the train is
        // taken off the line once it has stood its time.
        std::int32_t arrive_s = -1;
        std::int32_t depart_s = -1;
        bool pass = false;
        bool technical = false; // a technical stop (else one for passengers): for the card only
        bool end = false;
        friend bool operator==(const Stop&, const Stop&) = default;
        [[nodiscard]] bool timed() const noexcept { return arrive_s >= 0 || depart_s >= 0 || pass || technical || end; }
    };
    std::vector<Stop> stops;
    bool held = false; // it stands until the simulator's menu lets it go
    std::int32_t cars = 0; // so many cars behind its locomotive, counted one by one (0: the train is one piece)
    bool loco = true;      // false: cars standing with no locomotive (they are put on a section: `where`)
    // What its dynamics are counted from in a scenario with `dynamics` (0: by its kind and its cars).
    std::int32_t mass_t = 0;   // the whole train's
    std::int32_t power_kw = 0; // at the wheels
    friend bool operator==(const TrainPlan&, const TrainPlan&) = default;
};

// Something the person at the trainer is asked to do. Every condition a task names must hold at one
// moment; the simulator marks the task done then, once.
struct Task {
    std::string text;      // in the person's words
    std::string cars_on;   // a section's key: cars with no locomotive stand on it ...
    std::int32_t cars = 0; // ... so many at least (0 with `cars_on`: any)
    std::string gone;      // a train's number: it is not on the line and not due to come
    std::string free;      // a section's key: it is free
    std::string train;     // a train's number: it stands ...
    std::string train_on;  // ... with all its length on this section
    std::int64_t by_s = 0; // the clock it is to be done by (0: no time)
    std::int32_t after = 0; // it counts only once the task of that number, from 1, is done (0: from the start)
    friend bool operator==(const Task&, const Task&) = default;
};
[[nodiscard]] core::json5::Value task_value(const Task& task);
[[nodiscard]] std::string task_from(const core::json5::Value& value, Task& task);

struct Scenario {
    std::int64_t start_s = 8 * 3600; // the clock at tick 0
    std::uint64_t seed = 1;
    bool professional = false; // the rules
    bool dnc_bot = false;      // a ДНЦ sits on the line (the simulator's bot)
    bool quick_release = false; // a route given up or released by hand is let go in seconds, a train at its signal or not (`release_delay: false`)
    bool no_beyond_consent = false; // «Выезд за входной» without the two consents (Settings::beyond_consent off; `beyond_consent: false`)
    // The trains run as trains do (format 3 on): each by its own strength (its kind, mass and power:
    // timetables/running.hpp), by the line's speed limits and grades where the line has them
    // (Line::profile). Off, as every scenario was before: one acceleration and one braking for all,
    // the speed a train was given.
    bool dynamics = false;
    // The speeds and grades the session runs by: the line's profile's hash (empty: none). A recording
    // made with one is played again only on the same.
    std::string profile;
    struct Hold {
        std::string station;
        Control control = Control::nobody;
        std::uint32_t user = 0;
    };
    std::vector<Hold> controls; // the rest: nobody (the automation)
    std::vector<std::string> compound; // the stations where a route may be set to a far signal at once (StationState::compound)
    std::vector<TrainPlan> trains;
    std::vector<Task> tasks;
};

struct StationView {
    std::string name;
    double km = 0.0;
    diagram::Layout layout;
    // A real route's line: where each edge of the graph lies on this diagram, from its a to its b
    // (the graph's nodes have no place on a diagram there; a route's band is drawn by these).
    // Empty on a line made from its diagrams: the nodes' own x, y are the diagram's.
    std::map<std::uint32_t, std::vector<diagram::Point>> shapes;
    // Its tracks that have a platform, by their numbers (a real route's; empty: not known).
    std::vector<std::string> platforms;
};

// The line's file and its stations' layouts as texts: what a server sends a
// console that has no such files (`main` names the line's own among them).
struct LineFiles {
    std::string main;
    std::vector<std::pair<std::string, std::string>> texts; // a file's name and its text
    [[nodiscard]] const std::string* find(std::string_view name) const;
};

// A dispatch section (диспетчерский участок): its stations in order, the
// stretches between them its own. One ДНЦ a section; a person may hold
// several. A line's file without `sections` is one section of the line's name.
struct DispatchSection {
    std::string name;
    std::vector<StationId> stations;
};

// A stretch's running time (перегонное время хода) for a kind of train: what
// the graph compares a train's own time with (session.hpp, GraphMark::Kind::
// overtime). The line's file gives them in a stretch's `running`:
//   running: {passenger: 300, freight: [420, 450], suburban: {run: 330, start: 60, stop: 30}}
// seconds from one station's axis to the next one's; a number is both ways,
// a pair the odd way (+1) and the even one; start and stop are added when the
// train starts from a stop at the first station and when it stops at the
// second. A kind left out has no norm, and nothing is compared.
struct RunNorm {
    std::array<std::uint32_t, 2> run_s{0, 0}; // the odd way, the even way; 0: none
    std::uint32_t start_s = 0;
    std::uint32_t stop_s = 0;
    friend bool operator==(const RunNorm&, const RunNorm&) = default;
};
using StretchNorms = std::array<RunNorm, 5>; // by TrainPlan::kind

// What a real route gave beside its line (timetable_line.hpp).
struct RouteExtras;

struct Line {
    std::string name;
    std::string file; // its file's name without the folder: what a recording names
    // A real route's line (a server's --signalling-route): the route's name. Its trains are the
    // players' and the server's, its time the server's game time; its infrastructure came as a
    // text of its own (the file's `infrastructure`), not built from the layouts. Empty: a line
    // drawn by hand, a trainer's.
    std::string route;
    std::vector<StationView> stations;
    std::vector<DispatchSection> sections; // at least one
    std::shared_ptr<const Infrastructure> infra;
    Scenario scenario; // the file's own
    std::shared_ptr<const LineFiles> files; // what it was read from
    // The stretches' running times, by the stretch; empty: the line gives none.
    std::vector<StretchNorms> running;
    // Its speed limits and grades by the graph's edges (profile.hpp); null: it has none (a line drawn
    // by hand). A real route's are read from its track database.
    std::shared_ptr<const LineProfile> profile;
    // A real route opened in the trainer: its scenarios' timetable and what its data lacks; null:
    // a line drawn by hand, a server's line.
    std::shared_ptr<const RouteExtras> extras;
    // A train's norm over a stretch, seconds; 0: the line gives none for its kind that way.
    [[nodiscard]] std::uint32_t run_norm(StretchId stretch, std::uint8_t kind, std::int8_t dir, bool from_stop, bool to_stop) const;
    // The section a station belongs to (its index; none: the first).
    [[nodiscard]] std::size_t section_of(StationId station) const;
};

struct LineResult {
    std::shared_ptr<const Line> line;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return line != nullptr; }
};

// The line from its file; the layouts are read from the same folder.
[[nodiscard]] LineResult load_line(const std::filesystem::path& file);
// The same from texts (a server's line as it came).
[[nodiscard]] LineResult load_line(LineFiles files);
// The line's file and the layouts it names, read; `error` when one is missing.
[[nodiscard]] LineFiles read_line_files(const std::filesystem::path& file, std::string& error);

[[nodiscard]] core::json5::Value scenario_value(const Scenario& scenario);
// Empty on success.
[[nodiscard]] std::string scenario_from(const core::json5::Value& value, Scenario& scenario);

[[nodiscard]] core::json5::Value train_plan_value(const TrainPlan& plan);
[[nodiscard]] std::string train_plan_from(const core::json5::Value& value, TrainPlan& plan);

[[nodiscard]] const char* train_kind_name(std::uint8_t kind) noexcept;

// A scenario's train's normative graph (schedule.hpp): when it is due at each station of the line
// with nothing in its way, seconds after the start. From what the line has: the moment the train
// appears (TrainPlan::at_s; from the line's end it runs to its first station as the simulator's
// trains do), the stretches' running times of its kind (Line::running, with their additions for a
// start and a stop) and the stops' times. It ends where a stretch has no running time for the
// kind; a shunting unit and a real route's train have none. A plan that carries its timetable's
// times (TrainPlan::Stop::arrive_s, depart_s) has those as its graph.
[[nodiscard]] std::vector<PlannedStop> planned_times(const Line& line, const TrainPlan& plan);

} // namespace openrts::signalling::sim
