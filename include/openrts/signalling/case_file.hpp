// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A case (docs/signalling-recordings.md, "The case's file"): somebody at a
// console or in a cab says a signal shows a wrong light, and the server
// writes down what there is to know of it: the last minutes of the line
// (history.hpp), what both signallings showed at that signal and what each
// went by, the words of who said it. It carries neither a name nor an
// address nor the chat; the trains' numbers stay.
//
// The same texts go between a console and the server (wire::Type::papers,
// `what` begins with "case_"; from console_level 11): a report, the cases the
// server has, one of them, the history as it is now.

#include <openrts/core/json5.hpp>
#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/history.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::signalling {

inline constexpr int case_format = 1;
inline constexpr std::size_t case_words_limit = 200; // characters (code points) of the words

// What a list says of a case, and the first thing in its file.
struct CaseHead {
    std::string made;    // the server's date and time, "2026-12-31 14:02:11"
    std::string time;    // the line's clock at that moment
    Tick tick = 0;       // ... and its tick
    std::string route;   // the route's folder
    std::string infra;   // the line's hash
    std::string roads;   // ... which leaves its level crossings out: theirs (roads_hash)
    std::string corrections; // of the route's file of corrections, its hash; empty: it has none
    std::string program; // of the server
    int rules = 0;
    std::string from;    // who said it: "console", "player", "server"; no more of him than that
    std::string signal;  // its key; empty: of no signal (the line's history alone)
    std::string station, name;
    std::string words;   // what is wrong, as he put it
    std::string expected; // what he expected there: an aspect's key; empty: not said
    std::string game, native; // what the route's signal showed (lights_key) and openRTS's (an aspect's key)
    // Of a list:
    std::string file;
    std::uint64_t bytes = 0;
    friend bool operator==(const CaseHead&, const CaseHead&) = default;
};

struct SignalCase {
    CaseHead head;
    core::json5::Value card; // both sides at that moment, as the comparison's journal has them; nothing: of no signal
    HistoryRecord history;
};

[[nodiscard]] std::string write_case(const SignalCase& one);
// A case's text is what this file is.
[[nodiscard]] bool is_case(std::string_view text);
// A snapshot a server wrote: of the interlocking alone, no trainer runs on from it.
[[nodiscard]] std::string world_snapshot(const World& world, std::int64_t start_s);
[[nodiscard]] bool is_world_snapshot(std::string_view text);
// The head alone: read from the text's beginning, whatever line it is of. The error; empty when read.
[[nodiscard]] std::string read_case_head(std::string_view text, CaseHead& out);
// Whole, on its line (its infrastructure's hash is the head's).
[[nodiscard]] std::string read_case(std::string_view text, std::shared_ptr<const Infrastructure> infra, SignalCase& out);

// Of what line a file is that can be looked at (a case, a snapshot a server or a trainer wrote): the line's hash,
// and the route where the file says it. The error; empty when read.
[[nodiscard]] std::string looked_at_line(std::string_view text, std::string& infra, std::string& route);
// ... and it, on its line. A snapshot is a history of one moment, its case of no signal.
[[nodiscard]] std::string read_looked_at(std::string_view text, std::shared_ptr<const Infrastructure> infra, SignalCase& out);

// Of a line's level crossings, which its own hash has nothing of; empty: it has none.
[[nodiscard]] std::string roads_hash(const Infrastructure& infra);

// The words as they are kept: one line, no control characters, case_words_limit of them at most.
[[nodiscard]] std::string case_words(std::string_view words);

// The aspects one may expect, in the order they are offered; and an aspect by its key (aspect_key, "two_yellow").
[[nodiscard]] const std::vector<Aspect>& case_aspects();
[[nodiscard]] std::optional<Aspect> aspect_from(std::string_view key);
// "one yellow", "closed": in the interface's language.
[[nodiscard]] std::string aspect_text(Aspect aspect);

// --- Between a console and the server

struct CaseAsk {
    enum class What : std::uint8_t {
        report,  // write one down: signal, words, expected
        list,    // the cases kept
        open,    // one of them: file
        history, // the line's last minutes as they are now, no case made of them
    };
    What what = What::report;
    std::string signal, words, expected, file;
};
struct CaseAnswer {
    CaseAsk::What what = CaseAsk::What::report;
    std::string error;           // why not; in the server's language
    std::string file;            // report: as it is kept; open, history: a name for it
    std::string text;            // open, history: the case's text
    std::vector<CaseHead> cases; // list: the newest first
};
// Is a text of the consoles' last type (wire::Type::papers) of the cases, or a train's papers?
[[nodiscard]] bool is_case_message(std::string_view text);
[[nodiscard]] std::string case_ask_text(const CaseAsk& ask);
[[nodiscard]] std::string case_ask_from(std::string_view text, CaseAsk& out);
[[nodiscard]] std::string case_answer_text(const CaseAnswer& answer);
[[nodiscard]] std::string case_answer_from(std::string_view text, CaseAnswer& out);

} // namespace openrts::signalling
