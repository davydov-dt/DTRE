// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A train's schedule at the stations of a line (include/openrts/signalling/schedule.hpp).

#include <openrts/signalling/schedule.hpp>

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace openrts::signalling {

namespace {

std::int64_t floor_minute(const std::int64_t seconds) {
    return seconds >= 0 ? seconds / 60 : -((-seconds + 59) / 60);
}

// The station a mark stands at. A train held before an entry signal has the signal's name and its
// place along the line: the station whose entry signal of that name is the nearest.
StationId station_of(const Infrastructure& in, const GraphMark& mark) {
    if (mark.station != StationId::none) return mark.station;
    if (mark.kind != GraphMark::Kind::held) return StationId::none;
    StationId found = StationId::none;
    std::int64_t best = std::numeric_limits<std::int64_t>::max();
    for (const auto& signal : in.signals) {
        if (signal.kind != SignalKind::entry || signal.station == StationId::none || signal.name != mark.text) continue;
        const auto away = std::llabs(in.nodes[signal.node].at_mm - mark.at_mm);
        if (away < best) {
            best = away;
            found = signal.station;
        }
    }
    return found;
}

} // namespace

std::vector<ScheduleRow> schedule_rows(const Infrastructure& in, const std::span<const GraphEvent> events, const std::span<const GraphMark> marks,
                                       const TrainId train, const std::span<const PlannedStop> plan, const std::int64_t start_s) {
    std::vector<const GraphEvent*> own;
    for (const auto& e : events) {
        if (e.train != train) continue;
        if (e.kind != GraphEvent::Kind::left && !own.empty() && own.back()->kind == GraphEvent::Kind::left) own.clear();
        own.push_back(&e);
    }
    return schedule_rows(in, std::span<const GraphEvent* const>(own), marks, train, plan, start_s);
}

std::vector<ScheduleRow> schedule_rows(const Infrastructure& in, const std::span<const GraphEvent* const> own, const std::span<const GraphMark> marks,
                                       const TrainId train, const std::span<const PlannedStop> plan, const std::int64_t start_s) {
    using K = GraphEvent::Kind;
    struct Done {
        ScheduleRow row;
        std::size_t planned = static_cast<std::size_t>(-1);
    };
    std::vector<Done> done;
    const auto seconds = [](const Tick tick) { return static_cast<std::int64_t>(tick / ticks_per_second); };
    for (const auto* e : own) {
        if (e->station == StationId::none || e->kind == K::left) continue;
        // The same visit: the last row is this station's and the train has not left it yet; or it has
        // passed the station's axis and then stopped on its track (a stop the plan has not: before a
        // closed exit signal), which is an arrival, not a passing.
        bool same = !done.empty() && done.back().row.station == e->station && done.back().row.departure_s < 0;
        if (!same && e->kind == K::arrived && !done.empty() && done.back().row.station == e->station && done.back().row.passed) {
            done.back().row.passed = false;
            done.back().row.departure_s = -1;
            same = true;
        }
        if (!same) {
            done.emplace_back();
            done.back().row.station = e->station;
        }
        auto& row = done.back().row;
        if (!e->track.empty()) row.track = e->track;
        switch (e->kind) {
        case K::arrived: row.arrival_s = seconds(e->tick); break;
        case K::departed: row.departure_s = seconds(e->tick); break;
        case K::passed:
            row.departure_s = seconds(e->tick);
            row.passed = row.arrival_s < 0;
            break;
        case K::appeared:
        case K::left: break;
        }
    }
    // Each visit against the plan's first unused entry of its station.
    std::vector<char> used(plan.size(), 0);
    for (auto& d : done)
        for (std::size_t i = 0; i < plan.size(); ++i) {
            if (used[i] || plan[i].station != d.row.station) continue;
            used[i] = 1;
            d.planned = i;
            d.row.plan_arrival_s = plan[i].arrival_s;
            d.row.plan_departure_s = plan[i].departure_s;
            const auto late = [&](const std::int64_t did, const std::int32_t planned) -> std::optional<int> {
                if (did < 0 || planned < 0) return std::nullopt;
                return static_cast<int>(floor_minute(start_s + did) - floor_minute(start_s + planned));
            };
            // A train that stopped where it was planned to pass: its arrival against the passing's time.
            d.row.arrival_late_min = late(d.row.arrival_s, plan[i].arrival_s >= 0 ? plan[i].arrival_s : plan[i].departure_s);
            d.row.departure_late_min = late(d.row.departure_s, plan[i].departure_s);
            break;
        }
    // The marks of this train at each station: at the visit they were written in (the last one
    // that began before the mark, the first one otherwise).
    for (std::size_t m = 0; m < marks.size(); ++m) {
        const auto& mark = marks[m];
        if (mark.removed || mark.train != train) continue;
        const auto station = station_of(in, mark);
        if (station == StationId::none) continue;
        Done* at = nullptr;
        for (auto& d : done) {
            if (d.row.station != station) continue;
            const auto began = d.row.arrival_s >= 0 ? d.row.arrival_s : d.row.departure_s;
            if (!at || (began >= 0 && began <= seconds(mark.until != 0 ? mark.until : mark.tick) + 60)) at = &d;
        }
        if (at) at->row.marks.push_back(m);
    }
    std::vector<ScheduleRow> rows;
    const auto planned_row = [&](const std::size_t i) {
        ScheduleRow row;
        row.station = plan[i].station;
        row.plan_arrival_s = plan[i].arrival_s;
        row.plan_departure_s = plan[i].departure_s;
        return row;
    };
    std::size_t next = 0; // the plan's entries before it are written
    for (auto& d : done) {
        if (d.planned != static_cast<std::size_t>(-1)) {
            // The plan's stations before this one that the train gave no event at.
            for (; next < d.planned; ++next)
                if (!used[next]) rows.push_back(planned_row(next));
            next = std::max(next, d.planned + 1);
        }
        rows.push_back(std::move(d.row));
    }
    for (; next < plan.size(); ++next)
        if (!used[next]) rows.push_back(planned_row(next));
    return rows;
}

} // namespace openrts::signalling
