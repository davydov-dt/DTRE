#pragma once

// The interlocking's commands and replies
// (docs/native-signalling-implementation.md, "Commands and replies"): one API
// for the ДСП, the ДНЦ, the automation, a recording and the tests. Everything
// that changes the interlocking is a command; its answer is a Reply.

#include <openrts/signalling/reasons.hpp>
#include <openrts/signalling/state.hpp>

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace openrts::signalling {

// A route's end as the dispatcher picks it: a signal, or a track's section.
struct RouteEnd {
    SignalId signal = SignalId::none;
    SectionId section = SectionId::none;
    friend bool operator==(const RouteEnd&, const RouteEnd&) = default;
};

struct SetRoute {
    SignalId start = SignalId::none;
    RouteEnd end;
    RouteKind kind = RouteKind::train;
    bool queue_if_waiting = true;
    bool auto_working = false; // set it again each time it ends
    // The way itself, by its place in the table: one of the several ways
    // between the same two ends (the server's own routes follow a way on the
    // track and name it so). None: the main way to `end`. It must start at
    // `start` and be of `kind`.
    RouteId route = RouteId::none;
    // Who asks it, in words, for the consoles' queue («Поставил»): the server's own commands name
    // their train, the player, the mod. A console's command has none (and one it sent is not kept).
    std::string source;
    // A compound route (chain.hpp): train routes one after another from `start` to an end past the
    // station's own train signals, set all together or not at all. Only where the station's setting is on
    // (StationState::compound). `chain`: its routes in the train's order, as the console showed them;
    // empty: the interlocking picks the best way with nothing against it.
    bool compound = false;
    std::vector<RouteId> chain;
};
struct CancelRoute {
    RouteInstanceId instance = RouteInstanceId::none;
};
struct ArtificialRelease { // responsible
    std::vector<SectionId> sections;
};
struct ThrowSwitch {
    SwitchId sw = SwitchId::none;
    bool minus = false;
    bool auxiliary = false; // under an occupied section: responsible
};
struct Block { // a signal, a switch, a section: no route over it, no throw
    ObjectRef object;
    bool on = true;
};
// «ПС», responsible: the route to `end` is locked, then the lamp is lit while
// the console repeats the command with `held` (a missed beat puts it out).
struct Invitation {
    SignalId signal = SignalId::none;
    RouteEnd end;
    bool held = false;
};
struct ChangeDirection { // by the station that will send
    StretchId stretch = StretchId::none;
    std::uint8_t track = 0;
};
struct GiveConsent { // by the station that will receive
    StretchId stretch = StretchId::none;
    std::uint8_t track = 0;
    bool on = true;
};
struct CloseTrack { // opening: responsible
    SectionId section = SectionId::none;
    bool closed = true;
};
struct SetAutoWorking {
    RouteInstanceId instance = RouteInstanceId::none;
    bool on = true;
};
// The ДНЦ's directive: the station goes to a ДСП (to_role dsp, to_user) or
// back to ДЦ (to_role dnc); it passes when the ДСП presses «Принять».
struct Handover {
    StationId station = StationId::none;
    std::uint32_t to_user = 0;
    Role to_role = Role::dsp;
};
struct RequestControl { // the ДСП's «Запрос управления»
    StationId station = StationId::none;
    bool on = true; // false: the ДНЦ's «Отказать», the ДСП's own withdrawal
};
struct AcceptControl { // the ДСП's «Принять» / «Отказаться»
    StationId station = StationId::none;
    bool accept = true;
};
struct Reopen {
    SignalId signal = SignalId::none;
};
// «Выезд за входной», responsible: a shunting move from `start` out past
// entry signal `entry`, where no shunting signal of the throat's boundary
// would bring it back and so no route leads (rules 5). The way to the entry
// signal is locked as a shunting route and `start` shows the white; then,
// the move gone out, the permission stands (Phase::beyond) until the ДСП
// cancels it, which he may once the move is back inside. While it stands no
// departure of either station is set onto that track of the stretch and its
// direction is not changed. The way back is the station's own: a reception
// by the entry signal, or its invitation.
// How it is let out is the stretch's track's (BeyondKind, the dispatchers
// among the testers, 2026-12-18): by the right track of a double-track stretch
// the ДСП's (the ДНЦ's) word is enough, the command is an ordinary one and
// ends by itself when the move is back; on a single track and by the wrong
// track with a two-way automatic block the track's key-staff is withdrawn, a
// responsible command, and put back by its cancel; by the wrong track with a
// one-way block it is the telephone and a ДУ-50 form, refused until the forms
// are made. By the rules' settings (Settings::beyond_consent) it waits for
// two consents (ConsentBeyond): of the ДСП of the station the stretch leads
// to and of the ДНЦ; who is not there, the server answers for.
struct ShuntBeyond {
    SignalId start = SignalId::none;
    SignalId entry = SignalId::none;
};
struct ConsentBeyond { // the ДНЦ's
    RouteInstanceId instance = RouteInstanceId::none;
    bool on = true;
};

// The directives of a station's level crossing: «ЗП» closes it (after the notice, Settings::crossing_notice) and
// holds it closed, «ОП» takes that off and opens it. Refused while a train needs it closed: on it, running to it,
// or with a route over it, which is cancelled first.
struct CloseCrossing {
    RoadId road = RoadId::none;
    bool closed = true;
};

// New kinds go to the end: a confirmation's hash holds a kind's place here.
using CommandBody = std::variant<SetRoute, CancelRoute, ArtificialRelease, ThrowSwitch, Block, Invitation, ChangeDirection,
                                 GiveConsent, CloseTrack, SetAutoWorking, Handover, RequestControl, AcceptControl, Reopen,
                                 ShuntBeyond, ConsentBeyond, CloseCrossing>;

struct Command {
    std::uint64_t id = 0;
    Actor actor;
    CommandBody body;
    std::string reason;         // required for responsible ones
    std::uint64_t confirm = 0;  // the token of the first confirmation
    std::uint64_t seen_seq = 0; // the state the sender saw (for the journal)
};

enum class Outcome : std::uint8_t { done, queued, waiting, refused, needs_confirmation };

struct Reply {
    std::uint64_t command = 0;
    Actor actor;
    Outcome outcome = Outcome::done;
    std::vector<Reason> reasons;
    std::uint64_t confirm_token = 0;
    RouteInstanceId instance = RouteInstanceId::none;
};

// Is it a responsible command (two steps, a reason, the counter)?
[[nodiscard]] bool responsible(const CommandBody& body);
// How a move is let out past entry signal `entry`, by the stretch's track behind it.
enum class BeyondKind : std::uint8_t {
    verbal, // the right track of a double-track stretch, running its own way: a word
    staff,  // a single track, or the wrong track with a two-way automatic block: the key-staff
    phone,  // the wrong track with a one-way automatic block: the telephone, a ДУ-50 form
};
[[nodiscard]] BeyondKind beyond_kind(const Infrastructure& in, const State& state, SignalId entry);
// ... the station at the stretch's other end (none: the line's end).
[[nodiscard]] StationId beyond_neighbour(const Infrastructure& in, SignalId entry);
// The same with the state: «Выезд за входной» by a word is not a responsible command.
[[nodiscard]] bool responsible(const CommandBody& body, const Infrastructure& in, const State& state);
// The command's name in the interface's language: "Маршрут Н → 3П", "Искусственное размыкание 9СП, 11СП".
[[nodiscard]] std::string describe(const CommandBody& body, const Infrastructure& infra, const State& state);

} // namespace openrts::signalling
