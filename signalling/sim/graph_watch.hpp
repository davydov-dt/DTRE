// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the train graph (ГИД) gets besides the simulator's own events
// (session.hpp: GraphEvent, GraphMark), found from the interlocking's state
// after each tick:
//   - on a real route's line the events themselves: its trains are the
//     players' and the server's, the simulator moves none, so where each one
//     is comes only as the sections it occupies. A train seen for the first
//     time has appeared; one that stands for stop_after has arrived (at the
//     station whose track it stands on, else at a place of the stretch) and
//     departs when it moves; a station run through without a stop is passed
//     (at the middle of the time its head was at the station); a block
//     signal passed on a stretch is a point of the stretch; a train that is
//     no more on the line's track has left (at the station its head was
//     at, else at its place of the stretch);
//   - the mark of a train held before a closed entry signal: it stands in the
//     section before the signal, the signal shows red, and that lasts for
//     held_after; the mark is written from the moment the train stopped, and
//     once more with `until` when the signal opens or the train's head is
//     no more in that section (a train that pulls up to the signal and
//     stands again waits on: the mark has one end);
//   - the mark of a running time over its norm: the time between a train's
//     events at two neighbouring stations against the line's norm for its
//     kind and way (sim::Line::running). No norm, no mark.
// It is no part of the simulator's state: a recording replays without it and
// writes the same marks again by itself.

#include <openrts/signalling/session.hpp>
#include <openrts/signalling/sim/line.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace openrts::signalling::sim {

class GraphWatch {
public:
    static constexpr Tick held_after = 10 * ticks_per_second;
    static constexpr Tick stop_after = 3 * ticks_per_second;
    static constexpr std::uint32_t over_by_s = 60; // a running time is over its norm from a whole minute

    GraphWatch(const Infrastructure& in, const Line& line);

    // After a tick. `events`: what the simulator's trains did in it; with
    // `derive` the watch adds the events it finds itself (a real line). The
    // marks written or changed are added to `marks`; a new one takes its id
    // from `next_id`.
    void step(const State& state, bool derive, std::vector<GraphEvent>& events, std::vector<GraphMark>& marks, std::uint64_t& next_id);

private:
    struct Seen {
        bool touched = false;
        std::string number;
        std::uint8_t kind = 0;
        std::int8_t dir = 0;
        SectionId head = SectionId::none;
        std::int64_t at_mm = 0;
        // The events found from the state.
        bool known = false; // `appeared` is written
        Tick stood_since = 0;
        bool standing = false;
        bool stop_written = false;
        StationId in_station = StationId::none; // the station its head is at
        Tick entered = 0;
        std::string track;
        bool stopped_here = false;
        StationId stop_station = StationId::none; // where the stop that is written is
        std::string stop_track;
        Tick last_tick = 0;
        // The running time: the station it last left or passed.
        StationId from = StationId::none;
        Tick from_tick = 0;
        bool from_stop = false;
        // Its last stop on a stretch.
        Tick stop_tick = 0;
        std::int64_t stop_at = 0;
        bool stop_known = false;
        // Before a closed entry signal.
        SignalId held_signal = SignalId::none; // the one it stands before now
        Tick held_since = 0;
        GraphMark held;                        // the last one written (id 0: none)
        SignalId held_at = SignalId::none;     // its signal
        bool held_open = false;                // it has no end yet
    };

    void derive(const State& state, const TrainMark& mark, Seen& seen, std::vector<GraphEvent>& events);
    void note(const GraphEvent& event, Tick now, std::vector<GraphMark>& marks, std::uint64_t& next_id);
    void hold(const State& state, const TrainMark& mark, Seen& seen, std::vector<GraphMark>& marks, std::uint64_t& next_id);
    void release(Seen& seen, Tick now, std::vector<GraphMark>& marks);
    [[nodiscard]] GraphEvent event(GraphEvent::Kind kind, TrainId id, const Seen& seen, Tick tick, StationId station, std::int64_t at, std::string track = {}) const;
    // A section's end along the line: the far one the way a train runs, or the near one.
    [[nodiscard]] std::int64_t end_of(SectionId section, std::int8_t dir, bool far) const;

    const Infrastructure& in_;
    const Line& line_;
    std::vector<std::pair<std::int64_t, std::int64_t>> span_;  // by the section: its least and greatest distance along the line
    std::vector<std::vector<SignalId>> entries_;               // by the section: the entry signals it stands before
    std::map<std::pair<StationId, StationId>, StretchId> between_;
    std::map<TrainId, Seen> seen_;
};

} // namespace openrts::signalling::sim
