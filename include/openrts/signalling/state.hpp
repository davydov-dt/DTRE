// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The interlocking's run-time state (docs/native-signalling-implementation.md,
// "The run-time state"): owned by the World, written only in its tick. Whole
// numbers only; a timer is the tick it runs out at, so nothing changes while
// it runs (and nothing is sent). `rev` grows with every change of its object:
// the confirmations of responsible commands and the journal name the
// revisions they saw.

#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/reasons.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace openrts::signalling {

enum class RouteInstanceId : std::uint64_t { none = 0 };

enum class Occupancy : std::uint8_t { free, occupied, unknown };

struct SectionState {
    std::uint32_t rev = 0;
    Occupancy occupancy = Occupancy::free;
    RouteInstanceId locked_by = RouteInstanceId::none;
    Tick release_at = 0; // an artificial release runs out then (0: none)
    bool blocked = false;
    bool closed = false; // the track is closed for traffic
    friend bool operator==(const SectionState&, const SectionState&) = default;
};

enum class Position : std::uint8_t { plus, minus, moving, lost };

struct SwitchState {
    std::uint32_t rev = 0;
    Position position = Position::plus;
    bool minus = false; // where its points lie (or go to, while moving)
    Tick moving_until = 0;
    RouteInstanceId locked_by = RouteInstanceId::none;
    bool blocked = false;
    bool local = false;
    bool run_through = false; // trailed against its position: no control until repaired
    Tick return_at = 0;       // a trap switch (Switch::trap) let go off its normal position: it goes back then (0: it does not)
    friend bool operator==(const SwitchState&, const SwitchState&) = default;
};

// What a signal shows, as its lenses light.
enum class Aspect : std::uint8_t {
    red,
    yellow,
    two_yellow,
    two_yellow_flashing, // the upper one flashing
    green,
    white,
    blue,
    invitation, // red and the lunar white flashing
    off,
    // Rules 7 (РУ-56-2018), at the end: the names written before stay.
    yellow_flashing,           // the next signal is open with two yellows (a reduced speed past it)
    yellow_white,              // a departure onto the wrong track, run by the cab signal: one block free
    green_white,               // ... two or more
    two_yellow_white,          // ... from a main track over a switch's minus
    two_yellow_flashing_white, // ... the same, two or more blocks free
    // Rules 18:
    three_yellow, // a reception onto a part of a track, up to the closed signal that divides it (Route::three_yellows)
    // Rules 28:
    yellow_green, // a four-aspect block (Infrastructure::four_aspect): two blocks are free
};
inline constexpr std::size_t aspect_count = static_cast<std::size_t>(Aspect::yellow_green) + 1;

// Open for a train: any of the aspects a train route's signal shows (not the invitation, not a shunting white).
[[nodiscard]] constexpr bool train_aspect(const Aspect a) noexcept {
    switch (a) {
    case Aspect::yellow:
    case Aspect::two_yellow:
    case Aspect::two_yellow_flashing:
    case Aspect::green:
    case Aspect::yellow_flashing:
    case Aspect::yellow_white:
    case Aspect::green_white:
    case Aspect::two_yellow_white:
    case Aspect::two_yellow_flashing_white:
    case Aspect::three_yellow:
    case Aspect::yellow_green: return true;
    default: return false;
    }
}

enum class LampFault : std::uint8_t { none, permissive, red };

// What a signal that others light shows a train that comes to it, read by its lamps: where the interlocking lights the
// signals of a part of the line alone (signalling_file.hpp), the map's scripts light the next one past its border. The
// interlocking has its own word of it all the same; of the two the stricter counts, and the first here is the strictest.
enum class Seen : std::uint8_t { closed, reduced, open };

struct SignalState {
    std::uint32_t rev = 0;
    Aspect shown = Aspect::red;
    bool blocked = false;
    LampFault fault = LampFault::none;
    // A hump signal lit by the ДСПГ (LightHump): what it is to show; `shown` has it once its switches lie. Red: it is
    // not, the signal is as any other.
    Aspect hump = Aspect::red;
    friend bool operator==(const SignalState&, const SignalState&) = default;
};

// A semi-automatic block (StretchTrack::semi_automatic): one train between the stations. `dir`, the way the consent was
// given for and the train goes; the lamps of the two desks go by it (sending: «Получение согласия», «Путевое
// отправление»; receiving: «Дача согласия», «Путевое прибытие»).
enum class LineBlock : std::uint8_t {
    neutral, // nothing is given and nobody is on the way
    consent, // the receiving station has given its consent: one departure
    sent,    // the exit signal has opened by it: closed for everybody else until the arrival is given
    running, // ... and the train is on the stretch
    arrived, // the train has left it past the entry signal: the receiving station may give the arrival
};

// A stretch's track: the way it runs now, a change asked and running.
struct StretchTrackState {
    std::uint32_t rev = 0;
    std::int8_t dir = +1;
    std::int8_t asked = 0;   // a change to this direction waits for the neighbour's consent
    Tick changing_until = 0; // the change runs (the lamps flash) until then
    LineBlock block = LineBlock::neutral; // a semi-automatic block's
    // May the station that sends `way` send a train by a semi-automatic block now.
    [[nodiscard]] bool consent_for(const int way) const noexcept { return block == LineBlock::consent && dir == way; }
    // Closed by a departure, until the arrival is given.
    [[nodiscard]] bool taken() const noexcept { return block == LineBlock::sent || block == LineBlock::running || block == LineBlock::arrived; }
    friend bool operator==(const StretchTrackState&, const StretchTrackState&) = default;
};

// A level crossing (Infrastructure::road_crossings). Closing: the notice is given, the lights for the road burn;
// closed: the notice has run out, or a train is on it.
enum class RoadState : std::uint8_t { open, closing, closed };

struct RoadCrossingState {
    std::uint32_t rev = 0;
    RoadState state = RoadState::open;
    bool held = false;  // closed by the directive ЗП, until ОП
    Tick closed_at = 0; // closing: when it is closed
    Tick opens_at = 0;  // nothing holds it any more: when it opens (0: something does)
    friend bool operator==(const RoadCrossingState&, const RoadCrossingState&) = default;
};

// Who sets a station's routes: nobody (the automation, by the server's
// setting), the ДНЦ (ДЦ), a ДСП on autonomous control.
enum class Control : std::uint8_t { nobody, dc, dsp };

struct StationState {
    std::uint32_t rev = 0;
    Control control = Control::nobody;
    std::uint32_t user = 0;           // the ДСП's
    std::uint32_t request_user = 0;   // a ДСП who asked the ДНЦ for it
    bool directive = false;           // the ДНЦ's directive waits for «Принять»
    Control directive_to = Control::nobody;
    std::uint32_t directive_user = 0; // the ДСП it gives the station to, or takes it from
    bool directive_by_server = false; // no ДНЦ for the station: the server gave it
    bool dnc = true;                  // a ДНЦ answers for the station (else the server gives the directives itself)
    bool compound = false;            // the station's setting: a route may be set to a far signal at once (SetRoute::compound)
    friend bool operator==(const StationState&, const StationState&) = default;
};

// A hump yard (Infrastructure::humps): who sits at its console, the buttons of its approach tracks.
struct HumpState {
    std::uint32_t rev = 0;
    std::uint32_t user = 0;    // the ДСПГ; 0: nobody, the hump is then the station's as it was before there was a console
    std::uint32_t consent = 0; // by approach track, a bit each: a train may be pushed onto it
    std::uint32_t held = 0;    // ... «Подтягивание» released: none is let up to the signal before the hump
    friend bool operator==(const HumpState&, const HumpState&) = default;
};

enum class Phase : std::uint8_t {
    requested,
    waiting, // in the queue: its conditions will clear
    locked_preliminary,
    locked_full, // locked, its signal closed
    throwing,    // locked, its switches going
    open,
    closed_by_train, // used: sections free behind the train
    releasing,
    cancelling, // its signal closed, the time delay running
    ended,
    refused,
    beyond, // «Выезд за входной»: the move has gone out, nothing is locked, the permission stands
};

struct RouteInstance {
    RouteInstanceId id = RouteInstanceId::none;
    RouteId route = RouteId::none;
    RouteInstanceId series = RouteInstanceId::none; // auto working's: its first instance
    std::uint32_t rev = 0;
    Phase phase = Phase::requested;
    Reason why; // why it waits, why its signal is closed
    Actor by;
    std::string source; // SetRoute::source: who asked it, in the server's words (a console's route: empty)
    std::uint64_t command = 0;
    Tick timer_until = 0; // a cancel's delay
    bool auto_working = false;
    bool invitation = false;
    bool opened = false; // its signal has been open
    bool signal_open = false;
    bool needs_reopen = false; // closed by a lost condition: opens again only by a command
    Tick beat_at = 0;          // an invitation's last hold
    bool lit = false;          // the invitation is lit now
    std::vector<std::uint8_t> progress; // per section: 0, 1 the train entered it, 2 released, 3 released artificially with no train come to it
    // A train has come onto it: some section of it was entered, not only released by hand.
    [[nodiscard]] bool entered() const {
        return std::any_of(progress.begin(), progress.end(), [](const std::uint8_t p) { return p == 1 || p == 2; });
    }
    bool beyond_entered = false;
    bool consent_wanted = false; // «Выезд за входной»: it waits for a consent
    std::uint8_t consent_missing = 0; // ... whose: 1 the ДНЦ's, 2 the neighbouring station's ДСП's
    Tick permitted_at = 0;       // ... and when it was permitted
    RouteInstanceId next = RouteInstanceId::none; // of a compound route: the route after it, while that one lives
    // From a group signal (Infrastructure::groups) with the track picked its train leaves: that track, and of the way
    // from there to the signal, by its sections, what `progress` is of the route. Such a way is set, checked, locked
    // and let go with the route. None: a route from any other signal, or one asked with no track.
    SectionId from = SectionId::none;
    std::vector<std::uint8_t> lead;
    friend bool operator==(const RouteInstance&, const RouteInstance&) = default;
};
// The way from the picked track to its group signal (RouteInstance::from); null: it has none.
[[nodiscard]] inline const GroupSignal::Way* lead_of(const Infrastructure& infra, const RouteInstance& instance) {
    if (instance.from == SectionId::none) return nullptr; // nearly every route, and asked of each in every tick
    const auto* const way = infra.lead_of(instance.route, instance.from);
    return way && way->sections.size() == instance.lead.size() ? way : nullptr;
}
// Its route's name, with the track picked: "М38 → 40П с пути 30".
[[nodiscard]] std::string title_of(const Infrastructure& infra, RouteId route, SectionId from);

// A train as the consoles see it: its number on the sections it occupies.
struct TrainMark {
    TrainId id = TrainId::none;
    std::string number;
    std::uint8_t kind = 0; // 0 passenger, 1 freight, 2 suburban, 3 shunting, 4 other
    std::int8_t dir = 0;
    std::vector<SectionId> sections; // the head's first
    bool standing = false;
    friend bool operator==(const TrainMark&, const TrainMark&) = default;
};

// The responsible commands done, per station and kind.
enum class ResponsibleKind : std::uint8_t { release, auxiliary_throw, invitation, open_track, beyond_entry, artificial_arrival, count };

struct State {
    std::uint64_t epoch = 0;   // this world's build and start
    Tick tick = 0;             // +1 per tick: the published state's number
    bool professional = false; // the rules: «Профессиональные» (real throw times) or «Игровые»
    std::vector<SectionState> sections;
    std::vector<SwitchState> switches;
    std::vector<SignalState> signals;
    std::vector<std::vector<StretchTrackState>> stretches;
    std::vector<StationState> stations;
    std::vector<RouteInstance> routes; // the live instances, by instance id
    std::vector<TrainMark> trains;     // by train id
    std::map<std::pair<std::uint16_t, std::uint8_t>, std::uint32_t> responsible;
    std::vector<RoadCrossingState> road_crossings; // empty: the line has none, or whose state it is has no words for them
    std::vector<HumpState> humps;                  // as Infrastructure::humps
    // The field's at every tick (Field::seen), by signal: not written, not in the hash and not sent; what comes of it,
    // the lights of the signals before those, is.
    std::vector<std::pair<SignalId, Seen>> seen;

    [[nodiscard]] const RouteInstance* instance(RouteInstanceId id) const;
    [[nodiscard]] RouteInstance* instance(RouteInstanceId id);
    // A compound route from one of its routes on, that one first; a route set alone: itself.
    [[nodiscard]] std::vector<RouteInstanceId> chain(RouteInstanceId from) const;
    // The routes a cancel of one takes: itself and, of a compound route, those after it that no train has
    // come to and that are not being cancelled already.
    [[nodiscard]] std::vector<RouteInstanceId> cancelled_with(RouteInstanceId id) const;
    // The route before one in a compound route; null: it is the first, or set alone.
    [[nodiscard]] const RouteInstance* before(RouteInstanceId id) const;
    // The locked instance set from a signal (not one waiting); null when none. One a train has used may
    // still hold its last sections while the next one from the signal stands: the next one then.
    [[nodiscard]] const RouteInstance* from_signal(const Infrastructure& infra, SignalId signal) const;
    [[nodiscard]] const TrainMark* train_in(SectionId section) const;
    [[nodiscard]] std::uint32_t responsible_count(StationId station) const;
    friend bool operator==(const State&, const State&) = default;
};

// What changed in a tick, by kind and id: what is sent to the consoles.
struct ChangeLog {
    std::vector<SectionId> sections;
    std::vector<SwitchId> switches;
    std::vector<SignalId> signals;
    std::vector<std::pair<StretchId, std::uint8_t>> stretches;
    std::vector<StationId> stations;
    std::vector<RouteInstanceId> routes; // changed, new or ended
    std::vector<RoadId> road_crossings;
    std::vector<std::uint16_t> humps; // by their place in Infrastructure::humps
    bool trains = false;
    bool counters = false;
    bool flags = false; // the rules
    [[nodiscard]] bool empty() const;
    void clear();
    void sort(); // by id, each once
};

// A fresh state for an infrastructure: every section free, switches plus,
// signals closed, stretches in their normal direction, nobody at the stations.
[[nodiscard]] State initial_state(const Infrastructure& infra);

} // namespace openrts::signalling
