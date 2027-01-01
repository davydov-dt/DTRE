// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A timetable read from a route's RTS scenarios (ROUTES/<route>/RTS_ACT/*.act;
// docs/timetables.md, "Where a route's timetable comes from"): every train of
// a scenario that has a TrainSchedule, the player's and the traffic's, with
// its stops' arrival and departure times. RTS routes hold no timetable of
// their own: the scenarios are the only place a route's author wrote times.
//
// openrts_timetables_rts: it links the formats' reader, which
// openrts_timetables itself does not.

#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/timetables/timetable.hpp>

#include <span>
#include <string>
#include <vector>

namespace openrts::timetables {

struct RtsImport {
    Timetable timetable;
    std::vector<std::string> notes; // in the interface's language
    std::size_t activities = 0;     // scenarios read
    std::size_t trains = 0;         // their trains
    std::size_t scheduled = 0;      // of them with a schedule
    std::size_t taken = 0;          // and taken into the timetable
};

// `stations`: the line's stations in the odd direction's order; a stop at a
// station that is not among them is left out with a note. A train's number
// is the first number in its service's name, else in the scenario's name.
[[nodiscard]] RtsImport import_rts_activities(const core::Vfs& vfs, const core::VirtualPath& route, std::span<const std::string> stations);

} // namespace openrts::timetables
