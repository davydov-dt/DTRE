// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The group signals of a line (GroupSignal, infrastructure.hpp; docs/native-signalling-implementation.md, "Group
// signals"): one mast in a throat for several tracks that have none of their own that way. By one rule:
//
//  - a walk back from the mast, against its trains, over the switches behind it, until a track of the station, the
//    border, a dead end or a signal of the same sort for the same way;
//  - the tracks it comes to with no such signal are the mast's: of the same sort for a shunting route is any signal a
//    shunting route starts from, for a train one an exit or a route signal;
//  - two such tracks and more make a group signal.
//
// The rule alone does not say that the map's author meant one: a depot, a works, a port with no signals at its tracks
// looks the same (199 masts on eleven maps, three of them known to be group signals). So openRTS's file of the route
// names the masts (route_corrections.hpp, `group_signals`), and the rule finds their ways; what it finds that nobody
// has named is only a list (openrts-signalling --groups).
//
//   group_signals: { "<station>": ["<signal>", …] }                    its tracks as the rule finds them
//   group_signals: { "<station>": { "<signal>": ["<track>", …] } }     ... only these of them

#include <openrts/core/json5.hpp>
#include <openrts/signalling/infrastructure.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace openrts::signalling {

// By station: its masts, each with its tracks' numbers; none named: all the rule finds.
using GroupFile = std::map<std::string, std::map<std::string, std::vector<std::string>>>;
// `group_signals` of the file read; what is wrong with it is said in `error`.
[[nodiscard]] bool parse_group_signals(const core::json5::Value& value, GroupFile& out, std::string& error);

// Every mast the rule finds, by the signals' order: whatever the file says.
[[nodiscard]] std::vector<GroupSignal> find_group_signals(const Infrastructure& in);
[[nodiscard]] std::optional<GroupSignal> find_group_signal(const Infrastructure& in, SignalId signal);
// Those the file names; what it names and the line has not is said in `notes`, one line each.
[[nodiscard]] std::vector<GroupSignal> derive_group_signals(const GroupFile& file, const Infrastructure& in, std::vector<std::string>* notes = nullptr);

// What the map's author says of one mast (signalling.json5, AuthorEdits::Group), over the file of the route: it is one,
// or with these tracks alone, or it is none. False: the rule finds no such tracks of it.
[[nodiscard]] bool edit_group(std::vector<GroupSignal>& groups, const Infrastructure& in, SignalId signal, bool on, const std::vector<std::string>& tracks);

// The way the train runs over an edge of a group signal's way, by its place in the path (as Route::dir_at).
[[nodiscard]] int dir_over(const Infrastructure& in, const GroupSignal::Way& way, std::size_t place);

} // namespace openrts::signalling
