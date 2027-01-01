// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A case of a wrong signal, or a server's last minutes, looked at
// (docs/signalling-recordings.md, "A case looked at"): the line plays them
// again, to and fro, in a window of its own. Nothing here is a command, and
// the console's own seat goes on under it.
//
// The interlocking is worked out anew from the history's base and inputs;
// what the route's own signals showed is what the server wrote down then.
//
// Of a moment decided on, a developer makes a test here (signalling/signal_test.hpp).

#include <openrts/dispatch/client.hpp>
#include <openrts/dispatch/desk.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/review.hpp>
#include <openrts/signalling/signal_test.hpp>
#include <openrts/signalling/sim/line.hpp>
#include <openrts/signalling/sim/simulator.hpp>

#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace openrts::dispatch {

class CaseReview {
public:
    // `name`: the file's. `note`: what is not as it should be with what is shown; empty: nothing. `tests`: the folder
    // the tests made of it go to; empty: none are made.
    CaseReview(std::shared_ptr<const signalling::sim::Line> line, signalling::SignalCase one, std::string name, std::string note, std::filesystem::path tests);
    ~CaseReview();
    CaseReview(const CaseReview&) = delete;
    CaseReview& operator=(const CaseReview&) = delete;

    // False: closed. `trainer`: «Продолжить в тренажёре» has a trainer to go to.
    bool draw(const Fonts& fonts, double time, double dt, bool still, bool trainer);
    // The trainer asked for, going on from the moment shown; its station.
    struct GoOn {
        std::unique_ptr<signalling::sim::Simulator> simulator;
        std::string station;
        std::string from; // the name and the time it goes on from
    };
    [[nodiscard]] std::optional<GoOn> take_go_on() { return std::exchange(go_on_, std::nullopt); }
    [[nodiscard]] const signalling::sim::Line& line() const { return *line_; }
    // Its window has the keyboard: the keys are not the console's then.
    [[nodiscard]] bool focused() const noexcept { return focused_; }
    // What the mouse would do, for a capture's script: seek:<ticks from the start>, step:<ticks>, event:+1|-1,
    // difference:+1|-1, case, signal:<key>, station:<name>, only:0|1, show:<which>, speed:<n>, play:0|1, go_on,
    // test:<aspect>:<grounds>.
    void perform(const std::string& action);
    [[nodiscard]] bool ready() const noexcept { return player_ != nullptr && !making_.valid(); }

private:
    class Look;
    void choose(signalling::SignalId signal, bool with_station);
    void open_station(signalling::StationId station);
    void seek(signalling::Tick tick);
    void jump(int way, bool differences); // to the next event of the list, or the one before
    [[nodiscard]] bool listed(std::size_t event) const;
    void relist();
    void time_rows();
    void events_part(float width, float height);
    void signal_part(const Fonts& fonts, double time, bool still);
    void test_part();
    void make_test();
    void test_made();
    void go_on();

    std::shared_ptr<const signalling::sim::Line> line_;
    signalling::SignalCase case_;
    std::string name_, note_;
    struct Ready {
        std::unique_ptr<signalling::HistoryPlayer> player;
        signalling::ReviewList list;
    };
    std::atomic<bool> stop_{false};
    std::future<Ready> reading_;
    std::unique_ptr<signalling::HistoryPlayer> player_;
    signalling::ReviewList list_;
    std::unique_ptr<Look> session_;
    std::unique_ptr<Client> client_;
    std::unique_ptr<Desk> desk_;
    signalling::StationId station_ = signalling::StationId::none;
    signalling::SignalId signal_ = signalling::SignalId::none;
    bool why_open_ = true; // "Why so?": its conditions are unfolded
    bool why_game_open_ = false; // ... and what the route's script went by
    std::set<signalling::SectionId> sections_; // the signal's
    enum class Show : std::uint8_t { all, differences, commands, signals, trains };
    Show show_ = Show::all;
    bool only_ = false;
    std::vector<std::size_t> rows_; // the events shown, by their place in the list
    bool scroll_ = true;            // the list goes to the row of this moment
    bool playing_ = false;
    int speed_ = 1;
    double carry_ = 0.0;
    std::uint64_t told_ = ~0ull; // the tick the windows have
    bool open_ = true;
    bool focused_ = false;
    std::optional<GoOn> go_on_;
    // The test of the moment shown.
    std::filesystem::path tests_;
    bool test_open_ = false;                                      // a script's: the header opens
    signalling::SignalId test_signal_ = signalling::SignalId::none; // whose the aspect chosen is
    int should_ = -1;                                             // of case_aspects(); -1: not chosen
    char grounds_[402] = "";
    struct MadeTest {
        std::string error;
        signalling::SignalTest test;
    };
    std::future<MadeTest> making_;
    std::string test_said_;
    bool test_good_ = true;
};

} // namespace openrts::dispatch
