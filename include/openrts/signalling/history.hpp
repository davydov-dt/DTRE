// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What has just been: the last minutes of a world, kept so that they can be
// played again to the same state byte for byte (docs/signalling-recordings.md,
// "The history"). A dispatcher or a player sees a wrong signal after it has
// happened: the state alone then shows what came of it, not why.
//
// It is a copy of the world's state (the base) and everything that came to
// it from outside since: the commands, the field where it changed, the
// settings. The world takes nothing from any clock, so the same given to the
// same state is the same state again. Beside them what was only seen: what
// the route's own signals showed, where the two signallings differed, the
// clock. That is played as it was written; the interlocking works its part
// out anew.
//
// The bases come once a minute and the oldest minute goes when what is left
// is long enough; a limit of memory stands above that.

#include <openrts/signalling/commands.hpp>
#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/lights.hpp>
#include <openrts/signalling/world.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace openrts::signalling {

// --- What came to the world

// A train's place in the field from this tick on: of the edges it had, how many are left out at its
// head and at its tail, and what is put there instead. `part`: which of the field's extents of that
// train's number it is (a faulty track circuit's have no train).
struct HistoryTrain {
    TrainId train = TrainId::none;
    std::uint16_t part = 0;
    bool gone = false;
    std::uint16_t cut_head = 0, cut_tail = 0;
    std::vector<std::uint32_t> head, tail;
    std::string number;
    std::uint8_t kind = 0;
    std::int8_t dir = 0;
    bool standing = false;
    bool certain = true;
    // Where it covers those of its edges that have a level crossing: the edge's place in the list, from
    // and to. Not the metres it was at: any that lie the same way from every crossing of the edge.
    struct Cover {
        std::uint16_t at = 0;
        std::int32_t low_mm = 0, high_mm = 0;
        friend bool operator==(const Cover&, const Cover&) = default;
    };
    std::vector<Cover> covers;
    friend bool operator==(const HistoryTrain&, const HistoryTrain&) = default;
};
// The field's other lists, whole, when one of them changes.
struct HistoryFaults {
    std::vector<SwitchId> no_control, run_through;
    std::vector<std::pair<SignalId, LampFault>> lamps;
    std::vector<std::pair<SignalId, Seen>> seen;
    friend bool operator==(const HistoryFaults&, const HistoryFaults&) = default;
};
struct HistoryThrown { // points moved in the field in this tick
    std::vector<std::pair<SwitchId, bool>> points;
    friend bool operator==(const HistoryThrown&, const HistoryThrown&) = default;
};
struct HistoryInput {
    Tick tick = 0; // the state's before the step it comes to, as a recording's
    std::variant<Command, HistoryTrain, HistoryFaults, HistoryThrown, WorldSetting> what;
};

// --- What was seen

// What a mast of the route's own signals showed, and what its script went by then.
struct GameSignal {
    MastLights lights;
    std::uint8_t aspect = 0;      // its state in the route's own words (0 stop … 7 clear)
    std::uint8_t next = 0;        // the next signal's; no_next: none
    std::uint8_t mode = 0;        // 0 manual, 1 open, 2 automatic; +4 held, +8 at the dispatcher's own pick, +16 lit by the interlocking (a zone)
    std::int8_t route_set = -1;   // the way leads on by the switches; -1: not written
    std::int8_t block_state = -1; // 0 free, 1 taken, 2 a joint taken; -1: not written
    static constexpr std::uint8_t no_next = 255;
    friend bool operator==(const GameSignal&, const GameSignal&) = default;
};
struct HistoryLights {
    SignalId signal = SignalId::none;
    GameSignal game;
    friend bool operator==(const HistoryLights&, const HistoryLights&) = default;
};
// The comparison's case (server/signalling_compare.hpp) begins, or ends.
struct HistoryCase {
    std::uint32_t number = 0;
    bool over = false;
    SignalId signal = SignalId::none;
    Difference difference = Difference::none;
    std::string cause; // its key in the journal
    MastLights game;
    Aspect native = Aspect::off;
    bool by_code = false; // of a border without lamps: the lights are the cab signal's code
    friend bool operator==(const HistoryCase&, const HistoryCase&) = default;
};
struct HistoryClock {
    std::int64_t start_s = 0; // the clock at tick 0 from now on
    friend bool operator==(const HistoryClock&, const HistoryClock&) = default;
};
struct HistorySeen {
    Tick tick = 0; // of the state it was seen with
    std::variant<HistoryLights, HistoryCase, HistoryClock> what;
};

// --- A piece of a history, whole

// The field as a history has it: its trains by their number and part, the covers as written.
struct HistoryField {
    struct Train {
        std::uint16_t part = 0;
        TrainExtent extent;
    };
    std::vector<Train> trains;
    HistoryFaults faults;
};
// Everything as it stood at a tick.
struct HistoryBase {
    std::shared_ptr<const WorldCopy> world;
    HistoryField field; // of the tick before
    std::vector<HistoryLights> lights;
    std::vector<HistoryCase> cases; // that stand
    std::int64_t start_s = 0;
    [[nodiscard]] Tick tick() const { return world ? state_of(*world).tick : 0; }
};
struct HistoryRecord {
    std::shared_ptr<const Infrastructure> infra;
    int rules = 0;
    HistoryBase base;
    std::vector<HistoryInput> inputs;
    std::vector<HistorySeen> seen;
    Tick end = 0;                               // the last tick of it
    std::shared_ptr<const WorldCopy> end_world; // as the world was then: what a repeat has to come to
    // Not the whole of what was asked for: the memory's limit took the oldest.
    bool cut_short = false;
};

// --- Keeping it

class History final : public WorldWatcher {
public:
    struct Options {
        Tick keep = 3000;                    // 5 minutes, of game time
        Tick base_every = 600;               // a minute
        std::size_t most_bytes = 32u << 20;  // above it the oldest goes, five minutes or not
    };
    // The world is between two ticks and nothing is submitted to it. It has to be told of this watcher
    // (World::set_watcher), and outlive it.
    History(const World& world, std::int64_t start_s, Options options);

    void on_tick(const Field& field, const std::vector<Command>& commands) override;
    void on_setting(const WorldSetting& setting) override;
    // What was seen since; the same as before is not written again.
    void lights(SignalId signal, const GameSignal& game);
    void seen(HistoryCase one);
    void clock(std::int64_t start_s);

    [[nodiscard]] HistoryRecord record() const;

    struct Size {
        Tick from = 0, to = 0;
        std::size_t bases = 0, inputs = 0, seen = 0;
        std::size_t bytes = 0;     // about
        std::size_t base_bytes = 0; // of them the bases'
        bool cut_short = false;
        double base_ms = 0.0, base_ms_max = 0.0; // a base's making: the mean and the longest
    };
    [[nodiscard]] Size size() const;

private:
    struct Part {
        HistoryBase base;
        std::vector<HistoryInput> inputs;
        std::vector<HistorySeen> seen;
        std::size_t bytes = 0, base_bytes = 0;
    };
    void begin();
    void trim();
    void put(HistoryInput input, std::size_t bytes);
    void put(HistorySeen seen, std::size_t bytes);

    const World& world_;
    Options options_;
    std::vector<std::shared_ptr<Part>> parts_; // the oldest first; the last one grows
    std::vector<std::vector<std::int32_t>> roads_; // by edge: where its level crossings lie, in order
    HistoryField field_;
    std::vector<GameSignal> lights_; // by signal
    std::vector<char> lit_;          // by signal: it has been told of
    std::vector<HistoryCase> cases_;
    std::int64_t start_s_ = 0;
    std::size_t bytes_ = 0;
    bool cut_short_ = false;
    std::uint64_t bases_ = 0;
    double base_ms_ = 0.0, base_ms_max_ = 0.0;
};

// --- Playing it again

class HistoryPlayer {
public:
    // `places`: how often a place to come back to is kept, in ticks (0: the beginning alone).
    explicit HistoryPlayer(HistoryRecord record, Tick places = 100);
    ~HistoryPlayer();
    HistoryPlayer(const HistoryPlayer&) = delete;
    HistoryPlayer& operator=(const HistoryPlayer&) = delete;

    [[nodiscard]] const HistoryRecord& record() const noexcept;
    [[nodiscard]] Tick begin() const noexcept;
    [[nodiscard]] Tick end() const noexcept;
    [[nodiscard]] Tick tick() const noexcept;
    [[nodiscard]] const World& world() const noexcept;
    // As they were at this tick.
    [[nodiscard]] const GameSignal* game(SignalId signal) const; // null: nothing was told of it
    [[nodiscard]] const std::vector<HistoryCase>& cases() const noexcept;
    [[nodiscard]] std::int64_t start_s() const noexcept;
    [[nodiscard]] const HistoryField& field() const noexcept;

    // Who is told of all that comes to the world while it plays on, as World::set_watcher's; a place come back to is not told of.
    void watch(WorldWatcher* watcher);
    // One tick on; false at the end. What the world gave is last().
    bool step();
    [[nodiscard]] const TickOutput& last() const noexcept;
    // To a tick, back or on; one outside the record is its nearest end. True: it went another way than
    // step by step (last() is then of that tick alone).
    void seek(Tick tick);
    // At the end: is the state the one the record ended with, byte for byte? True when it has none.
    [[nodiscard]] bool same_end() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Plays the whole of it; empty: it came to the same state. Else the first lines that differ.
[[nodiscard]] std::vector<std::string> repeat_difference(const HistoryRecord& record, std::size_t limit = 40);

// Who asked for each route, in the server's words (SetRoute::source), said another way: all through the record alike,
// so that it plays to the same end. The words may name a player, and a case names nobody.
void change_sources(HistoryRecord& record, const std::function<std::string(const std::string&)>& change);

// --- As a text (docs/signalling-recordings.md)

[[nodiscard]] core::json5::Value history_value(const HistoryRecord& record);
// Of the line whose infrastructure it was made on. The error; empty when `out` is read.
[[nodiscard]] std::string history_from(const core::json5::Value& value, std::shared_ptr<const Infrastructure> infra, HistoryRecord& out);

} // namespace openrts::signalling
