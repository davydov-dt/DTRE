// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A console's session with the simulator in the same process: the Session a
// server will give over the network (session.hpp), with the simulator behind
// it. It sends what a server would: one Snapshot, then Changes, the replies,
// the journal, a Digest every few seconds. With the link «lost» (the
// simulator's menu) nothing comes and no command goes; when it is back the
// console gets a new Snapshot and what the journal wrote meanwhile.
//
// The other people of the selector and the drivers who read documents are
// stand-ins here: a called neighbour «answers» after two seconds and the
// journal says that it is a bot.
//
// A server's line (room.hpp) keeps one of these for every console seated on
// it, each with its user's number and name, and tells them of one another
// (People): a station's holder is then a person with a name, and a call to
// him rings at his console.

#include <openrts/signalling/session.hpp>
#include <openrts/signalling/sim/simulator.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace openrts::signalling::sim {

class LocalSession;

// The other people on the line, as a server's room knows them.
class People {
public:
    virtual ~People() = default;
    // A user's name; empty when he is not there.
    [[nodiscard]] virtual std::string name_of(std::uint32_t user) const = 0;
    // The person who is the ДНЦ of a station's section (no user: none; station none: of any).
    [[nodiscard]] virtual VoiceParty dnc_of(StationId station) const = 0;
    // The console of a person, to ring at it (null: he has none).
    [[nodiscard]] virtual LocalSession* console_of(std::uint32_t user) = 0;
    // The person seated as a station's ДСП (no user: none): the selector's
    // party there, whoever sets the station's routes.
    [[nodiscard]] virtual VoiceParty dsp_of(StationId station) const = 0;
    // Every console seated on the line.
    [[nodiscard]] virtual std::vector<LocalSession*> consoles() = 0;
};

// Whose session it is. The simulator in the АРМ: the one person, «вы».
struct SeatOf {
    std::uint32_t user = player_user;
    std::uint64_t session = 1;
    std::string name;         // empty: «вы»
    People* people = nullptr; // a room's
    // The stations the seat answers for (Actor::districts): a room names
    // them; none: the whole line, a simulator's single dispatcher.
    std::vector<StationId> districts;
    // What the seat's console understands (session.hpp, console_level): a
    // room's console of an older program gets the state in its own words.
    int level = console_level;
};

class LocalSession final : public Session {
public:
    // role: Role::dsp at `station`, or Role::dnc.
    LocalSession(Simulator& sim, Role role, StationId station, SeatOf seat = {});

    // The host calls it after every Simulator::step().
    void on_step(const StepOutput& out);
    // How the host runs the time (it only tells the console).
    void set_clock(int speed, bool paused);

    // The simulator's menu: a neighbour (or, with none, the ДНЦ) rings this console.
    void ring_from(StationId station);

    // What another person's console did on a selector's line it shares with
    // this one (a room's people): his call, its end, the button of a talk.
    struct Peer {
        enum class Kind : std::uint8_t { ring, cancel, answer, decline, hang_up, talk };
        Kind kind = Kind::ring;
        StationId from = StationId::none; // his station; none: the ДНЦ
        std::string name;
        bool on = false; // talk: the button is down; ring: the ДНЦ's circular
    };
    void peer(const Peer& event);
    // The selector's state told again: another console has changed what this one sees.
    void refresh() { refresh_voice(); }
    // The people who hear this console's microphone now, by the selector's
    // rules (session.hpp): the button held in the ДНЦ's channel, everybody
    // else in that channel; held on a neighbour's line that is up, the person
    // at its other end. Nobody: the words go nowhere. A server relays the
    // console's voice to these alone.
    [[nodiscard]] std::vector<std::uint32_t> listeners() const;

    [[nodiscard]] const Hello& hello() const override { return hello_; }
    [[nodiscard]] bool connected() const override;
    std::uint64_t send(CommandBody body, std::string reason = {}, std::uint64_t confirm = 0) override;
    void preview(std::uint64_t id, const SetRoute& request) override;
    void resync() override;
    void voice(const VoiceAction& action) override;
    void send_document(Document document) override;
    void mark(GraphMark mark) override;
    void poll(std::vector<Message>& out) override;

private:
    void snapshot();
    [[nodiscard]] JournalEntry for_console(JournalEntry entry) const; // in the words of its level
    void note(std::string who, std::string text, Tick lasted = 0);
    void end_channel_talk();
    void refresh_voice();
    [[nodiscard]] VoiceParty holder(StationId station) const;
    // The console of the person at a station; null: a bot's or nobody's.
    [[nodiscard]] LocalSession* person_at(StationId station) const;
    // Whose channel this console's is: its ДНЦ's user number (0: none sits).
    [[nodiscard]] std::uint32_t channel_user() const;

    Simulator& sim_;
    People* people_ = nullptr;
    Hello hello_;
    std::vector<Message> queue_;
    std::vector<JournalEntry> missed_;
    Tick last_seq_ = 0;
    int level_ = console_level;
    bool up_ = true;
    int speed_ = 1;
    bool paused_ = false;

    VoiceState voice_;
    bool voice_sent_ = false;
    struct Ring {
        StationId station = StationId::none; // none: the channel's (the ДНЦ and his stations)
        Tick answer_at = 0;
    };
    std::vector<Ring> rings_;
    bool talking_channel_ = false;
    Tick channel_talk_since_ = 0;
    std::map<StationId, Tick> talk_since_; // the neighbours' lines: since when the talk goes
    std::vector<StationId> talking_lines_; // the neighbours' lines this console holds the button of

    std::vector<Document> documents_;
    std::uint64_t next_document_ = 1;

    // The train graph: how far in the simulator's logs this console has been told.
    void tell_graph();
    bool graph_told_ = false;
    std::uint64_t graph_seen_ = 0; // events, counted from the line's start
    std::uint64_t marks_seen_ = 0;
};

} // namespace openrts::signalling::sim
