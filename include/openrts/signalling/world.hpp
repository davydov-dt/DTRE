// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The interlocking as one object (docs/native-signalling-implementation.md,
// "The world and its phase", "The interlocking"): the infrastructure, the
// state and the tick that changes it. The server holds one; the simulator
// (sim/simulator.hpp) holds one behind the same session a console uses with
// a server.
//
// A tick, in this order: the field (occupancy from the trains' extents, the
// switches' control), progress (signals closed behind trains, sectional
// release, switches arriving, the timers), the routes that wait, the
// commands in the order they came, the level crossings, the signals, then
// the change list. No
// clock but the tick; the only randomness is the confirmation tokens', from
// a seed.

#include <openrts/core/json5.hpp>
#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/commands.hpp>
#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/state.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openrts::signalling {

// The interlocking's times, in ticks (docs: "The interlocking", Settings).
struct Settings {
    std::uint32_t switch_throw = 10;       // «Игровые»: 1 s; «Профессиональные»: 3 s (a crossover's two in turn)
    std::uint32_t cancel_free = 40;        // a cancel with the approach free
    std::uint32_t cancel_train = 1800;     // 3 min: a train route, the approach occupied
    std::uint32_t cancel_shunting = 600;   // 1 min
    std::uint32_t release_train = 1800;    // an artificial release, by the route's kind
    std::uint32_t release_shunting = 600;
    std::uint32_t invitation_beat = 5;     // the console's hold repeats; none for that long: out
    std::uint32_t direction_change = 60;   // 6 s: the lamps flash
    std::uint32_t confirm = 300;           // a confirmation's life, 30 s
    // «Выезд за входной» (commands.hpp, ShuntBeyond): it needs two consents,
    // of the ДСП of the station the stretch leads to and of the ДНЦ (the
    // dispatchers among the testers, 2026-12-18); where nobody sits the
    // server gives them, with a line in the journal. Off: no consent is
    // asked. The key-staff is not a setting: the stretch's track says
    // whether it is needed (BeyondKind).
    bool beyond_consent = true;
    // The level crossings (road_crossings.cpp). The notice: from the first flash to a crossing closed, 1 min; and how
    // long after the last train is off it opens (a short loss of a shunt opens nothing).
    std::uint32_t crossing_notice = 600;
    std::uint32_t crossing_release = 80;
    // A trap switch (Switch::trap) goes back into its dead end by itself so long after it was thrown or the route
    // over it was released, 1 min (a dispatcher among the testers, 2026-12-29).
    std::uint32_t trap_return = 600;
    // A hump's switches (Hump::tree), a hump's dispatcher among the testers, 2026-12-31: thrown in 0.6 s at most; one
    // with no control of its position 1 s after the throw goes back by itself to where it lay.
    std::uint32_t hump_throw = 6;
    std::uint32_t hump_return = 10;
    friend bool operator==(const Settings&, const Settings&) = default;
};
[[nodiscard]] Settings game_settings();         // «Игровые»
[[nodiscard]] Settings professional_settings(); // «Профессиональные»

// Where a train is, for the occupancy: its edges, and what the consoles show of it.
struct TrainExtent {
    TrainId train = TrainId::none; // none: an occupancy with no train (a faulty track circuit)
    std::string number;
    std::uint8_t kind = 0;
    std::int8_t dir = 0;
    bool standing = false;
    std::vector<std::uint32_t> edges; // the head's first
    // Of each of `edges`: from where to where the train covers it, mm from its a; empty: the whole of every one.
    // For the level crossings, which stand in the middle of a section.
    std::vector<std::array<std::int32_t, 2>> covers;
    bool certain = true;              // false: its sections become unknown
    // Along the line (Node::at_mm): the middle of what it covers of its head's edge. Of the trains in one
    // section the one further right has more. For the consoles; the World does not look at it.
    std::int64_t at_mm = 0;
};

// What the field reports this tick besides the trains.
struct Field {
    std::vector<TrainExtent> extents;
    std::vector<SwitchId> no_control;                         // switches whose position is not reported
    std::vector<SwitchId> run_through;                        // trailed against their position this tick
    // Points moved in the field, not by the interlocking (a hand throw, a
    // wheel): where they lie now. A signal over such a switch closes by the
    // usual check. The simulator's line has none; the game's track has
    // (the server's adapter).
    std::vector<std::pair<SwitchId, bool>> thrown;            // the switch, in minus
    std::vector<std::pair<SignalId, LampFault>> lamp_faults;  // every signal with a failed lamp
    // The signals others light, as they are seen (state.hpp, Seen): those a signal of the interlocking's own looks at.
    // None, as a rule: it lights them all, or none and only opens and closes the map's.
    std::vector<std::pair<SignalId, Seen>> seen;
};

enum class JournalKind : std::uint8_t { event, command, refusal, alarm, responsible, bell };

struct JournalEntry {
    Tick tick = 0;
    JournalKind kind = JournalKind::event;
    StationId station = StationId::none; // whose messages window; none: the line's
    Role role = Role::server;            // who did it (a ДСП's own lines carry no name)
    std::uint32_t user = 0;
    std::string text;
};

struct TickOutput {
    ChangeLog changes;
    std::vector<Reply> replies;
    std::vector<JournalEntry> journal;
};

// What is set in the world by its owner's own hand, outside the commands (World::set_*).
struct WorldSetting {
    enum class Kind : std::uint8_t { rules, dnc, control, compound, points, hump };
    Kind kind = Kind::rules;
    bool on = false;                     // rules, dnc, compound; points: they lie in minus
    StationId station = StationId::none; // dnc, control, compound, hump
    Control control = Control::nobody;
    std::uint32_t user = 0; // control; hump: who sits at its console, 0 nobody
    SwitchId sw = SwitchId::none;
    friend bool operator==(const WorldSetting&, const WorldSetting&) = default;
};

// Somebody who sees all that comes to a world from outside, as it comes: with the state it came to
// it is all the world's state is made of, so the same given to a world of the same state gives the
// same state again (history.hpp). It only looks.
class WorldWatcher {
public:
    virtual ~WorldWatcher() = default;
    // Before anything of the tick is done: the field and the commands it will take, in their order.
    virtual void on_tick(const Field& field, const std::vector<Command>& commands) = 0;
    // The setting is something new; it is done right after.
    virtual void on_setting(const WorldSetting& setting) = 0;
};

// The whole of a world's state between two ticks, kept as it is (no text is made of it: a moment's
// work on the largest line); World::copy, World::assign.
struct WorldCopy;
[[nodiscard]] const State& state_of(const WorldCopy& copy) noexcept;
[[nodiscard]] std::size_t memory_of(const WorldCopy& copy); // bytes, about
// As World::save writes it.
[[nodiscard]] core::json5::Value world_value(const WorldCopy& copy, const Infrastructure& infra);
[[nodiscard]] std::shared_ptr<const WorldCopy> world_from(const core::json5::Value& value, const Infrastructure& infra, std::string& error);

struct Explanation;

class World {
public:
    // `aspects`: what the signals show by (aspect_table.hpp); none: the table built in. It is not in the state, a
    // snapshot or a recording: one made with another table plays right with that table alone.
    World(std::shared_ptr<const Infrastructure> infra, const Settings& settings, std::uint64_t seed, std::shared_ptr<const AspectTable> aspects = nullptr);
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    [[nodiscard]] const Infrastructure& infrastructure() const;
    [[nodiscard]] std::shared_ptr<const Infrastructure> infrastructure_ptr() const;
    [[nodiscard]] const State& state() const;
    [[nodiscard]] const AspectTable& aspects() const;
    // What the signal shows by the state now, with the rule that says so: its aspect is the state's (Signal::shown)
    // once the tick is over. Worked out when it is asked; the state and what is sent have the aspect alone.
    [[nodiscard]] Indication indication(SignalId signal) const;
    // Why it shows that (explain.hpp): every condition by the state and the field of the last tick. `words`: with the
    // interface's lines; else the conditions alone.
    [[nodiscard]] Explanation explain(SignalId signal, bool words = true) const;
    [[nodiscard]] const Settings& settings() const;

    // Queued; applied in the next tick, in the order submitted.
    void submit(Command command);
    // One tick. `out` is cleared first.
    void tick(const Field& field, TickOutput& out);

    // What would answer a SetRoute now, nothing changed: the route found and
    // what blocks it (empty: it would lock).
    struct Preview {
        RouteId route = RouteId::none;
        std::vector<Reason> reasons;
        std::vector<RouteId> chain; // a compound route's: its routes, `route` the first of them
    };
    [[nodiscard]] Preview preview(const SetRoute& request) const;
    // The routes from a signal of a kind (what the console lights as possible ends).
    [[nodiscard]] std::vector<RouteId> routes_from(SignalId start, RouteKind kind) const;

    // Outside the commands: the rules' set (the server's setting), for which
    // stations a ДНЦ answers (the whole line, or one station: its dispatch
    // section's ДНЦ came or went), who holds a station at the start.
    void set_rules(bool professional);
    void set_dnc_present(bool present);
    void set_dnc(StationId station, bool present);
    void set_control(StationId station, Control control, std::uint32_t user);
    // The station's setting: may a route be set to a far signal at once (SetRoute::compound)?
    // Who sits at the console of the station's hump, 0: nobody; whoever leaves it leaves its signals closed.
    void set_hump(StationId station, std::uint32_t user);
    void set_compound(StationId station, bool on);
    // Where a switch's points lie when the world starts on a track that has
    // them already (the game's): no throw, no journal.
    void set_switch(SwitchId sw, bool minus);

    // The whole of it in the canonical form (canonical.hpp) and back; load
    // returns nothing on success, else what is wrong.
    [[nodiscard]] core::json5::Value save() const;
    [[nodiscard]] std::string load(const core::json5::Value& value);
    // The same without a text, of a world of the same infrastructure. Commands submitted and not yet
    // taken by a tick are no part of either.
    [[nodiscard]] std::shared_ptr<const WorldCopy> copy() const;
    void assign(const WorldCopy& copy);

    // One, or none (null). It has to outlive the world or be taken off.
    void set_watcher(WorldWatcher* watcher);
    // A setting as a watcher saw it.
    void set(const WorldSetting& setting);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::signalling
