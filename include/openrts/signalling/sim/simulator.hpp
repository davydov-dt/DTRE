// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The АРМ's simulator: the interlocking (world.hpp) with a simple train
// engine, the faults of its menu and the bots that stand in for the other
// people, on one fixed tick. Deterministic: no clock of the machine, whole
// numbers only, the only randomness from the scenario's seed; every command
// and every action of the simulator's menu is kept with its tick, so a
// session can be saved and played again to the same state byte for byte
// (recording.hpp, docs/signalling-recordings.md).
//
// A step, in this order: the inputs queued since the last one (in the order
// they were given), the trains that are due, the bots and the automation
// (their commands go to the interlocking like anyone's), the trains move by
// the signals shown, and the interlocking's tick with the occupancy they
// give.

#include <openrts/core/json5.hpp>
#include <openrts/signalling/commands.hpp>
#include <openrts/signalling/session.hpp>
#include <openrts/signalling/history.hpp>
#include <openrts/signalling/sim/line.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/timetables/running.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::signalling::sim {

// Something done from the simulator's own menu.
struct SimAction {
    enum class Kind : std::uint8_t {
        false_occupancy, // object: a section; on
        switch_control,  // object: a switch; on: its control is lost
        run_through,     // object: a switch: trailed against its position
        repair_switch,   // object: a switch: the run-through is repaired
        lamp_fault,      // object: a signal; lamp
        link,            // on: the link to the server is up
        add_train,       // train
        remove_train,    // number
        hold_train,      // number; on: it stands
        reverse_train,   // number: it turns round
        shunting_train,  // number; on: it runs by the shunting signals
        dnc,             // object: "none", "bot", "player": who sits as the ДНЦ; section: of that dispatch
                         // section alone ("player" or "none"; empty: of the whole line); number: the person's name
        bot_request,     // object: a station: its bot ДСП asks the ДНЦ for control
        set_control,     // object: a station; control, user: by the simulator's own hand
        rules,           // on: «Профессиональные»
        uncouple_train,  // number; cars: so many of its cars are left standing; side: taken from its end towards
                         // the odd direction (+1: the right one on a diagram) or the even one (-1); 0: the end
                         // away from the locomotive
        couple_train,    // number; on: it runs up to the cars standing before it and couples to them
        order_train,     // number; cars: it runs so many cars' lengths on its way and stands held (0: the order
                         // is called off)
        compound,        // object: a station; on: its routes may be set to a far signal at once (StationState::compound)
        hump,            // object: a station; user: who sits at the console of its hump, 0 nobody
    };
    Kind kind = Kind::false_occupancy;
    std::string object;
    bool on = true;
    LampFault lamp = LampFault::none;
    TrainPlan train;
    std::string number;
    Control control = Control::nobody;
    std::uint32_t user = 0;
    std::string section; // dnc: its dispatch section (the last: the tests name the others by place)
    std::int32_t cars = 0; // uncouple_train, order_train
    std::int8_t side = 0;  // uncouple_train
};

[[nodiscard]] core::json5::Value action_value(const SimAction& action);
[[nodiscard]] std::string action_from(const core::json5::Value& value, SimAction& action);
// In the interface's language: «ложная занятость 9СП: включена».
[[nodiscard]] std::string describe(const SimAction& action);

struct Train {
    TrainId id = TrainId::none;
    std::string number;
    std::uint8_t kind = 1;
    std::int8_t dir = +1;
    std::int32_t length_mm = 0;
    std::int32_t vmax_mm_s = 0;
    std::vector<std::uint32_t> edges; // the head's first
    std::int32_t head_mm = 0;         // along edges[0] the way it runs
    std::int32_t speed_mm_s = 0;
    struct Stop {
        StationId station = StationId::none;
        std::uint32_t dwell_ticks = 0;
        bool done = false;
        Tick depart_tick = 0; // its timetable's departure: it does not leave before (0: none)
        bool end = false;     // its run ends there: it is taken off the line once it has stood its time
        bool technical = false; // a technical stop (it lets another by): received on a side track where the automation receives it
        friend bool operator==(const Stop&, const Stop&) = default;
    };
    std::vector<Stop> stops;
    bool dwelling = false;
    Tick dwell_until = 0;
    bool held = false;
    bool shunting = false;
    bool restricted = false; // past an invitation: slowly to the next signal
    bool stood = false;      // an arrival is written
    StationId last_station = StationId::none; // the station it last arrived at or passed
    // Its cars (formats 2 on). While `cars` is 0 the train is one piece, as every train was before.
    std::int32_t cars = 0;    // so many
    std::int32_t cars_mm = 0; // their length together; the rest of length_mm is the locomotive
    std::int32_t ahead = 0;   // how many of them are before the locomotive the way it runs (the rest behind it)
    bool loco = true;         // false: cars left standing, nothing moves them
    bool coupling = false;    // it runs up to the cars standing before it and couples to them
    std::int32_t order_mm = 0; // the driver's order: so much farther and it stands held (0: no order)
    // In a scenario with `dynamics` (format 3 on): its own strength, by which it gathers speed and
    // brakes (timetables/running.hpp); `dynamic` off: the one acceleration and braking of all.
    bool dynamic = false;
    timetables::Dynamics dyn;
    friend bool operator==(const Train&, const Train&) = default;
};

// A train's cars as the engine counts them: its own count, or, for a train given as one piece, what
// its length makes with a locomotive of 20 m before cars of 14 m (a suburban train and a shunting unit
// given as one piece have none: a multiple unit, a locomotive alone).
struct Consist {
    std::int32_t cars = 0;
    std::int32_t cars_mm = 0;
    std::int32_t ahead = 0;
};
[[nodiscard]] Consist consist(const Train& train);

// A command or a menu action with the tick it was applied in and its place
// among that tick's.
struct Input {
    Tick tick = 0;
    std::uint32_t n = 0;
    std::optional<Command> command;
    std::optional<SimAction> action;
};

struct StepOutput {
    TickOutput world;
    std::vector<GraphEvent> graph;
    std::vector<GraphMark> marks; // the graph's marks written or changed by this step
};

class Simulator {
public:
    Simulator(std::shared_ptr<const Line> line, const Scenario& scenario);
    ~Simulator();
    Simulator(const Simulator&) = delete;
    Simulator& operator=(const Simulator&) = delete;

    // From a snapshot (snapshot()); null and `error` when it does not fit.
    [[nodiscard]] static std::unique_ptr<Simulator> restore(std::shared_ptr<const Line> line, const core::json5::Value& snapshot,
                                                            std::string& error);

    // Goes on from a moment of a history (signalling/history.hpp), a copy of its own: the interlocking as it stood,
    // the faults, and the trains on the edges they were on. A history does not say where on its edge a
    // train was, how long it is and what its timetable was: it stands at the end of its first edge, and
    // one that stood then is held (the trainer's list lets it go). Never null.
    [[nodiscard]] static std::unique_ptr<Simulator> go_on(std::shared_ptr<const Line> line, const HistoryPlayer& at);

    [[nodiscard]] const Line& line() const;
    [[nodiscard]] std::shared_ptr<const Line> line_ptr() const;
    [[nodiscard]] const World& world() const;
    [[nodiscard]] const Infrastructure& infra() const;
    [[nodiscard]] Tick tick() const;
    [[nodiscard]] std::int64_t start_s() const;
    [[nodiscard]] const std::vector<Train>& trains() const;
    // Where a train's middle is along the line, mm (the stations' own measure): what a console orders
    // the plates of one section by.
    [[nodiscard]] std::int64_t middle_mm(const Train& train) const;
    [[nodiscard]] const std::vector<TrainPlan>& waiting() const; // not yet on the line
    // The scenario's tasks and, for each, the tick it was done in (0: not yet). Part of the state.
    [[nodiscard]] const std::vector<Task>& tasks() const;
    [[nodiscard]] const std::vector<Tick>& tasks_done() const;
    // Every train given to this simulator, the scenario's and the menu's, as it was planned (after a
    // snapshot: those still to come): what a console's card takes a train's normative graph from
    // (line.hpp, planned_times). No part of the state.
    [[nodiscard]] const std::vector<TrainPlan>& plans() const;
    // The scenario's trains run by their own dynamics and the line's profile (Scenario::dynamics).
    [[nodiscard]] bool dynamics() const;
    // What a train runs under now: the limit in force over its length, mm/s (0: none but its own),
    // and the mean grade under it, millionths (+ rising its way). For the trainer's table.
    struct Under {
        std::int32_t limit_mm_s = 0;
        std::int32_t grade_ppm = 0;
    };
    [[nodiscard]] Under under(const Train& train) const;

    [[nodiscard]] bool false_occupancy(SectionId section) const;
    [[nodiscard]] bool no_control(SwitchId sw) const;
    [[nodiscard]] bool run_through(SwitchId sw) const;
    [[nodiscard]] LampFault lamp(SignalId signal) const;
    [[nodiscard]] bool link_up() const;
    [[nodiscard]] const std::string& dnc() const; // "none", "bot", "player"

    // Queued for the next step, in the order given, and kept for the
    // recording. submit gives the command's number (its Reply carries it).
    std::uint64_t submit(const Actor& actor, CommandBody body, std::string reason = {}, std::uint64_t confirm = 0);
    void act(SimAction action);
    // A line for the journal, by the server: with the next step's.
    void say(JournalKind kind, StationId station, std::string text);
    // A recording's input, as it was.
    void replay(const Input& input);
    // Commands and actions given since the last step (they act in the next one).
    [[nodiscard]] std::size_t queued() const;

    // One tick.
    const StepOutput& step();
    // What the last step gave.
    [[nodiscard]] const StepOutput& last() const;

    // The train graph. It is no part of the simulator's state (no recording,
    // no snapshot, no hash has it): the logs of what the trains did and of
    // the marks, which a console's session reads on from where it got to.
    // graph_log(): the events since the start; when it grows past its limit
    // the oldest go, and graph_dropped() says how many have gone.
    // mark_log(): every mark as it was written, changed and taken off (the
    // oldest go as the events do, marks_dropped() says how many have gone);
    // marks(): those that stand now.
    [[nodiscard]] const std::vector<GraphEvent>& graph_log() const;
    [[nodiscard]] std::uint64_t graph_dropped() const;
    [[nodiscard]] const std::vector<GraphMark>& mark_log() const;
    [[nodiscard]] std::uint64_t marks_dropped() const;
    [[nodiscard]] const std::vector<GraphMark>& marks() const;
    // A console's mark (id 0), one ended now (its id) or taken off (its id,
    // `removed`): done at once, whether the time runs or stands; who may is
    // graph_marks.hpp's. Its line of the journal comes with the next step.
    // `seat`: a ДСП's station, written with the mark. The answer is why not
    // (empty: done).
    [[nodiscard]] std::string mark(const GraphMark& mark, const Actor& from, const std::string& author, StationId seat = StationId::none);
    // A real route's line (Line::route): the trains are not the simulator's.
    // From then on a step takes the field given (the extents, the switches'
    // faults and throws), moves no train of its own, keeps no input (there is
    // no recording of such a line) and lets the automation set routes only at
    // the stations named by set_automation.
    void set_outside();
    [[nodiscard]] bool outside() const;
    void set_field(Field field);
    // A switch as it lies on site before the interlocking has thrown it (World::set_switch).
    void set_switch(SwitchId sw, bool minus);
    void set_automation(StationId station, bool on);
    [[nodiscard]] bool automation(StationId station) const;
    // The clock at tick 0: a real line's follows the server's game time.
    void set_start_s(std::int64_t start_s);
    // Who sees all that comes to the interlocking (World::set_watcher); null: nobody.
    void set_watcher(WorldWatcher* watcher);

    // Everything as canonical JSON5: the interlocking, the trains, the
    // faults, the bots' timers. A snapshot is this with the versions.
    [[nodiscard]] core::json5::Value snapshot() const;
    [[nodiscard]] std::string state_text() const; // the canonical text
    [[nodiscard]] std::string hash() const;       // of that text

    // What it started from ({scenario: …} or {snapshot: …}) and every input since.
    [[nodiscard]] const core::json5::Value& start() const;
    [[nodiscard]] const std::vector<Input>& inputs() const;

    struct Impl;

private:
    explicit Simulator(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::signalling::sim
