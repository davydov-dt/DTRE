// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A console's session on a wire (docs/native-signalling-implementation.md,
// "Network"): each message of signalling::Session as a text, the canonical
// JSON5 of the recordings on one line, and back. The transport gives each a
// type's number and carries the text (protocol v2: its messages 48 to 79,
// include/openrts/net/v2/signalling.hpp); this library knows no network.
//
// Objects go by their keys, as in a recording, so a text reads against the
// line it was written for and no other: the two ends compare the
// infrastructure's hash first (the `line` message, signalling/sim/room.hpp).

#include <openrts/signalling/session.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace openrts::signalling::wire {

enum class Type : std::uint32_t {
    // The server to a console.
    line = 48,       // the line's files, the dispatch sections, what a console may do there
    people = 49,     // who is on the line and where each sits
    seated = 50,     // the answer to `seat`: the seat's hello, or why not
    snapshot = 51,
    changes = 52,
    digest = 53,
    reply = 54,
    journal = 55,
    clock = 56,
    preview = 57,
    graph = 58,
    voice = 59,
    voice_note = 60,
    document = 61,
    trainer = 62,    // a trainer line's own state: its trains and faults
    saved = 63,      // a recording or a snapshot asked for, as its text
    // A console to the server.
    join = 64,       // "send me the line"
    seat = 65,
    command = 66,
    preview_ask = 67,
    resync = 68,
    voice_action = 69,
    send_document = 70,
    act = 71,        // a trainer's action (sim::SimAction)
    set_clock = 72,
    save = 73,
    // A real route's line (sim::Line::route).
    trains = 74,       // the server: the line's trains, whose they are and where
    train_number = 75, // a ДНЦ's console: a train's number
    // The graph's marks (session.hpp, GraphMark).
    mark = 76,     // the server: a mark, new, changed or taken off
    mark_ask = 77, // a console: a mark to put, to end or to take off
    // Where a real line's cars go to be worked (sim::DestinationAsk).
    destinations = 78, // a console: a train's places asked, one chosen; the server: the places
    // A train's cars and locomotives for its card (train_papers.hpp). The last number of the consoles'
    // range: whatever else a console will ask for goes by this one too, its text says `what` it is.
    papers = 79, // a console: a train's cars or locomotives asked, or something written for them; the server: them;
                 // the cases of wrong signals too, both ways (case_file.hpp)
};
inline constexpr std::uint32_t first_type = 48;
inline constexpr std::uint32_t last_type = 79;
[[nodiscard]] std::string_view type_name(std::uint32_t type) noexcept;

// --- The server to a console

// A session's message as its type and text; false for a Link (the wire's own
// state, never sent).
[[nodiscard]] bool encode(const Message& message, const Infrastructure& infra, Type& type, std::string& text);
// The error; empty when `out` is the message.
[[nodiscard]] std::string decode(Type type, std::string_view text, const Infrastructure& infra, Message& out);

// --- A console to the server

struct CommandAsk {
    std::uint64_t id = 0; // the console's own number: its Reply comes back with it
    CommandBody body;
    std::string reason;
    std::uint64_t confirm = 0;
    Tick seen = 0; // the state the sender saw
};
struct PreviewAsk {
    std::uint64_t id = 0;
    SetRoute route;
};
struct Resync {};
using Ask = std::variant<CommandAsk, PreviewAsk, Resync, VoiceAction, Document, GraphMark>;

void encode(const Ask& ask, const Infrastructure& infra, Type& type, std::string& text);
[[nodiscard]] std::string decode(Type type, std::string_view text, const Infrastructure& infra, Ask& out);

// --- The seats

// A seat asked for: a ДСП's station, or a ДНЦ's sections (their names; one
// person may hold several); `leave`: the seat is given up.
struct SeatAsk {
    bool leave = false;
    Role role = Role::dsp;
    StationId station = StationId::none;
    std::vector<std::string> sections;
};

// The answer: the seat's hello (the infrastructure is the line's), or why not.
struct Seated {
    bool ok = false;
    std::string why;
    Actor you;
    std::string name;
    StationId station = StationId::none;
    std::vector<std::string> sections;
    Settings settings;
    std::int64_t start_s = 0;
    bool simulator = false;
    bool voice = false;
    int level = console_level; // the server's; a text that does not say it is of level 4
};

struct Person {
    std::uint32_t user = 0;
    std::string name;
    bool seated = false;
    Role role = Role::dsp;
    StationId station = StationId::none;
    std::vector<std::string> sections;
    friend bool operator==(const Person&, const Person&) = default;
};

// A console's `join`: the level of the wire's words it understands
// (session.hpp, console_level). The programs before rules 7 sent "{}": level 1.
[[nodiscard]] std::string join_text(int level = console_level);
[[nodiscard]] int join_level(std::string_view text);

[[nodiscard]] std::string seat_text(const SeatAsk& ask, const Infrastructure& infra);
[[nodiscard]] std::string seat_from(std::string_view text, const Infrastructure& infra, SeatAsk& out);
[[nodiscard]] std::string seated_text(const Seated& seated, const Infrastructure& infra);
[[nodiscard]] std::string seated_from(std::string_view text, const Infrastructure& infra, Seated& out);
[[nodiscard]] std::string people_text(const std::vector<Person>& people, const Infrastructure& infra);
[[nodiscard]] std::string people_from(std::string_view text, const Infrastructure& infra, std::vector<Person>& out);

// The time asked of a trainer line: its run, and single steps while it stands.
struct ClockAsk {
    int speed = 1;
    bool paused = false;
    int steps = 0;
};
[[nodiscard]] std::string clock_ask_text(const ClockAsk& ask);
[[nodiscard]] std::string clock_ask_from(std::string_view text, ClockAsk& out);

} // namespace openrts::signalling::wire
