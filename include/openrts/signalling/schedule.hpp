// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A train's schedule at the stations of a line: the rows of the «Расписание»
// block of its card on a console (dispatch/src/train_card.cpp). A row a
// station the train was at or is planned at: what it did there, from the
// train graph's events (session.hpp, GraphEvent), against its normative
// graph (PlannedStop) where the line has one, with the graph's marks that
// stand at that station.
//
// The columns are the dispatchers' among the testers (2026-12-19): the
// station, the track, the arrival and how far it is off the plan, the
// departure or the passing without a stop and how far that is off, the
// plan's arrival and departure, the notes.

#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/session.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace openrts::signalling {

// A train's planned times at a station, seconds after the session's start;
// -1: none. A passing without a stop has its departure alone.
struct PlannedStop {
    StationId station = StationId::none;
    std::int32_t arrival_s = -1;
    std::int32_t departure_s = -1;
    friend bool operator==(const PlannedStop&, const PlannedStop&) = default;
};

struct ScheduleRow {
    StationId station = StationId::none;
    std::string track;             // the station track's number, where known
    std::int64_t arrival_s = -1;   // seconds after the session's start; -1: none (yet)
    std::int64_t departure_s = -1; // the departure after a stop, or the passing
    bool passed = false;           // departure_s is a passing without a stop
    std::int32_t plan_arrival_s = -1;
    std::int32_t plan_departure_s = -1;
    // Whole minutes off the plan, by the clock's minutes as a console shows them: above zero late,
    // below zero early. None: no plan, or the train has not done it yet. An arrival where the plan
    // has a passing alone is held against the passing's time.
    std::optional<int> arrival_late_min;
    std::optional<int> departure_late_min;
    std::vector<std::size_t> marks; // of the marks given: those of this train that stand at this station
};

// `own`: the train's events of one stay on the line, in their order. `train`: the marks' train.
// `start_s`: the clock at tick 0 (the minutes of a deviation are the clock's). The rows go in the
// order the train came to the stations; the plan's stations it has not come to yet follow, in the
// plan's order.
[[nodiscard]] std::vector<ScheduleRow> schedule_rows(const Infrastructure& in, std::span<const GraphEvent* const> own, std::span<const GraphMark> marks,
                                                     TrainId train, std::span<const PlannedStop> plan, std::int64_t start_s);
// The same from every event of a session: the train's own are found, those since it last came onto the line.
[[nodiscard]] std::vector<ScheduleRow> schedule_rows(const Infrastructure& in, std::span<const GraphEvent> events, std::span<const GraphMark> marks,
                                                     TrainId train, std::span<const PlannedStop> plan, std::int64_t start_s);

} // namespace openrts::signalling
