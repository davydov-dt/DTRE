// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A console's session with the interlocking
// (docs/native-signalling-implementation.md, "The network", "A program of
// its own"): what the АРМ sends and what comes back, as typed messages. The
// АРМ's windows know only this interface. Behind it is the simulator in the
// same process (sim/local_session.hpp) or, from stage 4a, the server over
// protocol v2: the messages are the same, only the transport differs.
//
// The state comes as one Snapshot and then Changes, each naming the one
// before it (epoch, prev, seq); a gap or a Digest that does not match the
// console's copy asks for a new Snapshot (resync). Commands go up with the
// sender's own number and come back as a Reply.

#include <openrts/signalling/commands.hpp>
#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/state.hpp>
#include <openrts/signalling/world.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace openrts::signalling {

// What a console learns when it connects.
struct Hello {
    std::shared_ptr<const Infrastructure> infra;
    std::string line;         // the line's name
    Actor you;                // who the server takes you for
    std::string your_name;
    StationId station = StationId::none; // a ДСП's own station
    Settings settings;
    std::int64_t start_s = 0; // the clock at tick 0, seconds from midnight
    bool simulator = false;   // the trains and the other people are the simulator's
    bool voice = false;       // the server relays voice (the selector works)
    // A server's line: the other consoles are people's, with names (the
    // trains may still be a trainer's: `simulator`).
    bool people = false;
    int level = 0; // the server's level of the wire's words (console_level); 0: this program's own, no wire between
    [[nodiscard]] bool knows(const int words) const noexcept { return level == 0 || level >= words; }
};

// --- The state

struct Snapshot {
    State state;
};

struct Changes {
    std::uint64_t epoch = 0;
    Tick prev = 0; // the seq of the Changes (or Snapshot) before this one
    Tick seq = 0;  // the tick it was made in
    std::vector<std::pair<SectionId, SectionState>> sections;
    std::vector<std::pair<SwitchId, SwitchState>> switches;
    std::vector<std::pair<SignalId, SignalState>> signals;
    std::vector<std::pair<std::pair<StretchId, std::uint8_t>, StretchTrackState>> stretches;
    std::vector<std::pair<StationId, StationState>> stations;
    std::vector<std::pair<RoadId, RoadCrossingState>> road_crossings;
    std::vector<std::pair<std::uint16_t, HumpState>> humps; // by their place in Infrastructure::humps
    std::vector<RouteInstance> routes;  // new and changed
    std::vector<RouteInstanceId> ended; // gone
    std::optional<std::vector<TrainMark>> trains;
    std::optional<std::map<std::pair<std::uint16_t, std::uint8_t>, std::uint32_t>> responsible;
    std::optional<bool> professional; // the rules, when they change
};

// The hash of the state at a tick (canonical.hpp), every few seconds: the
// console checks its copy against it.
struct Digest {
    Tick seq = 0;
    std::string hash;
};

// The game clock: the tick now, and how the simulator's time runs.
struct Clock {
    Tick tick = 0;
    int speed = 1; // ×1, ×2, ×5, ×10; a real line's: the server's, up to its most
    bool paused = false;
    // The clock at tick 0 when it is another than told before (Hello::start_s): the server's game time was
    // set, or runs ahead of the ticks. -1: as it was. An older console passes it by.
    std::int64_t start_s = -1;
};

struct Link {
    bool up = true;
};

// The answer to Session::preview.
struct PreviewAnswer {
    std::uint64_t id = 0;
    RouteId route = RouteId::none;
    std::vector<Reason> reasons;
    std::vector<RouteId> chain; // a compound route's: its routes in the train's order, `route` the first of them
};

// --- The train graph (ГИД): what a train did, as it happened

struct GraphEvent {
    enum class Kind : std::uint8_t { appeared, arrived, departed, passed, left };
    Kind kind = Kind::passed;
    Tick tick = 0;
    TrainId train = TrainId::none;
    std::string number;
    std::uint8_t train_kind = 0;
    std::int8_t dir = 0;
    StationId station = StationId::none; // where (its axis); none: a line's end
    std::string track;                   // the station track's number
    std::int64_t at_mm = 0;              // along the line
    std::uint64_t hand = 0;              // put by hand: its GraphMark's id (graph_marks.hpp, with_hand_marks); the server's own events are automatic
};

// A mark on the graph. Written by itself or by any dispatcher:
//   text      a dispatcher's own words at a point of the graph (a time and a
//             station or a place of a stretch), of a train's thread when he
//             put it on one. Kept by the server, shown to every console of the
//             line with who wrote it and when; its author takes it off, or a
//             ДНЦ of that part of the line.
//   held      written by itself: a train stood before a closed entry signal
//             (`text` is the signal's name, `until` the tick it went on or
//             the signal opened; 0 while it stands).
//   overtime  written by itself: a train ran a stretch longer than the norm
//             of its kind (`seconds` against `norm`; the norms are the line's
//             data, sim::Line::running: where the line gives none there is
//             no such mark).
// Put by a ДНЦ for his part of the line (level 5):
//   possession  a track given for works («окно»), from `tick` to `until`, with
//               his words: a track of a stretch (`where`) or a station's
//               tracks (`station`, `tracks`; none named: the whole station).
//               Ended before its time, `until` is that moment and `planned`
//               the end it had.
//   warning     a speed restriction («предупреждение»): `speed_kmh` on the
//               same places, from `at_mm` to `to_mm` along the line, from
//               `tick` to `until` (0: until it is ended), the reason in
//               `text`.
// Put by a ДСП for his station or by a ДНЦ (level 5):
//   hand        a train's arrival, departure or passing (`event`) at
//               `station` at `tick`, where the automatic one did not come.
// All of them are the graph's: they close no track, change nothing in the
// interlocking and are no part of a recording.
// A mark comes again whole when it changes; `removed`: it is taken off. A
// console asks for a new mark with id 0, to take one off with its id and
// `removed`, to end a possession or a warning now with its id alone. Who may
// is graph_marks.hpp's.
struct GraphMark {
    enum class Kind : std::uint8_t { text, held, overtime, possession, warning, hand };
    std::uint64_t id = 0;
    Kind kind = Kind::text;
    Tick tick = 0;  // the moment it stands at
    Tick until = 0;
    TrainId train = TrainId::none;
    std::string number;                  // the train's, as it was then
    StationId station = StationId::none; // at a station (on `track` when known); none: on a stretch, at_mm
    std::string track;
    std::int64_t at_mm = 0;
    std::string text;
    std::uint32_t seconds = 0;
    std::uint32_t norm = 0;
    Actor from;         // who wrote it (the server: written by itself)
    std::string author; // his name
    Tick written = 0;
    bool removed = false;
    // Level 5: a possession's, a warning's, a hand mark's.
    ObjectRef where;                 // a stretch's track; none: at `station`
    std::vector<std::string> tracks; // the station's tracks
    Tick planned = 0;                // the end it had before it was ended early
    std::int64_t to_mm = 0;
    std::uint32_t speed_kmh = 0;
    GraphEvent::Kind event = GraphEvent::Kind::passed;
    friend bool operator==(const GraphMark&, const GraphMark&) = default;
};
inline constexpr std::size_t graph_mark_text_limit = 200; // characters (code points, not bytes: Russian words take two each) of a text mark's words

// --- The selector (docs: "The selector"): the voice lines of the consoles
//
// Three things. The ДНЦ's channel is one line for his section: a ДСП joins
// it with his own button («В канал ДНЦ»), hears everything on it and speaks
// with the button held; the ДНЦ has one talk button and always speaks into
// the channel, to every ДСП in it. A call only rings at the other end until
// it is answered or dropped: the ДНЦ's «Вызвать» of a station rings at its
// ДСП, his «Циркуляр» at every ДСП of the section at once, and the answer
// only stops the ringing (it does not put the ДСП into the channel; there is
// no talk of the ДНЦ with one station alone). A ДСП's call of a neighbour,
// once answered, is a line of the two of them, heard by nobody else. Every
// talk is push to talk.

struct VoiceParty {
    StationId station = StationId::none; // none: the ДНЦ
    std::uint32_t user = 0;
    std::string name;
    bool bot = false; // the simulator's: nobody answers in words
    friend bool operator==(const VoiceParty&, const VoiceParty&) = default;
};

enum class CallState : std::uint8_t { none, ringing, talking };

// The ДНЦ's channel as one console sees it.
struct VoiceChannel {
    bool exists = false;              // a ДНЦ's section has one
    VoiceParty dnc;                   // who holds it (no user: no ДНЦ on the line)
    std::vector<VoiceParty> members;  // the ДСП in it
    bool joined = false;              // this console is in it (the ДНЦ's own: always)
    std::vector<StationId> ringing;   // the stations the ДНЦ's «Вызвать» rings at now
    bool incoming = false;            // a ДСП's console: the ДНЦ rings here
    bool circular = false;            // that call is his «Циркуляр», to every ДСП at once (its own tone)
    std::vector<VoiceParty> speaking; // who holds the button now
    friend bool operator==(const VoiceChannel&, const VoiceChannel&) = default;
};

// A line between two neighbouring stations, as one of them sees it.
struct VoiceNeighbour {
    StationId station = StationId::none; // the other end
    VoiceParty who;                      // who holds it (no user: ДЦ or nobody)
    CallState call = CallState::none;
    bool incoming = false; // it rings here
    bool speaking = false; // the other end holds the button
    friend bool operator==(const VoiceNeighbour&, const VoiceNeighbour&) = default;
};

struct VoiceState {
    bool available = false; // the server relays voice
    VoiceChannel channel;
    std::vector<VoiceNeighbour> neighbours; // a ДСП's; the ДНЦ has every station on his channel
    friend bool operator==(const VoiceState&, const VoiceState&) = default;
};

struct VoiceAction {
    enum class Kind : std::uint8_t {
        join_channel,
        leave_channel,
        call,     // a ДСП: a neighbour; the ДНЦ: «Вызвать» of one station
        call_all, // the ДНЦ's «Циркуляр»: it rings at every ДСП of his section
        cancel,   // one's own call still ringing (the ДНЦ's with station none: all of them)
        answer,   // station none: the ДНЦ's call (the ringing stops, nothing more)
        decline,  // the same
        hang_up, // a neighbour's line
        talk,    // the button down (on) and up; station none: the channel, else the neighbour's line
    };
    Kind kind = Kind::talk;
    StationId station = StationId::none;
    bool on = true;
};

// A line of the selector's own journal: when, who to whom, what, and for how
// long when it was a talk (the words are not kept: the selector is not recorded).
struct VoiceNote {
    Tick tick = 0;
    std::string who;  // "Липовая → вы"
    std::string text; // "вызов, вы ответили"
    Tick lasted = 0;  // a talk's length; 0: not a talk
};

// --- Documents to a driver (docs: an order, sheet 24; forms ДУ-61, ДУ-50)
//
// An order is one of them: a form's name, its fields with their data and the
// text put together from them. The driver reads it and confirms that he has
// taken it in, with one button.

enum class DocumentStatus : std::uint8_t { sent, delivered, confirmed };

struct Document {
    std::uint64_t id = 0;
    std::string form; // "приказ", "ДУ-61", "ДУ-50"
    std::string title;
    std::vector<std::pair<std::string, std::string>> fields; // a field's name and its data
    std::string text;
    TrainId train = TrainId::none;
    std::string train_number;
    DocumentStatus status = DocumentStatus::sent;
    Tick sent_at = 0;
    Tick delivered_at = 0;
    Tick confirmed_at = 0;
    Actor from;
};

using Message = std::variant<Snapshot, Changes, Digest, Reply, JournalEntry, Clock, Link, PreviewAnswer, GraphEvent, VoiceState, VoiceNote,
                             Document, GraphMark>;

class Session {
public:
    virtual ~Session() = default;

    [[nodiscard]] virtual const Hello& hello() const = 0;
    [[nodiscard]] virtual bool connected() const = 0;

    // A command; the number its Reply will carry (0: not sent, no link).
    virtual std::uint64_t send(CommandBody body, std::string reason = {}, std::uint64_t confirm = 0) = 0;
    // What a route would answer now, nothing changed: a PreviewAnswer comes.
    virtual void preview(std::uint64_t id, const SetRoute& request) = 0;
    // A new Snapshot, please.
    virtual void resync() = 0;
    virtual void voice(const VoiceAction& action) = 0;
    // A document to a train's driver; it comes back with its number and then with each new status.
    virtual void send_document(Document document) = 0;
    // A mark for the graph (its id 0), one ended (its id) or taken off (its id, `removed`); it comes back as a GraphMark.
    virtual void mark(GraphMark mark) = 0;

    // What has come since the last call, in order.
    virtual void poll(std::vector<Message>& out) = 0;
};

// The server's side: the changes of one tick as a message.
[[nodiscard]] Changes make_changes(const State& state, const ChangeLog& log, Tick prev);

// The level of the wire's words a console understands. It says so when it
// asks for the line (wire.hpp, join_text); a console that says nothing is of
// level 1, the programs before rules 7:
//   1  the first nine aspects (red to off), the reasons up to stretch_one_way;
//   2  rules 7: the yellow flashing, the aspects with the lunar white, the
//      reason invitation_wrong_track;
//   3  rules 8: the reason invitation_no_block;
//   4  rules 11: a route instance's `source` (who asked a route of the queue);
//   5  the graph's marks of the ДНЦ and by hand (GraphMark: possession,
//      warning, hand). Not sent to an older console: its graph is without them;
//   6  rules 16: the reason invitation_no_light; compound routes: the station's
//      setting (StationState::compound), a route's `next`, the route a reason is
//      about, the reason compound_off. An older console has the routes of a
//      compound one each by itself, and asks for none;
//   7  rules 18: the three yellows. An older console has two there;
//   8  a train's cars and locomotives for its card (train_papers.hpp), asked for by
//      the console: an older one never asks, nothing of the state is of it. The
//      cargoes' ЕТСНГ codes came into it later and need no level: they stand
//      beside the words, and a program that does not know them reads the words;
//   9  rules 22: the level crossings' states, their directives (CloseCrossing) and
//      reasons. An older console is told which are closed beside its trains, as before;
//   10 rules 25: when a trap switch goes back by itself (SwitchState::return_at);
//   11 rules 27: the semi-automatic block's state (StretchTrackState::block), its
//      signals (SendBlockSignal) and reasons; the cases (case_file.hpp), asked for by
//      the console: an older one never asks, nothing of the state is of them;
//   12 rules 28: the reasons of the flank switches and of the joints that do not
//      clear. An older console has the same said of a switch or a section;
//   13 what the map's author has said (Infrastructure::author, in the line's own
//      file): the reasons of a route he has switched off and of his bans. An older
//      console offers such a route and is refused; a banned signal is blocked there;
//   14 the hump yards: the ДСПГ's seat (Role::hump), a hump signal's lights (SignalState::hump), the hump's state
//      and its reasons; what a hump does beside the interlocking (hump.hpp), sent to its own console. An older
//      console has the hump signal closed and the ДСПГ's routes as the ДСП's.
// To a console of an older level the server writes the nearest of what that
// console knows, in the state, in its changes and in the hash it checks its
// copy against: such a console works as it did, without the new words. (A
// word it does not know would not read there, and it would ask for the state
// again without end.) A new word of the wire raises the level. A server says
// its own in its answer to a seat (Hello::level): of an older one a console
// asks nothing it has no words for.
inline constexpr int console_level = 14;
// The level the state's words are all known from (the aspects of levels 2 and
// 7, a route's source of level 4, the compound routes of level 6, the level
// crossings of level 9, the trap switches' time of level 10, the semi-automatic
// block of level 11, a waiting route's reason of levels 12 and 13, the humps of level 14): a console of it or above gets
// the state, its changes and its hash as they are.
inline constexpr int state_level = 14;
[[nodiscard]] Aspect for_level(int level, Aspect aspect) noexcept;
void for_level(int level, State& state);
void for_level(int level, Changes& changes);
void for_level(int level, std::vector<Reason>& reasons);
[[nodiscard]] Role for_level(int level, Role role) noexcept;
// Has a console of that level the words for this mark?
[[nodiscard]] bool for_level(int level, const GraphMark& mark) noexcept;

// A console's copy of the state, kept by the messages.
struct Mirror {
    std::shared_ptr<const Infrastructure> infra;
    State state;
    bool valid = false;  // a Snapshot has come and nothing was missed since
    Tick seq = 0;        // the last Changes' (or the Snapshot's)
    std::uint64_t mismatches = 0; // digests that did not match (each asked for a resync)

    void apply(const Snapshot& snapshot);
    // False: it does not follow what the mirror has; ask for a resync.
    [[nodiscard]] bool apply(const Changes& changes);
    // False: the copy differs from the server's state; ask for a resync.
    [[nodiscard]] bool check(const Digest& digest);
};

} // namespace openrts::signalling
