// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A line with several people at its consoles: what a server keeps of a
// trainer line (docs/native-signalling-implementation.md, "A program of its
// own", "Network"). The interlocking, the trains and the bots are the
// simulator's; each console seated on the line has a LocalSession on it, the
// same one openrts-arm keeps for its one person, and its messages go out as
// texts (wire.hpp). The room knows no network: its host hands it what the
// consoles sent and sends what take() gives.
//
// The seats: one ДСП a station; one ДНЦ a dispatch section, and a person may
// hold several sections. A ДСП's seat gives him his station's window and
// nothing more: the station becomes his the game's way, by his «Запросить
// управление» and the directive of the section's ДНЦ (the server's own where
// nobody sits as one). A person who leaves gives his station to the
// automation and his sections' stations too.

#include <openrts/diagram/layout.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/coding.hpp>
#include <openrts/signalling/hump.hpp>
#include <openrts/signalling/train_papers.hpp>
#include <openrts/signalling/sim/local_session.hpp>
#include <openrts/signalling/sim/simulator.hpp>
#include <openrts/signalling/wire.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::signalling::sim {

// What the «Тренажёр» window shows of the trainer besides the interlocking's
// state: the faults switched on and the trains as the simulator runs them.
struct TrainerTrain {
    std::string number;
    std::int8_t dir = +1;
    SectionId section = SectionId::none; // where its head is
    std::int32_t speed_kmh = 0;
    bool held = false;
    bool dwelling = false;
    bool shunting = false;
    std::int32_t length_m = 0; // 0: not told (an older server)
    std::int32_t cars = 0;     // its cars as the engine counts them (simulator.hpp, consist())
    std::int32_t ahead = 0;    // how many of them are before the locomotive the way it runs
    bool loco = true;          // false: cars standing with no locomotive
    bool coupling = false;     // it runs up to the cars before it and couples to them
    std::int64_t at_mm = 0;    // where its middle is along the line (0: not told)
    std::int32_t order_m = 0;  // its driver's order: so many metres more and it stands (0: no order)
    friend bool operator==(const TrainerTrain&, const TrainerTrain&) = default;
};

// A scenario's task as the «Тренажёр» window shows it.
struct TrainerTask {
    std::string text;
    std::int64_t by_s = 0; // the clock it is to be done by (0: no time)
    Tick done = 0;         // the tick it was done in (0: not yet)
    friend bool operator==(const TrainerTask&, const TrainerTask&) = default;
};

struct TrainerState {
    std::vector<SectionId> false_occupancy;
    std::vector<SwitchId> no_control;
    std::vector<SwitchId> run_through;
    std::vector<std::pair<SignalId, LampFault>> lamps;
    bool link_up = true;
    std::string dnc = "none"; // "none", "bot", "player"
    std::vector<TrainerTrain> trains;
    std::uint32_t waiting = 0; // trains still to come
    std::string next_number;   // the first of them
    std::uint32_t next_at_s = 0;
    std::uint32_t queued = 0;  // commands and actions waiting for a step
    std::vector<TrainerTask> tasks;
    friend bool operator==(const TrainerState&, const TrainerState&) = default;

    [[nodiscard]] bool has_false_occupancy(SectionId id) const;
    [[nodiscard]] bool has_no_control(SwitchId id) const;
    [[nodiscard]] bool has_run_through(SwitchId id) const;
    [[nodiscard]] LampFault lamp(SignalId id) const;
};

[[nodiscard]] TrainerState trainer_state(const Simulator& sim);
[[nodiscard]] std::string trainer_text(const TrainerState& state, const Infrastructure& infra);
[[nodiscard]] std::string trainer_from(std::string_view text, const Infrastructure& infra, TrainerState& out);

// A real route's line (Line::route): its trains as the «Линия» window lists
// them. They are the players' and the server's; a console moves none.
// The cars of a train that go to one place to be worked (docs/cargo.md,
// "Destinations").
struct TrainWork {
    std::uint8_t action = 0;  // 1 to be loaded, 2 to be unloaded; 0: left out by hand
    std::string name, tracks; // the place: «Карьер», «3»
    std::int32_t cars = 0;
    bool by_hand = false;
    friend bool operator==(const TrainWork&, const TrainWork&) = default;
};
struct LineTrain {
    std::uint64_t id = 0;
    std::string number;
    std::uint8_t kind = 1; // as TrainPlan::kind
    enum class Who : std::uint8_t { nobody, player, server };
    Who who = Who::nobody;
    std::string driver; // a player's name
    enum class State : std::uint8_t { runs, stands, unknown };
    State state = State::stands;
    SectionId section = SectionId::none; // where its head is; none: off the line's track
    std::int8_t dir = 0;
    std::int32_t speed_kmh = 0;
    // What the train is, for its card on the consoles: 0 or empty where the
    // server does not know (or is an older one: its rows end at the speed).
    std::int32_t length_m = 0;
    std::int32_t mass_t = 0;
    std::int32_t axles = 0;
    std::int32_t cars = 0;    // every vehicle, the locomotives too
    std::int32_t engines = 0; // those of them with traction
    std::string loco;         // the leading one's name, as its file writes it
    std::vector<TrainWork> works; // where its cars go; none, or an older server's: empty
    std::optional<std::int64_t> at_mm; // along the line (TrainExtent::at_mm); none: off its track, or an older server's
    friend bool operator==(const LineTrain&, const LineTrain&) = default;
};
// With them the level crossings they close (diagram::LevelCrossing::id): told only while some are not open,
// an older console passes them over, an older server tells none. And whose codes are in the rails (`coding`): to a
// console that joins and when it changes; a text without it leaves what was told before.
[[nodiscard]] std::string trains_text(const std::vector<LineTrain>& trains, const Infrastructure& infra, const diagram::CrossingStates& crossings = {}, const CodedLine* coding = nullptr);
[[nodiscard]] std::string trains_from(std::string_view text, const Infrastructure& infra, std::vector<LineTrain>& out, diagram::CrossingStates* crossings = nullptr, CodedLine* coding = nullptr);
// A train's number asked by a ДНЦ's console.
struct NumberAsk {
    std::uint64_t train = 0;
    std::string number;
};
[[nodiscard]] std::string number_ask_text(const NumberAsk& ask);
[[nodiscard]] std::string number_ask_from(std::string_view text, NumberAsk& out);
// Where a train's cars go, from a seated console (a ДСП's, a ДНЦ's): the
// places that suit them asked, or an order given (all the train's cars it
// can be done to). The server answers either with the places as they are then.
struct DestinationAsk {
    std::uint64_t train = 0;
    enum class What : std::uint8_t { places, send, nowhere, by_itself }; // by_itself: the server's choice again
    What what = What::places;
    std::string place;       // send: DestinationPlace::key
    std::uint8_t action = 0; // and its action
};
struct DestinationPlace {
    std::string key, name, tracks, purpose;
    std::uint8_t action = 0;  // 1 to be loaded there, 2 to be unloaded
    bool other_cargo = false; // named for another cargo
    double km = 0.0;          // along the track
    std::int32_t cars = 0;    // of the train, that it can work
    std::int32_t going = 0;   // of the other trains, going there
};
struct DestinationOffer {
    std::uint64_t train = 0;
    std::vector<DestinationPlace> places; // the best first; none: nothing suits, or the route has none
    std::string error;                    // why the order was not carried out
};
[[nodiscard]] std::string destination_ask_text(const DestinationAsk& ask);
[[nodiscard]] std::string destination_ask_from(std::string_view text, DestinationAsk& out);
[[nodiscard]] std::string destination_offer_text(const DestinationOffer& offer);
[[nodiscard]] std::string destination_offer_from(std::string_view text, DestinationOffer& out);

// The `line` message: the line's files and what this console may do on it.
struct LineOffer {
    LineFiles files;
    std::string infra;      // the infrastructure's hash as the server built it
    std::uint32_t you = 0;  // the console's user number
    std::string your_name;
    bool trainer = false;   // the trainer's menu and its time are open to this console
};
[[nodiscard]] std::string line_text(const LineOffer& offer);
[[nodiscard]] std::string line_from(std::string_view text, LineOffer& out);

// A recording or a snapshot asked of the server.
struct SaveAsk {
    bool snapshot = false;
    std::string title;
};
struct Saved {
    bool snapshot = false;
    std::string text;
};
[[nodiscard]] std::string save_text(const SaveAsk& ask);
[[nodiscard]] std::string save_from(std::string_view text, SaveAsk& out);
[[nodiscard]] std::string saved_text(const Saved& saved);
[[nodiscard]] std::string saved_from(std::string_view text, Saved& out);

class Room final : private People {
public:
    struct Options {
        // Every console may use the trainer's menu (faults, trains, the rules,
        // bots at the stations) and run its time; else only the host.
        bool trainer = true;
        // A real route's line: the simulator takes its field from the host
        // (Simulator::set_outside), the time is the host's (step() alone, no
        // set_clock from a console), there is no recording and no restart.
        bool outside = false;
        // The host carries the selector's voice (a game server with its voice
        // on): the consoles are told so when they sit; else calls only.
        bool voice = false;
    };
    // The flow's limit: what one console may send. About flow_a_second
    // messages a second of the line's time at ×1 (as many times more as the
    // line runs faster: an invitation's hold beats by the line's time), up to
    // flow_burst at once. Over it a command is refused with
    // ReasonCode::too_many_commands, any other message is left; the journal
    // gets a line when it begins and then at most one in flow_log_seconds.
    // The console stays on the line.
    static constexpr double flow_a_second = 20.0;
    static constexpr double flow_burst = 40.0;
    static constexpr double flow_heavy = 10.0; // what join, resync and save cost (the line's files, a whole state, a recording)
    static constexpr double flow_log_seconds = 5.0;
    struct Outgoing {
        std::uint32_t user = 0;
        wire::Type type = wire::Type::line;
        std::string text;
    };

    Room(std::shared_ptr<const Line> line, Options options);
    ~Room() override;
    Room(const Room&) = delete;
    Room& operator=(const Room&) = delete;

    // A console came (its user's number is below the bots', line.hpp) and went.
    void enter(std::uint32_t user, std::string name);
    void leave(std::uint32_t user);
    [[nodiscard]] bool has(std::uint32_t user) const;
    // What his console sent.
    void receive(std::uint32_t user, std::uint32_t type, std::string_view text);

    // The time: real seconds since the last call; the trainer steps by its own clock.
    void advance(double seconds);
    // One tick, whatever the clock says.
    void step();
    // A tick is owed while the time stands (a seat taken or left): a host that
    // steps the line itself (Options::outside) makes it.
    [[nodiscard]] bool step_wanted() const noexcept;
    // The clock by the host's own hand.
    void set_clock(int speed, bool paused);
    [[nodiscard]] int speed() const noexcept;
    [[nodiscard]] bool paused() const noexcept;
    // The trainer started anew from the line's scenario: every console is seated again where it sat.
    void restart();

    // A real line's trains: sent to the consoles when they change, the
    // moving ones' places once a second.
    void set_trains(std::vector<LineTrain> trains);
    // Its level crossings closing and closed: a change goes out at once.
    void set_crossings(diagram::CrossingStates crossings);
    // The part of it whose codes in the rails are openRTS's.
    void set_coding(CodedLine coding);
    // The numbers the ДНЦs' consoles gave to trains; taken by the call.
    struct NumberGiven {
        std::uint32_t user = 0;
        std::string name;
        NumberAsk ask;
    };
    [[nodiscard]] std::vector<NumberGiven> take_numbers();
    // What the consoles asked and ordered of the cars' destinations (seated
    // ones; another's is left); taken by the call, answered by offer().
    struct DestinationAsked {
        std::uint32_t user = 0;
        std::string name;
        DestinationAsk ask;
    };
    [[nodiscard]] std::vector<DestinationAsked> take_destination_asks();
    void offer(std::uint32_t user, const DestinationOffer& offer);
    // What the consoles asked of the trains' cars (signalling/train_papers.hpp), and wrote (seated ones;
    // another's is left); taken by the call, answered by tell().
    struct PapersAsked {
        std::uint32_t user = 0;
        std::string name;
        PapersAsk ask;
    };
    [[nodiscard]] std::vector<PapersAsked> take_papers_asks();
    void tell(std::uint32_t user, const TrainPapers& papers);
    // What the consoles asked of the cases (signalling/case_file.hpp): a wrong signal reported, the cases
    // kept, one of them, the line's last minutes. Taken by the call, answered by tell().
    struct CaseAsked {
        std::uint32_t user = 0;
        std::string name;
        CaseAsk ask;
    };
    [[nodiscard]] std::vector<CaseAsked> take_case_asks();
    void tell(std::uint32_t user, const CaseAnswer& answer);
    // The humps of the line (signalling/hump.hpp), by their place in Infrastructure::humps: their ДСПГ sits at a
    // console of the room, the host tells where the cars are before each step ...
    void set_hump_cars(std::size_t hump, HumpCars cars);
    void set_hump_ground(std::size_t hump, std::shared_ptr<const HumpGround> ground); // its slopes, for the retarders that work by themselves
    void set_hump_code(std::size_t hump, std::string code); // its station's ЕСР code, for the printed sheets
    // ... and does what comes of it: the retarders whose force is another since the last call, by their number and
    // the per cent of their greatest; the couplings to be opened.
    struct Braked {
        std::uint32_t retarder = 0;
        std::int32_t percent = 0;
    };
    [[nodiscard]] std::vector<Braked> take_braked();
    struct Uncouple {
        std::size_t hump = 0;
        HumpControl::Step::Uncouple what;
    };
    [[nodiscard]] std::vector<Uncouple> take_uncouples();
    [[nodiscard]] const HumpControl* hump(std::size_t index) const; // null: there is none
    // The host frees a person's seat (the server's console): his console stays on the line.
    bool free_seat(std::uint32_t user);
    // What to send, in order; taken by the call.
    [[nodiscard]] std::vector<Outgoing> take();
    // Lines for the host's journal (who came, sat, left; what was refused).
    [[nodiscard]] std::vector<std::string> take_log();

    [[nodiscard]] const Line& line() const;
    [[nodiscard]] Simulator& simulator();
    [[nodiscard]] const Simulator& simulator() const;
    [[nodiscard]] std::vector<wire::Person> people() const;
    // The selector's voice: the users who hear `user`'s microphone now
    // (LocalSession::listeners); nobody when he holds no button or has no seat.
    [[nodiscard]] std::vector<std::uint32_t> hears(std::uint32_t user) const;
    void set_voice(bool on);

private:
    [[nodiscard]] std::string name_of(std::uint32_t user) const override;
    [[nodiscard]] VoiceParty dnc_of(StationId station) const override;
    [[nodiscard]] LocalSession* console_of(std::uint32_t user) override;
    [[nodiscard]] VoiceParty dsp_of(StationId station) const override;
    [[nodiscard]] std::vector<LocalSession*> consoles() override;

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::signalling::sim
