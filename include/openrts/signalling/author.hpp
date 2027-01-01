// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The signalling as the map's author sees it (docs/native-signalling-implementation.md, "The map's author"): the stations
// of a line with their routes counted, and the questions openRTS has to him, a line each: where it found something it
// cannot tell by the track and the signals alone, what it takes it for, and the answers to choose from. No question stops
// anything: the line is built as openRTS takes it, and an answer is kept as an edit of the map's signalling.json5
// (signalling_file.hpp, AuthorEdits) or is a change of the map itself (a signal's letter, a track's label), which the map
// editor makes.
//
// The words of the interlocking («секция», «враждебность») are not used here.

#include <openrts/signalling/route_line.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace openrts::signalling {

// What an answer does.
struct Answer {
    enum class Kind : std::uint8_t {
        letter,       // the signal gets a letter (`text`): the map's own data
        number,       // the track gets a number (`text`): a label on the map
        function,     // the signal is for this (`function`; none: for nothing)
        block,        // the stretch's block (`block`)
        one_way,      // its tracks run one way each (`on`), or either
        keep_edit,    // the author's edit stands, over what openRTS derives now
        drop_edit,    // it goes: what openRTS derives counts
        leave,        // as it is; not asked again
    };
    Kind kind = Kind::leave;
    std::string text;
    std::optional<SignalKind> function;
    BlockType block = BlockType::ab3;
    bool on = false;
    friend bool operator==(const Answer&, const Answer&) = default;
};
[[nodiscard]] std::string answer_text(const Answer& answer); // on its button, in the interface's language
[[nodiscard]] std::string function_text(std::optional<SignalKind> function); // «выходной»
[[nodiscard]] std::string block_text(BlockType block);                       // «автоблокировка, три огня»

struct Question {
    enum class Kind : std::uint8_t {
        // The map has changed under an edit of the author's.
        function_conflict, signal_gone, block_conflict, one_way_conflict, stretch_gone, route_gone, route_conflict, track_gone, track_conflict, ban_gone,
        station_no_tracks, // a station by its platforms, none of whose tracks has a number: it is not interlocked
        signal_unnamed,   // a mast with no letter
        signal_unknown,   // a letter openRTS cannot read a purpose from
        signal_nowhere,   // no route leads from it
        track_unnumbered, // trains are received onto a track with no number
        border_open,      // the station ends with no entry signal
        block_unknown,    // nothing on the stretch says how its trains are kept apart
        one_way,          // its masts stand one way on each track
        routes_left_out,  // more ways between two signals than are kept
    };
    Kind kind = Kind::signal_unnamed;
    std::string key;   // for AuthorEdits::hidden_doubts: the same on every build of the same map
    std::string place; // the station's name, or the stretch's
    StationId station = StationId::none; // whose list it is in; a stretch's: none
    StretchId stretch = StretchId::none;
    std::string name;  // the signal's letter, the track's name; may be empty
    std::int32_t signal = -1;        // RouteTrack::signals
    std::optional<SignalKey> object; // the signal's
    // Where: a TDB vector node and metres along it; 0: nowhere.
    std::uint32_t node = 0;
    double offset = 0.0;
    double length = 0.0;             // a track's
    std::size_t count = 0;           // the routes left out
    std::optional<SignalKind> set, was, now; // a conflict's: what the author set, over what, what openRTS derives now
    std::int32_t problem = -1;       // of a route, a track, a ban: AuthorReport::problems
    std::vector<Answer> answers;     // the first is the one proposed
    [[nodiscard]] bool conflict() const noexcept { return kind <= Kind::ban_gone; }
};
[[nodiscard]] const char* question_word(Question::Kind kind); // "signal_unnamed", for the keys and the MCP
// `line`: null where none could be built (RouteLineResult::questions).
[[nodiscard]] std::string question_text(const Question& question, const RouteLine* line);
[[nodiscard]] inline std::string question_text(const Question& question, const RouteLine& line) { return question_text(question, &line); }

// Of the stations none of whose tracks has a number (`binding`: null, of all of them): a platform's track each, the number
// proposed the platform's own where that is one. They are among questions(); alone where a whole map has no numbered track
// and no line comes of it.
[[nodiscard]] std::vector<Question> trackless_stations(const RouteTrack& track, const RouteStations& stations, const RouteBinding* binding);
// Every question of the line but the hidden ones, station by station along the line, each station's conflicts first.
// `hidden`: how many are hidden.
[[nodiscard]] std::vector<Question> questions(const RouteLine& line, const AuthorEdits& edits, std::size_t* hidden = nullptr);
// The answer put into the edits. False: it is not theirs to keep (a letter, a number: the map's own data).
bool take_answer(AuthorEdits& edits, const Question& question, const Answer& answer, const RouteLine& line);

struct StationSummary {
    StationId id = StationId::none; // none: a place with no track
    std::string name;
    std::size_t receptions = 0, departures = 0, shunting = 0;
    std::size_t left_out = 0;  // routes found and not kept
    std::size_t questions = 0;
    [[nodiscard]] std::size_t routes() const noexcept { return receptions + departures + shunting; }
};
// Along the line.
[[nodiscard]] std::vector<StationSummary> station_summaries(const RouteLine& line, const std::vector<Question>& questions);

// What of the author's edits is not taken on this map, a line each, for the ones who run it (a server's journal).
[[nodiscard]] std::vector<std::string> author_notes(const RouteLine& line);

// The designation, its origin: for a signal's fields in the map editor.
struct SignalNature {
    std::int32_t signal = -1;          // RouteTrack::signals
    SignalId id = SignalId::none;      // in the interlocking; none: left out of it
    std::string letter;
    std::optional<SignalKind> function, derived;
    bool by_hand = false, conflict = false;
    StationId station = StationId::none;
    StretchId stretch = StretchId::none;
    std::vector<std::string> group;       // a group signal: the tracks its trains leave; none: it is not one
    std::vector<std::string> group_found; // ... and those the rule finds for it (group_signals.hpp), one or not
};
[[nodiscard]] std::optional<SignalNature> signal_nature(const RouteLine& line, const SignalKey& key);

// An edit of the author's set, or taken off (none): what openRTS derives is written beside it.
void set_function(AuthorEdits& edits, const SignalKey& key, std::optional<SignalKind> derived, const std::optional<std::vector<SignalKind>>& functions);
void set_group(AuthorEdits& edits, const SignalKey& key, const std::optional<AuthorEdits::Group>& group);
void set_block(AuthorEdits& edits, const RouteLine& line, StretchId stretch, std::optional<BlockType> block);
void set_one_way(AuthorEdits& edits, const RouteLine& line, StretchId stretch, std::optional<bool> one_way);
// ... of a route and of a station's track. A speed, a yes and no that are what openRTS derives are no edit.
void set_enabled(AuthorEdits& edits, const Infrastructure& in, RouteId route, bool on);
void set_speed(AuthorEdits& edits, const Infrastructure& in, RouteId route, std::optional<int> speed);
// A flank switch of his own, or one found that is none.
enum class FlankEdit : std::uint8_t { add_plus, add_minus, remove, as_found };
void set_flank(AuthorEdits& edits, const Infrastructure& in, RouteId route, SwitchId sw, FlankEdit to);
void set_coded(AuthorEdits& edits, const Infrastructure& in, SectionId track, std::optional<bool> coded, bool side_tracks = false);
void set_use(AuthorEdits& edits, const Infrastructure& in, SectionId track, std::uint8_t use); // bits of AuthorRules::Use; 0: he does not say
// All of the route's, of the track's, taken off.
void clear_route(AuthorEdits& edits, const Infrastructure& in, RouteId route);
// His edit of the route, whatever name it has in the file; null: none.
[[nodiscard]] const AuthorEdits::Route* route_edit(const AuthorEdits& edits, const Infrastructure& in, RouteId route);
[[nodiscard]] const AuthorEdits::Track* track_edit(const AuthorEdits& edits, const Infrastructure& in, SectionId track);
// A ban of his made of what the line has.
[[nodiscard]] AuthorEdits::Ban ban_edit(const Infrastructure& in, const AuthorRules::Ban& ban);

// Why the two routes cannot be set at once by the track alone (stand_together), the first reason: "both go over 9СП",
// "switch 11 lies the other way". Empty: they can.
[[nodiscard]] std::string apart_text(const Infrastructure& in, RouteId route, RouteId other);
// The flank switches openRTS does not take by itself and offers for a route (flanks.hpp).
struct FlankOffer {
    SwitchId sw = SwitchId::none;
    bool minus = false;
    std::size_t lost = 0; // the station's routes that can be set together with it now, and could not
};
[[nodiscard]] std::vector<FlankOffer> flank_offers(const Infrastructure& in, RouteId route);

// All he has set by hand, a line each: a signal, a stretch, a route, a track, a ban.
struct HandEdit {
    enum class Kind : std::uint8_t { signal, stretch, route, track, ban };
    Kind kind = Kind::signal;
    std::string key;   // in AuthorEdits: "-4539,14592#10957", "А — Б", "А:Н-3П", "А:3"; a ban's: its number
    std::string place; // the station, the stretch
    std::string name;  // "Н", "Н → 3П", "3"; a stretch's: none
    std::string text;  // "off", "25 km/h", …
    StationId station = StationId::none;
    RouteId route = RouteId::none;
    SectionId section = SectionId::none;
    std::uint32_t node = 0; // where: as Question has it
    double offset = 0.0;
    bool taken = true; // false: the map has changed under it, a question asks of it
};
[[nodiscard]] std::size_t edits_count(const AuthorEdits& edits);
// By their kinds, then along the line. `line`: null while there is none.
[[nodiscard]] std::vector<HandEdit> hand_edits(const RouteLine* line, const AuthorEdits& edits);
bool drop_edit(AuthorEdits& edits, const HandEdit& edit);
// "freight, passenger"
[[nodiscard]] std::string use_text(std::uint8_t use);

} // namespace openrts::signalling
