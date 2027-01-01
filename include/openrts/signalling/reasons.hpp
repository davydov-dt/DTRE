#pragma once

// Why the interlocking answers as it does: one dictionary of reasons, each a
// Russian line with its objects (docs/native-signalling-implementation.md,
// "Commands and replies"). The consoles, the journal and the tests show the
// same words.

#include <openrts/signalling/infrastructure.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace openrts::signalling {

enum class Role : std::uint8_t { dsp, dnc, admin, automation, server };

// Who gives a command: the server fills it from the login.
struct Actor {
    std::uint32_t user = 0;
    std::uint64_t session = 0;
    Role role = Role::dsp;
    // The stations a ДСП's or a ДНЦ's seat answers for (a ДНЦ's: those of his
    // dispatch sections); his commands are taken for these only. Empty: the
    // whole line (a simulator's single dispatcher, a bot, a recording made
    // before the sections). A server's seat always names them.
    std::vector<StationId> districts;
    [[nodiscard]] bool answers_for(StationId station) const {
        return districts.empty() || std::find(districts.begin(), districts.end(), station) != districts.end();
    }
    friend bool operator==(const Actor&, const Actor&) = default;
};

struct ObjectRef {
    enum Kind : std::uint8_t { none, section, sw, signal, route, station, stretch, train, instance, road } kind = none;
    std::uint64_t id = 0;
    std::uint8_t track = 0; // a stretch's track
    friend bool operator==(const ObjectRef&, const ObjectRef&) = default;
};
[[nodiscard]] inline ObjectRef ref(SectionId id) { return {ObjectRef::section, ix(id), 0}; }
[[nodiscard]] inline ObjectRef ref(SwitchId id) { return {ObjectRef::sw, ix(id), 0}; }
[[nodiscard]] inline ObjectRef ref(SignalId id) { return {ObjectRef::signal, ix(id), 0}; }
[[nodiscard]] inline ObjectRef ref(RouteId id) { return {ObjectRef::route, ix(id), 0}; }
[[nodiscard]] inline ObjectRef ref(StationId id) { return {ObjectRef::station, ix(id), 0}; }
[[nodiscard]] inline ObjectRef ref(RoadId id) { return {ObjectRef::road, ix(id), 0}; }
[[nodiscard]] inline ObjectRef ref(StretchId id, std::uint8_t track) { return {ObjectRef::stretch, ix(id), track}; }

enum class ReasonCode : std::uint8_t {
    none,
    // A route cannot be set, or waits.
    no_path,           // no route from %s to %s
    section_locked,    // section %s is locked in route %s
    section_occupied,  // section %s is occupied
    section_blocked,   // section %s is blocked
    track_closed,      // track %s is closed for traffic
    switch_locked,     // switch %s is locked in route %s
    switch_blocked,    // switch %s is blocked in the other position
    switch_local,      // switch %s is under local control
    switch_no_control, // switch %s has no control of its position
    switch_occupied,   // switch %s cannot be thrown: section %s is occupied
    conflicting_route, // conflicting route %s
    stretch_direction, // the stretch %s runs the other way (a console's route: refused; the server's own waits)
    stretch_occupied,  // stretch %s is occupied
    stretch_departure, // a departure onto stretch %s is set
    stretch_changing,  // the direction of stretch %s is changing
    block_occupied,    // the first block section %s is occupied
    signal_blocked,    // signal %s is blocked
    signal_fault,      // signal %s: a lamp has failed
    route_already_set, // route %s is already set from signal %s
    // Commands on what is set.
    route_ended,      // the route has already ended
    route_in_use,     // the route is used by a train: only an artificial release
    route_not_closed, // signal %s needs no reopening
    no_route_from,    // no route is set from signal %s
    not_locked,       // section %s is not locked
    already_so,       // already done
    release_running,  // section %s is already being released
    // Who may.
    not_your_station, // not your station: %s (controlled by %s)
    not_addressed,    // no directive for you at station %s
    request_pending,  // station %s: the request is already with the ДНЦ
    already_yours,    // station %s is already yours
    // Responsible commands.
    needs_reason,  // a responsible command needs its reason
    token_invalid, // the confirmation is out of date: repeat the command
    state_changed, // the state has changed: confirm again
    not_built,     // not built yet
    // What a responsible command will do (with needs_confirmation).
    will_release,    // section %s will be released after %s
    will_throw,      // switch %s will be thrown under an occupied section
    will_invite,     // the invitation at %s will be lit while you hold the right button
    will_open_track, // track %s will be opened for traffic
    // Added after the first rules: at the end, the numbers written before stay.
    not_your_section, // station %s is of another dispatch section (said so that every console reads it right)
    too_many_commands, // the console sends faster than the server takes from one (sim/room.hpp: the flow's limit)
    route_already_queued, // route %s is in the queue already (rules 3: the same route is not queued twice)
    // «Выезд за входной» (commands.hpp, ShuntBeyond).
    beyond_consent,    // waits for the consent of the neighbouring station's DSP and of the DNC
    beyond_permitted,  // shunting beyond entry signal %s is permitted: the stretch's track is the station's
    beyond_not_back,   // the move is still beyond entry signal %s (section %s is occupied)
    will_permit_beyond, // signal %s will show the white; no departure onto that track until the cancel
    will_take_staff,    // the key-staff of %s will be withdrawn: the stretch is locked from both ends until it is put back
    beyond_phone,       // the wrong track with a one-way automatic block: the telephone and a ДУ-50 form, not done yet
    stretch_one_way,    // %s has a one-way automatic block: its direction is not changed
    // Rules 7 (РУ-56-2018, 3.2.4 and 9.2).
    invitation_wrong_track, // no invitation at %s for a departure onto the wrong track
    // Rules 8 (РУ-56-2018, 9.2).
    invitation_no_block, // no invitation at exit signal %s: only onto a double-track stretch with an automatic block
    // Rules 16: the invitation is a lunar-white light, flashing; a mast without that lens shows none.
    invitation_no_light, // signal %s has no invitation light
    // The direction asked by the station that sends already (testers 2026-12-25: «не ваша станция» said nothing).
    sends_already, // you send on this track already: station %s changes its direction
    // Compound routes (commands.hpp, SetRoute::compound).
    compound_off, // station %s: routes to a far signal are off
    // Rules 22: the level crossings.
    crossing_closing,   // level crossing %s is closing: the signal opens when it is closed
    crossing_in_route,  // route %s is set over the level crossing
    crossing_train,     // a train is on the level crossing or runs to it
    crossing_automatic, // a stretch's level crossing: it closes and opens by itself
};

struct Reason {
    ReasonCode code = ReasonCode::none;
    ObjectRef subject;
    ObjectRef by;
    std::int64_t eta_ticks = -1; // when it may clear, if known
    bool waits = false;          // it will clear by itself: the route may wait for it
    RouteId route = RouteId::none; // of a compound route: which of its routes it is about
    friend bool operator==(const Reason&, const Reason&) = default;
};

struct State;
// An object's name as the consoles write it ("9СП", "Н → 3П", "Берёзово").
[[nodiscard]] std::string name_of(const ObjectRef& object, const Infrastructure& infra, const State* state = nullptr);
// The reason in the interface's language.
[[nodiscard]] std::string describe(const Reason& reason, const Infrastructure& infra, const State* state = nullptr);
[[nodiscard]] std::string describe(const std::vector<Reason>& reasons, const Infrastructure& infra, const State* state = nullptr);
// A span of game time in words: "3 мин", "4 с", "1 мин 30 с".
[[nodiscard]] std::string span_text(std::int64_t ticks);
// A game moment as a clock: "12:42:07" (start_s: the game's clock at tick 0).
[[nodiscard]] std::string clock_text(Tick tick, std::int64_t start_s, bool tenths = false);

} // namespace openrts::signalling
