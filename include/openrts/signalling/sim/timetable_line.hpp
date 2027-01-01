// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The trainer's line and a timetable (docs/timetables.md, "The trainer"):
// the line as the timetables' library sees it (its stations in order, the
// running times between them counted from the line's speeds and grades with
// the library's train model), a timetable's train as the trainer's plan, and
// what the line's data lacks for all that.
//
// The timetables' library knows nothing of the interlocking; this is where
// the two meet, on the trainer's side.

#include <openrts/signalling/sim/line.hpp>
#include <openrts/timetables/analysis.hpp>
#include <openrts/timetables/timetable.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace openrts::signalling::sim {

class Simulator;

// Something a line's data lacks, or that is odd in it.
struct DataIssue {
    enum class Area : std::uint8_t { speed, grade, station, timetable };
    Area area = Area::speed;
    bool serious = false; // trains cannot run right because of it; else a remark
    std::string where;    // a station, a stretch, a train; empty: the whole line
    std::string text;     // in the interface's language
};
[[nodiscard]] const char* area_word(DataIssue::Area area) noexcept;

// What a real route gave beside its line, as the program that built the line found it
// (arm/src/route_source.cpp): a timetable read from the route's scenarios, and what the route's
// speeds and grades lack.
struct RouteExtras {
    timetables::Timetable imported;        // no train: the route's scenarios hold no timetable
    std::vector<std::string> import_notes; // in the interface's language
    std::vector<DataIssue> issues;
    std::string profile_note;              // what was read of the speeds and grades
};

// The way of a train from one station's axis to the next one's: along the stretch's track of that
// direction and, inside the stations, straight on by the switches' plus positions.
struct StretchPath {
    timetables::PathProfile path;
    std::int64_t from_mm = 0, to_mm = 0; // the two axes along it (a line's end: the path's own end)
    bool whole = false;                  // both axes were reached
};
[[nodiscard]] StretchPath stretch_path(const Line& line, StretchId stretch, int dir, std::uint8_t kind);

// The line's stations in order, the stretches between neighbours with their running times: the
// line's own norms where its file gives them (Line::running), else counted on the stretch's path
// with the category's usual train. `issues`: what is missing is added there.
[[nodiscard]] timetables::LineModel line_model(const Line& line, std::vector<DataIssue>* issues = nullptr);
// The line's stretches' norms (Line::running) from a model: what the train graph marks a running
// time over the norm by.
[[nodiscard]] std::vector<StretchNorms> running_of(const Line& line, const timetables::LineModel& model);

// A timetable's train as the trainer's plan. A train whose first call is at the line's first
// station its way and does not start there comes from the line's end in time to be there by its
// timetable; any other is put on a track of its first station five minutes before it leaves.
struct PlanResult {
    std::optional<TrainPlan> plan;
    std::string why; // no plan: why, in the interface's language
};
[[nodiscard]] PlanResult plan_of(const Line& line, const timetables::LineModel& model, const timetables::Train& train, std::int64_t start_s);
// Every train of a timetable that can run in a session that starts at `start_s`; `notes`: those left out.
[[nodiscard]] std::vector<TrainPlan> plans_of(const Line& line, const timetables::LineModel& model, const timetables::Timetable& timetable,
                                              std::int64_t start_s, std::vector<std::string>* notes = nullptr);

} // namespace openrts::signalling::sim
