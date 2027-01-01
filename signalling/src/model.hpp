#pragma once

// The World's inside: its state, the pending confirmations and commands, and
// the steps of its tick (world.cpp: the field, progress, signals;
// commands.cpp: the commands; canonical.cpp: saving and loading).

#include <openrts/signalling/chain.hpp>
#include <openrts/signalling/world.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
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

struct World::Impl {
    std::shared_ptr<const Infrastructure> infra;
    const Infrastructure& in;
    Settings settings;
    State st;
    std::uint64_t rng = 0;
    std::uint64_t next_instance = 1;
    std::vector<Confirmation> confirmations;
    std::vector<Command> inbox;
    ChangeLog log;
    TickOutput* out = nullptr;

    Impl(std::shared_ptr<const Infrastructure> infrastructure, const Settings& s, std::uint64_t seed);

    // Every change of an object goes through these: its revision, the change list.
    void touch(SectionId id);
    void touch(SwitchId id);
    void touch(SignalId id);
    void touch(StretchId id, std::uint8_t track);
    void touch(StationId id);
    void touch(RouteInstance& instance);
    void touch(RoadId id);
    void say(JournalKind kind, StationId station, std::string text, const Actor* by = nullptr);
    [[nodiscard]] std::uint64_t random();
    [[nodiscard]] bool occupied(SectionId id) const { return st.sections[ix(id)].occupancy != Occupancy::free; }
    // By diamond crossing and side (Infrastructure::crossings, crossing * 2 + side): the section of an
    // edge of it a train is on this tick; none: no train on that side. From the field, not the state.
    std::vector<SectionId> crossing_busy;
    // A diamond crossing on the route's way whose other side is another route's or has a train on it.
    void crossing_obstacles(const Route& route, RouteId id, bool invitation, RouteInstanceId self, std::vector<Reason>& reasons) const;
    [[nodiscard]] SectionId crossing_train(const Route& route, RouteId id) const; // the other side's section a train is on, or none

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
    [[nodiscard]] bool before_signal(SignalId signal) const; // the section before it is occupied
    [[nodiscard]] bool road_wanted(RoadId road) const;       // something but the directive keeps it closed
    // The level crossing on the route that is not closed yet with a train before its signal; none: nothing to wait for.
    [[nodiscard]] RoadId road_waits(const RouteInstance& instance) const;

    // world.cpp
    void field(const Field& field);
    void progress();
    void signals();
    void return_traps(); // the trap switches nothing holds go back to their normal position
    bool step_instance(RouteInstance& instance); // true: it has ended
    void release(RouteInstance& instance, std::size_t index);
    void unlock_all(RouteInstance& instance);
    // How many of a shunting route's sections are to be free for it, from its signal: the first one, and where
    // that is a throat's part with no switch (Section::plain) the switch's section it was cut off.
    [[nodiscard]] std::size_t first_sections(const Route& r) const {
        return r.sections.size() > 1 && in.at(r.sections.front()).plain() ? 2 : std::min<std::size_t>(r.sections.size(), 1);
    }
    // The signal by which the move of a shunting route has turned back and left it, wholly past that
    // signal (rules 16); none: it has not.
    [[nodiscard]] SignalId turned_back_by(const RouteInstance& instance) const;
    void start_throw(SwitchId id, bool minus);
    [[nodiscard]] bool block_free(const Signal& s) const;
    [[nodiscard]] bool permits(SignalId id) const;
    [[nodiscard]] bool goes_on(const Route& r) const;
    [[nodiscard]] bool reduced(SignalId id) const;
    [[nodiscard]] bool wrong_way(const Route& r) const;
    [[nodiscard]] bool by_cab_signal(const Route& r) const;
    [[nodiscard]] bool invitation_out(const Route& r) const; // an exit signal's invitation is given onto its stretch
    [[nodiscard]] Aspect aspect(SignalId id) const;
    [[nodiscard]] bool may_open(const RouteInstance& instance, Reason& why) const;
    // The signals of a compound route open from the far one to the near one: the switches of a route after this one still go.
    [[nodiscard]] bool waits_for_next(const RouteInstance& instance) const;
    // An instance leaves the list: of a compound route, the one before it is linked to the one after it.
    void unlink(RouteInstanceId id, RouteInstanceId next);

    // commands.cpp
    void check(const Route& route, bool invitation, RouteInstanceId self, std::vector<Reason>& reasons) const;
    [[nodiscard]] const Route* find_route(SignalId start, const RouteEnd& end, RouteKind kind) const;
    [[nodiscard]] const Route* find_route(const SetRoute& request) const; // by its way's own number when it names one
    // The routes of a compound one: those it names, else the best way with nothing against it (or the best
    // one, when each has something); `reasons`: what is against it, each with its route. Empty: there is none.
    [[nodiscard]] RouteChain find_chain(const SetRoute& request, std::vector<Reason>& reasons) const;
    void check_chain(std::span<const RouteId> chain, std::span<const RouteInstanceId> selves, std::vector<Reason>& reasons) const;
    void retry_chain(RouteInstanceId first);
    RouteInstanceId create(RouteId route, const Actor& by, std::uint64_t command, RouteInstanceId series, Phase phase);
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
