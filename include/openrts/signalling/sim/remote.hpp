// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A console's end of a server's line (docs/native-signalling-implementation.md,
// "A program of its own"): the same signalling::Session the simulator gives
// in the same process (local_session.hpp), with a wire in between. The wire
// carries texts with a type's number (wire.hpp); what it is made of is its
// host's: a TCP connection in protocol v2, or a test's own.
//
// The order of things: the console asks for the line (`join`); the server
// sends the line's files, the console builds the line from them and checks
// the infrastructure's hash against the server's; then it asks for a seat.
// Each seat taken is a new Session, as a console that has just connected.
//
// What gets lost on the way is noticed by the numbers of the changes (the
// console's mirror, session.hpp): it asks for a snapshot again, once, and
// once more if none has come in three seconds of the line's time.

#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/sim/room.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::signalling::sim {

class Wire {
public:
    virtual ~Wire() = default;
    // The connection stands.
    [[nodiscard]] virtual bool up() const = 0;
    virtual void send(wire::Type type, std::string text) = 0;
    // The next message that came; false: none now.
    [[nodiscard]] virtual bool receive(std::uint32_t& type, std::string& text) = 0;
};

class RemoteLink {
public:
    explicit RemoteLink(std::unique_ptr<Wire> wire);
    ~RemoteLink();
    RemoteLink(const RemoteLink&) = delete;
    RemoteLink& operator=(const RemoteLink&) = delete;

    // Reads the wire: once a frame, before the consoles' own pump.
    void pump();

    [[nodiscard]] bool up() const;
    // The line could not be taken: its files do not read here, or the
    // infrastructure built from them is not the server's (another version).
    [[nodiscard]] const std::string& error() const;
    // Null until the server's line has come.
    [[nodiscard]] std::shared_ptr<const Line> line() const;
    [[nodiscard]] std::uint32_t me() const;
    [[nodiscard]] const std::string& my_name() const;
    // The trainer's menu and its time are open to this console.
    [[nodiscard]] bool trainer_open() const;
    [[nodiscard]] const std::vector<wire::Person>& people() const;
    [[nodiscard]] const TrainerState& trainer() const;
    // A real route's line (Line::route): its trains as the server tells them.
    [[nodiscard]] const std::vector<LineTrain>& trains() const;
    // ... and its level crossings closing and closed.
    [[nodiscard]] const diagram::CrossingStates& crossings() const;
    // ... and the part of it whose codes in the rails are openRTS's; an older server's: none of it.
    [[nodiscard]] const CodedLine& coding() const;
    // A ДНЦ's console gives a train its number.
    void give_number(const NumberAsk& ask);
    // Where a train's cars go to be worked: the places asked, or an order; the
    // server's last answer (destinations(): of which train, it says).
    void ask_destinations(const DestinationAsk& ask);
    [[nodiscard]] const std::optional<DestinationOffer>& destinations() const;
    // A train's cars or locomotives asked for its card, or something written for them
    // (signalling/train_papers.hpp); the server's answers since the last call.
    void ask_papers(const PapersAsk& ask);
    [[nodiscard]] std::vector<TrainPapers> take_papers();
    // The ДСПГ's seat: what is asked of the hump's program and its retarders, and what it shows (signalling/hump.hpp; a
    // server of level 14).
    void ask_hump(const HumpAsk& ask);
    [[nodiscard]] const std::optional<HumpView>& hump() const;
    // A wrong signal reported, the cases kept, one of them, the line's last minutes (signalling/case_file.hpp;
    // a server of level 11); its answers since the last call.
    void ask_case(const CaseAsk& ask);
    [[nodiscard]] std::vector<CaseAnswer> take_cases();

    // A seat asked for; the answer comes later: session() is then the new
    // seat's, or seat_refusal() says why not.
    void ask_seat(const wire::SeatAsk& ask);
    [[nodiscard]] bool seat_pending() const;
    [[nodiscard]] const std::string& seat_refusal() const;
    // The seat's session; null while this console has none. serial() changes
    // with every seat taken: what was made on the old session is to be made anew.
    [[nodiscard]] Session* session();
    [[nodiscard]] std::uint64_t serial() const;
    [[nodiscard]] const wire::Seated& seat() const;

    // The trainer's menu.
    void act(const SimAction& action);
    void set_clock(const wire::ClockAsk& ask);
    void save(const SaveAsk& ask);
    // A recording or a snapshot the server sent on `save`.
    [[nodiscard]] std::optional<Saved> take_saved();

    // For the status line: messages and bytes of their texts, both ways;
    // texts that did not read.
    struct Counts {
        std::uint64_t in = 0, out = 0, bytes_in = 0, bytes_out = 0, broken = 0;
    };
    [[nodiscard]] const Counts& counts() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::signalling::sim
