// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The canonical form of the interlocking's state and commands
// (docs/signalling-recordings.md): JSON5 with the objects named by their keys
// and written in the infrastructure's order, only the fields that differ
// from a fresh state, whole numbers only. No addresses, no container order,
// no clock, nothing of the interface. Two states that are the same give the
// same text byte for byte, however they were reached; a snapshot is this
// text, and a state's hash is the hash of it.

#include <openrts/core/json5.hpp>
#include <openrts/signalling/commands.hpp>
#include <openrts/signalling/routes.hpp>
#include <openrts/signalling/state.hpp>
#include <openrts/signalling/world.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::signalling {

// The format of snapshots and recordings, and the version of the model's
// rules: a change of the rules that changes what a recording ends in gets a
// new number, and the recordings kept as tests are blessed again on purpose.
// Rules 2 (2026-12-18): a train makes its timetable's stop on the receiving
// track only (rules 1: on the first section of the station that is a track
// by its kind, which the one behind an entry signal is too).
// Rules 3 (2026-12-18): a route asked again while its instance waits in the
// queue is refused (rules 1 and 2 put it into the queue a second time).
// Rules 4 (2026-12-18): a shunting train goes only where a shunting route
// leads it and never past the station's boundary (rules 1 to 3: past a
// lunar white signal it ran on until a signal that faced it, out onto the
// stretch where the route's end had none).
// Rules 5 (2026-12-18): toward a stretch a shunting route ends behind the
// shunting signal of the throat's boundary and is asked for by that signal;
// the section before the entry signal is no route's end, and where no such
// signal stands there is no route (rules 1 to 4: a shunting route was set
// to that section itself, a signal there or not).
// Rules 6 (2026-12-18): a shunting train at the end of its route stands
// with its whole length in the route's last section where it fits there,
// up to 2 m from the joint ahead (rules 1 to 5: always 15 m before that
// joint, so behind a signal with a short section its tail stayed before
// the signal and no route from it could be set).
// Rules 7 (2026-12-18), the aspects by РУ-56-2018 (the pages are the
// document's): a departure onto the wrong track, run by the cab signal,
// shows the lunar white beside its yellow or green (3.2.4, p. 7; pp. 14, 21);
// an exit signal of a side track shows one yellow or the green also over a
// switch's minus (pp. 13, 21; rules 1 to 6: two yellows); a signal whose
// next one is open with two yellows shows the yellow flashing (an entry
// signal and the block signal before an entry signal, p. 13; rules 1 to 6:
// the green); no invitation for a departure onto the wrong track (3.2.4,
// p. 7; 9.2, p. 11). And the simulator's shunting move that ends its way
// behind a shunting signal facing back stands right behind that signal, its
// tail 3 m past the joint (rules 6: 15 m before the section's far joint);
// held («Стоять») across that signal it first pulls its tail clear (before:
// it stood at once, its tail before the signal, and no route from the
// signal could be set).
// 8 (2026-12-19): an exit signal's invitation is given only onto a
// double-track stretch with an automatic block, with masts or by the cab
// signal alone (РУ-56-2018, 9.2, p. 11); onto a single track or a stretch
// with no block's border between the stations it is refused (rules 7: asked
// anywhere but onto the wrong track).
// 9 (2026-12-19): a shunting route locks its last section too, the track
// or the place behind a shunting signal it leads to, when that section is
// free, and lets it go when the move has left the throat for it or the
// route is cancelled (rules 8: only the throat was locked, the section the
// move was sent onto never).
// 10 (2026-12-19): it locks that section when it is occupied too (a move
// sent onto an occupied track): let go the same way, the section staying
// occupied (rules 9: an occupied one was left unlocked). And a departure
// route is not locked while the first block section past its exit signal
// is occupied: refused, or kept in the queue of the «Игровые» rules (rules
// 9: locked, its signal closed until the block section was free).
// Rules 11 (2026-12-19): a route asked from a console (a ДСП's, a ДНЦ's)
// that cannot be locked at once is refused with its reason under both sets
// of rules; the queue is left to the commands nobody gives by hand: the
// server's own (its trains' ways, a player's from his map, a mod's, its
// console's), a station's automation and auto working, and «Выезд за
// входной» waiting for its consents (rules 1 to 10: under the «Игровые»
// rules a console's route waited in the queue too, and under the
// «Профессиональные» ones the server's was refused).
// Rules 12 (2026-12-19): the trainer's trains have cars. A train stands 10 m
// before another train or cars standing on its way (rules 1 to 11: it ran
// through them, the model had no bodies); cars can be left standing and
// coupled to (format 2 of the recordings and snapshots: the actions
// `uncouple` and `couple`, a train's `cars`). The interlocking's own rules
// are those of 11.
//
// Format 3 (2026-12-19), the rules still 12: a scenario may run its trains as
// trains (`dynamics`: each by its own strength, the line's speed limits and
// grades: sim/simulator.cpp, timetables/running.hpp) and give them their
// timetable's times (a stop's `arrive`, `depart`, `pass`, `end`). A scenario
// without `dynamics`, as every one before, moves its trains as rules 12 did,
// so the rules' version stands: no recording made before changes its end.
// Rules 13 (2026-12-20): a station's automation receives a train coming by
// the wrong track of a stretch (at an entry signal НД, ЧД) as soon as the
// train is on any block of that track running its way, or its departure
// onto the track is set at the other end (rules 1 to 12: only once it was in
// the signal's approach, its last two blocks); its own departure by auto
// working onto that track, no train come to it, gives way to such a train,
// and it sets no departure onto a track a train comes in by.
// Rules 14 (2026-12-20, the developer's decision): the automation asks for a
// stretch's track the other way only for a train of its station waiting to
// depart onto it (rules 1 to 13: back to its normal way as soon as it was
// free, a train or none); never while a request stands; a person's change of
// the direction stands 5 minutes or until a train has gone over the track,
// his refusal 5 minutes (rules 11 to 13: a minute); on a track both ways run
// on, the train that has waited longer goes first once it is free.
// Rules 15 (2026-12-25), the simulator's shunting moves: one that stands
// right behind the shunting signal facing back (rules 7) runs on for the
// shunting move coming in after it, as far as that one needs to stand behind
// the signal too and the section has room (rules 7 to 14: it stayed, and the
// second stood across the signal); and a driver's order («Проехать N ваг. и
// встать») runs it on past that place, to the way's own end (rules 7 to 14:
// the order stood and nothing moved).
// Rules 15 too, the interlocking: a route a train has used is hostile to a
// route onto the same track from the other end while it holds that track;
// the track taken out of it by the artificial release, it no longer is,
// whatever of its throat is still locked (rules 1 to 14: for as long as one
// section of it was). And the artificial release of a section no train has
// come to yet closes the route's signal at once (rules 1 to 14: it stayed
// open over an unlocked section), and what is left of the route may be
// cancelled (rules 1 to 14: refused as in use when the section was its first).
// Rules 16 (2026-12-25): the invitation is asked only at a signal whose mast
// has a lunar-white lens (infrastructure.hpp, invitation_light); at one
// without it (an additional entry signal's yellow, red, yellow) the command
// is refused with the reason invitation_no_light (rules 1 to 15: its route
// was locked and the light counted as lit, though the mast had none to
// light). A recording with an invitation at such a signal ends differently.
// Also of rules 16 (2026-12-26): a shunting move that turned back at a signal
// facing it on its route and has left by that signal lets the rest of the
// route go (rules 1 to 15: it stayed locked until released artificially).
// Rules 17 (2026-12-26): a route its train has used holds the sections and
// switches it still has locked and no longer its signal: another route may be
// set from the signal once what it runs over is free (rules 1 to 16: refused
// as already set until the last section of the used one was released, so a
// train standing short of its track's end kept its entry signal shut for the
// other tracks). The same for a route being cancelled: the next one from its
// signal waits for its sections, in the queue where there is one.
// Rules 18 (2026-12-26): a reception onto a part of a track, up to the signal
// that divides it, shows three yellows while that signal is closed, over a
// switch's minus or straight (rules 1 to 17: two yellows, or one straight),
// and the signal before it the yellow flashing. Only where the route's
// database marks the way so and the signal at its end is a route signal
// (infrastructure.hpp, Infrastructure::three_yellows): a line without such
// marks, the made-up one among them, ends as before.
// Rules 19 (2026-12-27): a signal opens with the lights its mast has. With two
// yellows and no green: two yellows, the upper one flashing with the next
// signal open, over a minus or straight, from a side track too (rules 1 to 18:
// the green or one yellow, so a console lit nothing or half of it while the
// game's own signal showed two yellows); with a green and no yellow: the green;
// with one yellow and no green: the yellow, flashing with the next signal open,
// or for a departure with the lunar white where the mast has it for the wrong
// track. A mast
// with a green and a yellow, or with its lenses not written (the made-up line's
// are whole), shows what it did.
// Rules 20 (2026-12-27): a stretch's block ends where the game's own does, at a
// head of SIGFN_NORMAL facing the train (rules 1 to 19: at every joint of the
// stretch, a switch's or a barrier signal's too). A departure waits for the
// whole block, and the signals look past the places where none ends
// (Infrastructure::through), which show nothing. A line without the route's
// sigcfg, the made-up one among them, has no such places and ends as before.
// Rules 21 (2026-12-28): a train route leads up to a signal that stands right
// behind a switch too, that switch's section let go when the train has left it
// (rules 1 to 20: no route, so nothing past the signal could be reached from
// before it); a green and red mast that lets trains onto a depot's dead-end track
// shows its green for a shunting route onto that track, its own or one that comes
// past it (Signal::inward; rules 1 to 20: the white it has not, for its own only);
// and a shunting route leads onto a way to a works or a depot, a border of two
// places with no entry signal, whether a signal there brings the move back or not.
// A shunting route that begins on a throat's part with no switch (Section::plain, on real routes only)
// needs the switch's section behind it free too.
// Rules 22 (2026-12-28): the level crossings (road_crossings.cpp). A stretch's
// closes by itself with a train on the block before it; a station's by the ДСП's
// directives and with a route over it, whose signal waits a minute, till the
// crossing is closed, where a train stands before it already (rules 1 to 21: the
// interlocking knew of none). A line without them, the made-up one, ends as before.
// Rules 23 (2026-12-29): a route runs over the point of a wye or a loop where the odd
// direction turns (Node::turns), its way called the other one from there (rules 1 to 22:
// no route passed it, so one side of the switch by it was shut to all of them). A track a
// signal could then lead onto from both its ends is led onto from the nearer one. A line
// with no such point, the made-up one among them, ends as before.
// Rules 24 (2026-12-29): the tracks of a works past a station's access cut are a block of no stretch
// (Section::access), its switches none of the interlocking's; trains and shunting moves go out onto it (rules 1 to 23:
// a station of its own, or false tracks of a stretch to the line's end). A line with none, the made-up one among them,
// ends as before.
// Rules 25 (2026-12-29): the trap switches (Switch::trap): the normal position into the dead end, no route there, back to
// it by themselves (rules 1 to 24: switches like any other). A line with none, the made-up one among them, ends as before.
// Rules 26 (2026-12-31): a depot's place after a hyphen is its station's park, and a station ends at its author's marker
// of an access track; receptions over switches behind a signal that faces them, as the route's database has them. A
// line with none, the made-up one among them, ends as before.
// Rules 27 (2026-12-31): the semi-automatic block (state.hpp, LineBlock): a departure by the neighbour's consent, one
// train between the stations, the stretch closed until its arrival is given; its distant signals burn both ways (rules 1
// to 26: a stretch like one with an automatic block, its direction changed by a consent). A line with none, the made-up
// one among them, ends as before.
inline constexpr int format_version = 3;
// Rules 28 (2026-12-31): a trap switch of a track that joins a route's way is the route's flank one: thrown into its
// dead end with it, kept there while the route's section it protects is locked, and a route or a directive that needs it
// otherwise is refused (flanks.hpp; rules 27: only the other switch of a crossover was). And past a joint with a signal
// that stands nearer to a switch than its two ways are clear of one another (Infrastructure::tight) nothing may stand
// when a route is set by the switch's other way. A line with neither, the made-up one among them, ends as before.
inline constexpr int rules_version = 28;

[[nodiscard]] core::json5::Value state_value(const State& state, const Infrastructure& infra);
// Empty on success, else what is wrong.
[[nodiscard]] std::string state_from(const core::json5::Value& value, const Infrastructure& infra, State& state);

// The infrastructure as a value for a console that has no files to build it from (a real
// route's line, sim/line.hpp): everything but the routes and the links found with them, and
// the search's limits they are found by again where it is read.
[[nodiscard]] core::json5::Value infrastructure_value(const Infrastructure& infra, const RouteSearch& search);
// Reads it, finds the routes and finishes it (its hash is then the sender's, or the two
// programs differ). The error; empty when `out` is the infrastructure.
[[nodiscard]] std::string infrastructure_from(const core::json5::Value& value, std::shared_ptr<Infrastructure>& out);
// The same with its routes and the links found with them (a test made of a case, signal_test.hpp): it is read again as
// it stands, whatever way a later program derives a station and finds its routes.
[[nodiscard]] core::json5::Value infrastructure_whole_value(const Infrastructure& infra);
[[nodiscard]] std::string infrastructure_whole_from(const core::json5::Value& value, std::shared_ptr<Infrastructure>& out);

// The text of a canonical value: one object a line where objects hold objects.
[[nodiscard]] std::string canonical_text(const core::json5::Value& value);
// xxh3-128 of a text, 32 hex digits.
[[nodiscard]] std::string hash_text(std::string_view text);
[[nodiscard]] std::string state_hash(const State& state, const Infrastructure& infra);
// The lines of two canonical texts that differ: "- " what was, "+ " what is.
[[nodiscard]] std::vector<std::string> text_difference(const std::string& before, const std::string& after, std::size_t limit = 40);

// A command as a recording's line holds it: its objects by key.
[[nodiscard]] core::json5::Value command_value(const Command& command, const Infrastructure& infra);
[[nodiscard]] std::string command_from(const core::json5::Value& value, const Infrastructure& infra, Command& command);

[[nodiscard]] core::json5::Value settings_value(const Settings& settings);
[[nodiscard]] std::string settings_from(const core::json5::Value& value, Settings& settings);

// Pieces the simulator's own canonical form is written with.
namespace canon {
[[nodiscard]] core::json5::Value number(double value);
[[nodiscard]] core::json5::Value text(std::string value);
[[nodiscard]] core::json5::Value boolean(bool value);
[[nodiscard]] core::json5::Value object();
[[nodiscard]] core::json5::Value array();
[[nodiscard]] core::json5::Value hex(std::uint64_t value); // a 64-bit number as a string
[[nodiscard]] bool read_hex(const core::json5::Value* value, std::uint64_t& out);
void put(core::json5::Value& object, std::string_view key, core::json5::Value value);
[[nodiscard]] std::int64_t integer(const core::json5::Value* value, std::int64_t fallback = 0);
[[nodiscard]] std::string string(const core::json5::Value* value, std::string_view fallback = {});
[[nodiscard]] bool flag(const core::json5::Value* value, bool fallback = false);
} // namespace canon

} // namespace openrts::signalling
