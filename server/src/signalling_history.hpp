// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The history of the interlocking on the server's route (docs/server.md,
// "The history"): the last five minutes of the line, kept always
// (signalling/history.hpp), and beside them what the route's own signals
// showed. It only looks.

#include "signalling_masts.hpp"

#include <openrts/signalling/history.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openrts::server {

class SignallingHistory {
public:
    // `signals`: null: the route's signals are not the server's to run, only the interlocking is kept.
    SignallingHistory(const signalling::World& world, const signalling::RouteBinding& binding, const simulation::SignalSystem* signals, std::int64_t start_s);

    [[nodiscard]] signalling::History& kept() noexcept { return history_; }
    [[nodiscard]] const signalling::History& kept() const noexcept { return history_; }
    [[nodiscard]] const RouteMasts* masts() const noexcept { return masts_.get(); }
    [[nodiscard]] const RouteMasts::Mast* mast(signalling::SignalId signal) const;

    // After the game followed the interlocking.
    void look();

    [[nodiscard]] std::string status() const; // for the console

private:
    const signalling::World& world_;
    signalling::History history_;
    std::unique_ptr<RouteMasts> masts_;
    std::vector<signalling::GameSignal> last_; // by mast: as it was told, what the script went by left out
    std::vector<char> told_;
    signalling::Tick next_look_ = 0;
    std::uint64_t looks_ = 0;
    double look_ms_ = 0.0, look_ms_max_ = 0.0;
};

// Plays the record again and says whether it came to the same state: for the console, beside the server's step.
[[nodiscard]] std::string repeat_text(const signalling::HistoryRecord& record);

} // namespace openrts::server
