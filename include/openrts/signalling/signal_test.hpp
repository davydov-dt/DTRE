// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A test made of a case (docs/signalling-recordings.md, "A test made of a
// case"): one signal at one moment, what it has to show there and on what
// grounds. It is made once the case has been looked into, by a developer;
// the grounds are a rule's place in the instruction or a railwayman's
// answer, and without them no test is made: it would keep somebody's opinion.
//
// The test carries its own piece of the line: the signal's station with its
// routes and the stretches beside it, cut out of the whole, and what came to
// that piece up to the moment. Nothing of the map is asked for when it is
// run, so a station derived another way later does not touch it. And it
// checks what was decided alone, that one signal: the rest of the state may
// change with the rules.

#include <openrts/signalling/history.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace openrts::signalling {

inline constexpr int signal_test_format = 1;

struct SignalTest {
    std::string made;   // the day
    std::string route;  // the route's folder; empty: the made-up line
    std::string from;   // the case's file
    std::string words;  // what was said of it
    std::string signal; // its key
    std::string station, name;
    Tick tick = 0;
    std::string time; // the line's clock then
    Aspect expected = Aspect::red;
    std::string grounds;
    Aspect shown = Aspect::red; // by openRTS when the test was made
    int rules = 0;              // ... its rules
    std::string game;           // by the route's own signal (lights_key); empty: not written down
    HistoryRecord history;      // of the piece of the line alone (history.infra), it ends at that moment
};

// A piece of a line: the signal's station (a stretch's signal: its stretch) and what lies within `reach` steps of it,
// a station and a stretch each being one. The stations beyond are there by their names alone.
[[nodiscard]] std::shared_ptr<const Infrastructure> piece_of(const Infrastructure& infra, SignalId signal, int reach);

// Fills signal, station, name, tick, time, shown, rules, game and history of a test; expected and grounds are to be in
// it already. The piece is as small as shows the same signal through all of the record up to `tick`; it is played as
// often as it takes, seconds on a big line. `reach`: of the first piece tried. The error; empty when it is made.
[[nodiscard]] std::string make_signal_test(const HistoryRecord& record, SignalId signal, Tick tick, SignalTest& test, int reach = 1);

[[nodiscard]] std::string write_signal_test(const SignalTest& test);
[[nodiscard]] bool is_signal_test(std::string_view text);
[[nodiscard]] std::string read_signal_test(std::string_view text, SignalTest& out);

// What openRTS shows there now.
[[nodiscard]] Aspect run_signal_test(const SignalTest& test);

} // namespace openrts::signalling
