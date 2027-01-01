// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A console's end of its session with the interlocking
// (docs/native-signalling-implementation.md, "The network", "A program of
// its own"): the messages that have come, sorted out once a frame. It keeps
// the copy of the state (signalling::Mirror), the journal, the clock, the
// train graph's events, the selector's lines and the documents; the windows
// (desk.hpp, line_desk.hpp, …) draw from it and send through it. It knows
// only signalling::Session: the simulator in the same process today, the
// server over protocol v2 from stage 4a.

#include <openrts/diagram/layout.hpp>
#include <openrts/signalling/coding.hpp>
#include <openrts/signalling/train_papers.hpp>
#include <openrts/signalling/schedule.hpp>
#include <openrts/signalling/session.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace openrts::dispatch {

// What is known of a train besides the interlocking's mark of it: told by
// the server (a real line's trains: who drives, what the train is made of)
// or by the trainer. Zero and empty: not known, and not shown.
struct TrainFacts {
    std::string number;
    std::uint64_t id = 0; // the server's; 0: not told
    enum class Who : std::uint8_t { unknown, nobody, player, server, trainer };
    Who who = Who::unknown;
    std::string driver; // a player's name
    int speed_kmh = -1; // -1: not told
    int length_m = 0;
    int mass_t = 0;
    int axles = 0;
    int cars = 0;    // every vehicle
    int engines = 0; // those with traction
    std::string loco;
    std::string note;    // the trainer's: «held by the trainer», «at its stop»
    // Its normative graph, where the line has one (a trainer's line: sim::planned_times); empty: none.
    std::vector<signalling::PlannedStop> plan;
    bool present = true; // false: the last known of a train that is told of no more
};

// A train of the session's timetable (the trainer's: dispatch/timetable_desk.hpp), whether it is on
// the line or not: its normative thread, and where it is expected now by how it runs.
struct TimetableTrain {
    std::string number;
    std::uint8_t kind = 0; // sim::TrainPlan::kind
    std::vector<signalling::PlannedStop> plan;     // seconds after the session's start
    std::vector<signalling::PlannedStop> forecast; // the stations ahead of it; empty: not on the line, or gone
    int late_min = 0; // whole minutes off the plan at its latest station (above zero: late)
    enum class State : std::uint8_t { waits, runs, gone };
    State state = State::waits;
};
// A forecast alarm of the timetable: a train much behind its plan, two trains that will meet where they cannot.
struct TimetableAlarm {
    std::int64_t at_s = 0; // seconds after the session's start
    signalling::StationId station = signalling::StationId::none;
    std::string text;  // short, beside its ring on the graph
    std::string whole; // in full
};

struct Client {
    explicit Client(signalling::Session& session);

    // Takes everything that has come since the last call. A gap in the
    // changes or a digest that does not match asks for a new snapshot.
    void pump();

    signalling::Session& session;
    signalling::Mirror mirror;
    signalling::Clock clock;
    bool link = true;           // the server answers
    std::uint64_t resyncs = 0;  // snapshots asked for again
    std::vector<signalling::JournalEntry> journal; // the oldest first
    std::vector<signalling::Reply> replies;        // of this pump
    std::vector<signalling::PreviewAnswer> previews; // of this pump
    std::vector<signalling::GraphEvent> graph;     // every one since the session began
    std::vector<signalling::GraphMark> marks;      // the graph's marks that stand
    std::vector<TrainFacts> facts;                 // by the workplace, once a frame (tell)
    std::map<signalling::TrainId, std::int64_t> train_places; // by the workplace: where each is along the line; none: not known
    diagram::CrossingStates crossings;             // by the workplace: the level crossings closing and closed
    // By the workplace: the part of the line whose codes in the rails are openRTS's (signalling/coding.hpp).
    void set_coding(signalling::CodedLine coding);
    // Works the codes of those sections out, by the console's own state; null: the line has none.
    [[nodiscard]] const signalling::Coding* coding() const { return coding_.get(); }
    [[nodiscard]] bool coded(const signalling::SectionId section) const { return coding_ && ix(section) < coded_.size() && coded_[ix(section)] != 0; }
    std::vector<TimetableTrain> timetable;         // by the workplace: the session's timetable; empty: the line has none here
    std::vector<TimetableAlarm> timetable_alarms;
    signalling::VoiceState voice;
    std::vector<signalling::VoiceNote> voice_notes;
    std::vector<signalling::Document> documents;

    [[nodiscard]] const signalling::Infrastructure& infra() const { return *mirror.infra; }
    [[nodiscard]] const signalling::State& state() const { return mirror.state; }
    [[nodiscard]] const signalling::Hello& hello() const { return session.hello(); }
    // A tick as the game's clock: "12:42:07".
    [[nodiscard]] std::string time_text(signalling::Tick tick) const;
    // «ДСП», «ДНЦ», «Автоматика», «Сервер»; this console's own lines are the first two with `mine`.
    [[nodiscard]] bool mine(const signalling::Actor& actor) const;
    // Is the station this console's to command now?
    [[nodiscard]] bool commands(signalling::StationId station) const;
    [[nodiscard]] const TrainFacts* facts_of(const std::string& number) const;
    // The state's trains as they stand, left to right (train_places); those not known where, after them in
    // the state's order.
    [[nodiscard]] std::vector<const signalling::TrainMark*> left_to_right() const;
    // The trains told of now; what was told of the others is kept as their last.
    void tell(std::vector<TrainFacts> now);
    // The trains' cars and locomotives (signalling/train_papers.hpp), told on asking: by a window that shows
    // them, every few seconds while it is open. Set by the workplace; empty: nobody tells them (the
    // trainer, a server of an older level).
    std::function<void(const signalling::PapersAsk&)> ask_papers;
    void want(std::uint64_t train, signalling::TrainPapers::Part part, double time);
    void take(signalling::TrainPapers consist);
    [[nodiscard]] const signalling::TrainPapers* papers(std::uint64_t train, signalling::TrainPapers::Part part) const; // the last told; null: none
    std::string papers_refusal; // why the server did not write what it was last asked to
    // What the trains did, with the marks put by hand among it (graph_marks.hpp, with_hand_marks).
    [[nodiscard]] const std::vector<signalling::GraphEvent>& events() const;

private:
    mutable std::vector<signalling::GraphEvent> merged_; // when there are such marks
    mutable bool merged_stale_ = true;
    struct Told {
        signalling::TrainPapers consist;
        bool known = false;
        double asked = -1.0e9;
    };
    std::map<std::pair<std::uint64_t, signalling::TrainPapers::Part>, Told> told_papers_;
    signalling::CodedLine coded_line_;
    std::unique_ptr<signalling::Coding> coding_;
    std::shared_ptr<const signalling::Infrastructure> coding_of_; // the line it was made for
    std::vector<char> coded_; // by section
};

// A train's card, the same wherever a console shows one (beside the pointer
// over its thread on the graph, in the «Объект» panel): rows of a label and
// a value, only of what is known. `kind_hint`: its kind where the state has
// the train no more (a thread of the graph's past), -1: none.
//
// Its «Расписание» block (the dispatchers among the testers, 2026-12-19): a
// row a station the train was at or is planned at, nine cells each under
// schedule_titles(): the station, the track (and the park, where the line
// has parks), the arrival, how far it is off the plan (+ late, − early,
// minutes), the departure or the passing without a stop, how far that is
// off, the normative graph's arrival and departure (empty where the line has
// none), the graph's marks at that station. A shunting unit has none.
using ScheduleCells = std::array<std::string, 9>;
struct TrainCard {
    std::string title;
    std::vector<std::pair<std::string, std::string>> rows;
    std::vector<ScheduleCells> schedule;
};
// `with_schedule`: false where the caller fills the block itself (train_schedule).
[[nodiscard]] TrainCard train_card(const Client& client, const std::string& number, int kind_hint = -1, bool with_schedule = true);
// A train's card in a window of its own: a click on its thread on the ГИД (testers 2026-12-22, after
// a real ГИД's card). An empty text is drawn as «—»: what the server does not tell.
struct TrainSheet {
    std::string number;
    int kind = -1;     // as TrainMark::kind; -1: not known
    bool here = false; // on the line now
    // Its latest operation at a station, shortened as a real ГИД has it: П, О, С, and СФ and РФ where
    // it came onto the line at its station of formation or left it at its destination.
    std::string operation, station, time, track;
    // The stations of formation and destination: as a dispatcher wrote them, else as its timetable has
    // them; empty: not known.
    std::string formed, bound;
    std::string by_hand;                         // who put that operation by hand and when; empty: the automatic one
    std::string plan_time;                       // the normative graph's time of that operation
    std::vector<std::array<std::string, 5>> warnings; // those on its way, the nearest first: the place, the pickets, the speed, the time, the reason
    std::optional<int> late_min;                 // its deviation from it, minutes
    std::string from, now, to;                   // the plan's first station, where it is, the plan's last
    bool told = false;                           // the server has told what the train is
    TrainFacts facts;
    std::vector<ScheduleCells> schedule;
};
[[nodiscard]] TrainSheet train_sheet(const Client& client, const std::string& number);
[[nodiscard]] std::array<const char*, 9> schedule_titles();
// The block's rows from a train's own events of one stay on the line (signalling::schedule_rows),
// with the plan told of the number.
[[nodiscard]] std::vector<ScheduleCells> train_schedule(const Client& client, std::span<const signalling::GraphEvent* const> own, signalling::TrainId train,
                                                        const std::string& number);

} // namespace openrts::dispatch
