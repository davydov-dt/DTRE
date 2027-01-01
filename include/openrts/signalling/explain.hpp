// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Why a signal shows what it shows (docs/native-signalling-implementation.md, "Why a signal shows what it shows"):
// every condition its opening hangs on, met or not, with what each is about, and the rule of the aspect table its
// lights are by. The conditions come from the very walk the interlocking decides by (signalling/src/conditions.hpp):
// a signal is open if and only if every one of them is met.
//
// Worked out when somebody asks, by the infrastructure and the state alone: a console with a server of any age has
// both. What the state does not hold is told as not seen, never guessed.

#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/history.hpp>
#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/reasons.hpp>
#include <openrts/signalling/state.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace openrts::signalling {

enum class Verdict : std::uint8_t {
    met,
    unmet,
    unseen, // a console's state does not say
    note,   // no condition: what is so
};

// What a condition is about when it is more than a reason of the interlocking (Reason).
enum class Matter : std::uint8_t {
    reason,     // its reason says it
    locking,    // the route is locked, its switches still go
    passed,     // a train has come by the signal onto its route
    cancelling, // the route is being cancelled
    reopening,  // closed by a lost condition: opens again by a command alone
    next_first, // a compound route: the signal of the route after it opens first
    invitation, // the route is set by the invitation signal: the signal itself stays closed
    depot,      // a signal onto a depot's track: a shunting route leads past it
    no_block,   // a block signal no block of a stretch begins at
    red_moved,  // the next signal's red lamp has burnt out: its red is shown here
    table,      // the aspect table keeps it closed by a rule of its own
};

struct Condition {
    Verdict verdict = Verdict::met;
    Matter matter = Matter::reason;
    Reason reason; // its code, what it is about, what stands in the way
    friend bool operator==(const Condition&, const Condition&) = default;
};

// A line of an explanation, in the interface's words: a condition, or several that are met together.
enum class WhyPart : std::uint8_t { route, queue, switches, sections, conflicts, stretch, block, crossings, bans, lamps, next, rule };
struct WhyLine {
    Verdict verdict = Verdict::note;
    WhyPart part = WhyPart::route;
    std::string text;
    ObjectRef object; // to be shown on the diagram; none: nothing to show
};

struct Explanation {
    SignalId signal = SignalId::none;
    Aspect shown = Aspect::red;
    bool open = false; // it lets a train, or a move, past (an invitation does not count)
    std::vector<Condition> conditions; // all met: open; closed: one at least is not
    // Of a route from it that waits in the queue: every condition it is to be locked by.
    std::vector<Condition> queue;
    std::string rule, mast; // the names in the aspect table; empty: not known here
    // The words, where they were asked for.
    std::string summary; // «Закрыт: секция 9СП занята (поезд 2001)»
    std::vector<WhyLine> lines;

    [[nodiscard]] bool all_met() const;
    [[nodiscard]] const Condition* first_unmet() const;
};

struct ExplainHow {
    const AspectTable* table = nullptr; // the signals show by it; null: the one built in
    bool words = true;                  // false: the conditions alone
};
// By a state (a console's, a recording's). World::explain knows the tick's field and its own table besides.
[[nodiscard]] Explanation explain(const Infrastructure& in, const State& state, SignalId signal, const ExplainHow& how = {});

// The name of a line's part: «Стрелки», «Первый блок-участок».
[[nodiscard]] const char* part_text(WhyPart part);
// The whole of it as text, a line each, with «да», «нет», «?» before a condition: for a command's answer.
[[nodiscard]] std::string explain_text(const Explanation& explanation);

// What is known of a signal the route's own script lights (GameSignal): the way by the switches, the block, the next
// signal, who holds it. The first line is the summary; the script's own thoughts are not known and not guessed.
struct GameExplanation {
    std::string summary;
    std::vector<WhyLine> lines;
};
[[nodiscard]] GameExplanation explain(const GameSignal& game);
[[nodiscard]] std::string explain_text(const GameExplanation& explanation);
// Its state in the route's own words (0 stop … 7 clear).
[[nodiscard]] const char* game_aspect_text(std::uint8_t aspect);

} // namespace openrts::signalling
