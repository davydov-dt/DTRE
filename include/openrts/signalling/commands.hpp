// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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
    // From a group signal (Infrastructure::groups): the track the train leaves. The switches between it and the signal
    // are then set, checked and locked with the route (RouteInstance::from). None: as from any signal, those switches
    // are nobody's; the automation and an older console ask so.
    SectionId from = SectionId::none;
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

// The signals of a semi-automatic block (StretchTrack::semi_automatic, LineBlock), from the desk of one of the two
// stations. As the dispatchers among the testers have it (2026-11-22, 2026-12-11): the exit signal opens only by the
// neighbour's consent, once; from then on the stretch is closed for both until the receiving station gives the arrival,
// which it can once the train is off the stretch. An exit signal closed again with no train gone leaves it closed too:
// the artificial arrival, a responsible command, frees it. Where nobody sits the server answers for the station.
enum class BlockSignal : std::uint8_t {
    ask,                // «Запрос согласия»: by the station that wants to send (a talk by the telephone, on the real ones)
    consent,            // «Дача согласия»: by the station that will receive, asked or not
    withdraw,           // «Отмена согласия»: its own consent back, or the asked one refused, or its own asking dropped
    arrival,            // «Дача прибытия»: by the station that has received the train
    artificial_arrival, // «Искусственное прибытие», responsible: the same with no train arrived
};
struct SendBlockSignal {
    StretchId stretch = StretchId::none;
    std::uint8_t track = 0;
    StationId station = StationId::none; // whose desk it is given from: one of the stretch's two
    BlockSignal signal = BlockSignal::ask;
};

// A hump signal's lights, by the ДСПГ (Hump::Approach): its aspect while it is lit, nothing locked past it. Lit, it
// throws the switches of its way to the head switch and shows its light once they lie; red closes it at once. White is
// «Назад»: the signals along the approach track facing away from the hump show it too.
struct LightHump {
    SignalId signal = SignalId::none;
    Aspect aspect = Aspect::red;
};
// The ДСПГ's buttons at an approach track: «Согласие надвига», without which no route is set onto it; «Подтягивание»,
// without which none is set to the signal before the hump (Hump::Approach::pull_up).
struct HumpButton {
    SignalId signal = SignalId::none; // the approach track's hump signal
    bool pull_up = false;             // «Подтягивание», else the consent
    bool on = true;
};

// New kinds go to the end: a confirmation's hash holds a kind's place here.
using CommandBody = std::variant<SetRoute, CancelRoute, ArtificialRelease, ThrowSwitch, Block, Invitation, ChangeDirection,
                                 GiveConsent, CloseTrack, SetAutoWorking, Handover, RequestControl, AcceptControl, Reopen,
                                 ShuntBeyond, ConsentBeyond, CloseCrossing, SendBlockSignal, LightHump, HumpButton>;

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

// A hump signal's aspects: yellow (slow), yellow and green (normal), green (fast), white (back); Hump::Light, 0: it is none.
[[nodiscard]] std::uint8_t hump_light(Aspect aspect) noexcept;
// How fast it lets a train be pushed (Hump::push), tenths of km/h; 0: not said, or it lets none.
[[nodiscard]] std::int32_t hump_push(const Hump& hump, Aspect aspect) noexcept;
[[nodiscard]] const char* hump_aspect_text(Aspect aspect); // "medium speed": as the ДСПГ's button is called
// The approach track of a hump by its signal, null: it is none of its.
[[nodiscard]] const Hump::Approach* approach_of(const Hump& hump, SignalId signal) noexcept;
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
