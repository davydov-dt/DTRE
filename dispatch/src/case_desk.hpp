// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The cases of wrong signals at a console (docs/signalling-recordings.md,
// "A case looked at"): a signal reported to the server, the server's cases
// and the last minutes of its line fetched, the files kept here, and the
// look at one of them (case_review.hpp). What it needs of the workplace is
// handed in each frame (Host).

#include "case_review.hpp"

#include <openrts/signalling/sim/remote.hpp>

#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::dispatch {

class CaseDesk {
public:
    struct Host {
        std::shared_ptr<const signalling::sim::Line> line; // the one the console shows
        signalling::sim::RemoteLink* remote = nullptr;     // a server that takes the cases; null: none
        const Client* client = nullptr;
        signalling::StationId station = signalling::StationId::none; // the console's
        std::filesystem::path records; // the files' folder
        bool trainer = false;          // a trainer may take the line's place («Продолжить в тренажёре»)
        // A line of that hash among those the program knows; null: none.
        std::function<std::shared_ptr<const signalling::sim::Line>(const std::string& hash)> line_of;
        // The route's line built from the installed game; none: there is no game to build it from.
        std::function<signalling::sim::LineResult(const std::string& route)> build;
    };

    void draw(const Host& host, const Fonts& fonts, double time, double dt, bool still);
    void show_list() { list_open_ = true; }
    void report(std::string signal); // the form, for this signal (its key; empty: to be chosen)
    // A file's text looked at, once its line is found. `name`: the file's.
    void look(std::string text, std::string name);
    // Is it one to look at (a case, a snapshot of a line that is not the trainer's own)?
    [[nodiscard]] static bool looks_like_case(std::string_view text) { return signalling::is_case(text) || signalling::is_world_snapshot(text); }
    [[nodiscard]] std::optional<CaseReview::GoOn> take_go_on() { return review_ ? review_->take_go_on() : std::nullopt; }
    void close_review() { review_.reset(); }
    [[nodiscard]] bool reviewing() const noexcept { return review_ != nullptr; }
    [[nodiscard]] bool focused() const noexcept { return review_ && review_->focused(); }
    // For a script (case_review.hpp, perform; "list", "report:<signal>", "send:<words>", "now", "open:<file>").
    void perform(const Host& host, const std::string& action);
    [[nodiscard]] bool busy() const noexcept { return line_job_.valid() || (review_ && !review_->ready()) || waiting_; }

private:
    void find_line(const Host& host);
    void begin(const Host& host, std::shared_ptr<const signalling::sim::Line> line, std::string note);
    void answers(const Host& host);
    void list_window(const Host& host, const Fonts& fonts, double time);
    void report_window(const Host& host);
    void send(const Host& host);
    void say(std::string text, bool good);
    void keep_line(const Host& host, const signalling::sim::Line& line); // its texts beside the files
    [[nodiscard]] std::shared_ptr<const signalling::sim::Line> kept_line(const Host& host, const std::string& hash) const;

    bool list_open_ = false, list_was_ = false;
    std::vector<signalling::CaseHead> server_;
    bool server_told_ = false;
    bool waiting_ = false; // an answer of the server's is due
    std::string said_;
    bool good_ = true;
    struct File {
        std::filesystem::path path;
        std::string name;
        std::uint64_t bytes = 0;
    };
    std::vector<File> files_;
    double files_at_ = -100.0;

    bool report_open_ = false;
    signalling::StationId report_station_ = signalling::StationId::none;
    signalling::SignalId report_signal_ = signalling::SignalId::none;
    std::string report_asked_;
    char words_[402] = "";
    int expected_ = 0; // 0: not said; then case_aspects()
    std::string reported_; // the file the server made of it

    // A text on its way to be looked at.
    std::string text_, name_;
    std::future<signalling::sim::LineResult> line_job_;
    std::string line_hash_, line_route_;
    bool find_ = false;

    std::unique_ptr<CaseReview> review_;
};

} // namespace openrts::dispatch
