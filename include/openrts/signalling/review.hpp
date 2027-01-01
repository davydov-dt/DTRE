// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What happened in a history (history.hpp), as a list to walk through: the
// commands, the signals of both signallings, the trains, the messages, where
// the two differed. A console's review of a case (dispatch/case_review.hpp)
// shows it beside the line.

#include <openrts/signalling/history.hpp>

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace openrts::signalling {

struct ReviewEvent {
    enum class Kind : std::uint8_t {
        command,    // of a person, a mod, the server
        setting,    // of the world's owner: the rules, who holds a station
        native,     // openRTS's signal shows another aspect
        game,       // the route's own signal shows other lights
        train,      // a train came onto sections, or left them
        message,    // the interlocking's own
        difference, // the two signallings differ from now on
        same,       // ... no more
        clock,      // the game's clock was set
    };
    Kind kind = Kind::message;
    Tick tick = 0; // the state it is seen in
    std::string text;
    SignalId signal = SignalId::none;
    StationId station = StationId::none;
    std::vector<SectionId> sections; // it is about
    friend bool operator==(const ReviewEvent&, const ReviewEvent&) = default;
};
struct ReviewList {
    std::vector<ReviewEvent> events; // in time's order
    // Played to its end it came to the state the history ended with, byte for byte.
    bool same_end = false;
};
// Plays the whole history once; `stop` is asked now and then, true: enough, what there is so far.
[[nodiscard]] ReviewList review(const HistoryRecord& record, const std::function<bool()>& stop = {});
// The same with a player: it has its places to come back to all along the history then, and stands at its end.
[[nodiscard]] ReviewList review(HistoryPlayer& player, const std::function<bool()>& stop = {});

// What an event has to touch to be of this signal's: its sections before it and past it up to where its routes and
// the next signal's block end.
[[nodiscard]] std::set<SectionId> signal_sections(const Infrastructure& infra, SignalId signal);
[[nodiscard]] bool concerns(const ReviewEvent& event, SignalId signal, const std::set<SectionId>& sections, const Infrastructure& infra);

// "Берёзово, Н"; of a stretch's: "Сосновка — Берёзово, II, 5".
[[nodiscard]] std::string signal_full_name(const Infrastructure& infra, SignalId signal);

} // namespace openrts::signalling
