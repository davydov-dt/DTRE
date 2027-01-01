// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The World's inside: its state, the pending confirmations and commands, and
// the steps of its tick (world.cpp: the field, progress, signals;
// commands.cpp: the commands; canonical.cpp: saving and loading).

#include "../rules/aspect_round.hpp"

#include <openrts/signalling/chain.hpp>
#include <openrts/signalling/world.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace openrts::signalling {

// A responsible command checked once and waiting for its second step.
struct Confirmation {
    std::uint64_t token = 0;
    Actor actor;
    std::uint64_t body = 0; // a hash of the command's kind and arguments
    std::vector<std::pair<ObjectRef, std::uint32_t>> revs; // the objects it touches, as the check saw them
    Tick expires = 0;
    friend bool operator==(const Confirmation&, const Confirmation&) = default;
};

struct WorldCopy {
    Settings settings;
    State st;
    std::uint64_t rng = 0;
    std::uint64_t next_instance = 1;
    std::vector<Confirmation> confirmations;
};

struct Scene; // conditions.hpp: the walks of what a route is locked by, what its signal opens by

struct World::Impl {
    std::shared_ptr<const Infrastructure> infra;
    const Infrastructure& in;
    Settings settings;
    AspectRound aspects; // what the signals show
    State st;
    std::uint64_t rng = 0;
    std::uint64_t next_instance = 1;
    std::vector<Confirmation> confirmations;
    std::vector<Command> inbox;
    ChangeLog log;
    TickOutput* out = nullptr;
    WorldWatcher* watcher = nullptr;

    Impl(std::shared_ptr<const Infrastructure> infrastructure, const Settings& s, std::uint64_t seed, std::shared_ptr<const AspectTable> table);

    // Every change of an object goes through these: its revision, the change list.
    void touch(SectionId id);
    void touch(SwitchId id);
    void touch(SignalId id);
    void touch(StretchId id, std::uint8_t track);
    void touch(StationId id);
    void touch(RouteInstance& instance);
    void touch(RoadId id);
    void touch_hump(std::size_t hump);
    void say(JournalKind kind, StationId station, std::string text, const Actor* by = nullptr);
    [[nodiscard]] std::uint64_t random();
    [[nodiscard]] bool occupied(SectionId id) const { return st.sections[ix(id)].occupancy != Occupancy::free; }
    // By diamond crossing and side (Infrastructure::crossings, crossing * 2 + side): the section of an
    // edge of it a train is on this tick; none: no train on that side. From the field, not the state.
    std::vector<SectionId> crossing_busy;
    // Of the diamond crossings on a way: the other side's section a train is on, or none.
    [[nodiscard]] SectionId crossing_train(std::span<const CrossingPass> passes) const;

    // road_crossings.cpp: the level crossings. Where the trains lie this tick, from the field, not the state;
    // which edges have one.
    struct Rider {
        std::uint32_t edge = no_edge;
        std::int8_t dir = 0;
        bool standing = false;
        std::int32_t low_mm = 0, high_mm = 0; // along the edge, from its a
    };
    std::vector<Rider> riders;
    std::vector<char> ridden;
    void place_riders(const Field& field);
    void roads();
    [[nodiscard]] bool road_covered(const RoadCrossing& road) const;
    [[nodiscard]] bool road_approached(const RoadCrossing& road, const RoadCrossing::Place& place, int dir) const;
    // The set route over it whose train is in it before the level crossing, or right before its signal; none: there is no such.
    [[nodiscard]] RouteInstanceId road_route(RoadId road) const;
    [[nodiscard]] bool before_signal(const RouteInstance& instance) const; // a train stands before the route's signal, or runs to it from the track picked
    [[nodiscard]] bool road_wanted(RoadId road) const;       // something but the directive keeps it closed

    // world.cpp
    void field(const Field& field);
    void progress();
    void signals();
    void return_traps(); // the trap switches nothing holds go back to their normal position
    void return_hump_switches(); // ... a hump's, those that have not got there
    void hump_signals();
    void put_out(const Hump::Approach& approach);         // its hump signal's lights
    [[nodiscard]] bool hump_ready(SignalId signal) const; // the switches of its way lie as they are to
    // The hump on whose console the command's object is; null: on none.
    [[nodiscard]] const Hump* hump_area(const CommandBody& body) const;
    bool step_instance(RouteInstance& instance); // true: it has ended
    void release(RouteInstance& instance, std::size_t index);
    void release_lead(RouteInstance& instance, std::size_t index); // ... of the way from its group signal's track
    void let_go(const RouteInstance& instance, SectionId section);
    bool step_lead(RouteInstance& instance, bool entering); // true: something of that way has changed
    void unlock_all(RouteInstance& instance);
    // The signal by which the move of a shunting route has turned back and left it, wholly past that
    // signal (rules 16); none: it has not.
    [[nodiscard]] SignalId turned_back_by(const RouteInstance& instance) const;
    void start_throw(SwitchId id, bool minus);
    [[nodiscard]] bool invitation_out(const Route& r) const; // an exit signal's invitation is given onto its stretch
    [[nodiscard]] Scene scene() const; // what the walks of the conditions look at: all of it
    // An instance leaves the list: of a compound route, the one before it is linked to the one after it.
    void unlink(RouteInstanceId id, RouteInstanceId next);

    // commands.cpp
    // Every condition the route is not locked by now (conditions.hpp, to_lock).
    void check(const Route& route, bool invitation, RouteInstanceId self, std::vector<Reason>& reasons, const GroupSignal::Way* lead = nullptr) const;
    // ... with the track picked its train leaves (SetRoute::from; none: check()): no way from there is a reason too.
    void check_from(RouteId route, SectionId from, RouteInstanceId self, std::vector<Reason>& reasons) const;
    [[nodiscard]] const Route* find_route(SignalId start, const RouteEnd& end, RouteKind kind) const;
    [[nodiscard]] const Route* find_route(const SetRoute& request) const; // by its way's own number when it names one
    // Why it finds none: there is no such way, or the map's author has switched it off.
    [[nodiscard]] Reason not_found(SignalId start, const RouteEnd& end, RouteKind kind, RouteId route = RouteId::none) const;
    // The routes of a compound one: those it names, else the best way with nothing against it (or the best
    // one, when each has something); `reasons`: what is against it, each with its route. Empty: there is none.
    [[nodiscard]] RouteChain find_chain(const SetRoute& request, std::vector<Reason>& reasons) const;
    // `from`: the track the first one's train leaves (SetRoute::from).
    void check_chain(std::span<const RouteId> chain, std::span<const RouteInstanceId> selves, SectionId from, std::vector<Reason>& reasons) const;
    void retry_chain(RouteInstanceId first);
    RouteInstanceId create(RouteId route, const Actor& by, std::uint64_t command, RouteInstanceId series, Phase phase, SectionId from = SectionId::none);
    void lock(RouteInstance& instance);
    void retry_waiting();
    [[nodiscard]] static bool by_hand(const Actor& actor);
    [[nodiscard]] bool controls(const Actor& actor, StationId station) const;
    [[nodiscard]] StationId station_of(const CommandBody& body) const;
    void touched(const CommandBody& body, std::vector<std::pair<ObjectRef, std::uint32_t>>& revs) const;
    [[nodiscard]] std::uint32_t rev_of(const ObjectRef& object) const;
    // An auto-working departure no train has come to: it gives way to a change of its stretch's direction.
    [[nodiscard]] bool yields(const RouteInstance& instance) const;
    // What stands against a change of a stretch track's direction now.
    void direction_obstacles(StretchId stretch, std::uint8_t track, std::vector<Reason>& reasons) const;
    // The consent is given: the departures that yield are cancelled, the lamps flash.
    void start_change(StretchId stretch, std::uint8_t track);
    void cancel(RouteInstance& instance, const Actor* by);
    // ... those departures, cancelled.
    void cancel_yielding(StretchId stretch, std::uint8_t track);

    // line_block.cpp: the semi-automatic block.
    std::vector<std::pair<StretchId, std::uint8_t>> semi; // the stretches' tracks with one
    [[nodiscard]] bool semi_automatic(StretchId stretch, std::uint8_t track) const;
    [[nodiscard]] bool unattended(StationId station) const; // nobody sits there: the server answers for it
    [[nodiscard]] StationId receives(StretchId stretch, int dir) const; // the station trains running `dir` come to
    [[nodiscard]] bool leaves_onto(const RouteInstance& instance, StretchId stretch, std::uint8_t track) const; // a departure set onto it
    void block_conditions(const SendBlockSignal& c, std::vector<Reason>& reasons, std::vector<Reason>& effects) const;
    void block_signal(const SendBlockSignal& c, const Command& command);
    void give_consent(StretchId stretch, std::uint8_t track, int way);
    void block_neutral(StretchId stretch, std::uint8_t track);
    void block_sent(const RouteInstance& instance);
    void line_blocks();

    // «Выезд за входной» (ShuntBeyond). The section past the entry signal; the permission that
    // stands over a stretch's track (null: none); what stands against a new one past `entry`.
    [[nodiscard]] SectionId past(SignalId entry) const;
    [[nodiscard]] const RouteInstance* beyond_over(StretchId stretch, std::uint8_t track, RouteInstanceId but = RouteInstanceId::none) const;
    void beyond_obstacles(const Route& route, RouteInstanceId self, std::vector<Reason>& reasons) const;
    [[nodiscard]] std::uint8_t beyond_consents(const Route& route, const Actor& actor);
    [[nodiscard]] std::uint8_t consent_of(const RouteInstance& instance, const Actor& actor) const;
    void permit_beyond(RouteInstance& instance);
    Reply handle(const Command& command);
    void execute(const Command& command, Reply& reply);
    // What stands against a command now (empty: it can be done); `effects`: what a responsible one will do.
    void conditions(const Command& command, std::vector<Reason>& reasons, std::vector<Reason>& effects) const;
};

// A hash of a command's kind and arguments (the confirmation's check).
[[nodiscard]] std::uint64_t body_hash(const CommandBody& body, const Infrastructure& infra);

} // namespace openrts::signalling
