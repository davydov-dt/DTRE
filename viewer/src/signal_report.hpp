// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <openrts/net/v2/messages.hpp>
#include <openrts/simulation/signals.hpp>

namespace openrts::viewer {

// A signal that shows a wrong light, reported by the driver in a network game (docs/server.md,
// "A wrong signal reported"): the signal ahead of him, another of those ahead by the list, or the one
// he clicked on the map; his words and what he expected there. The server keeps it with the last
// minutes of its line; nothing of him goes with it.
class SignalReportWindow {
public:
    using Name = std::function<std::string(std::uint32_t object)>;
    using Send = std::function<bool(const net::v2::SignalReport& report)>;

    // `object`: the signal it is about (into SignalSystem::objects()); none: the nearest ahead.
    void open(std::optional<std::uint32_t> object);
    void answer(const net::v2::SignalAnswer& answer);
    // `linked`: a server that takes such reports is there; `ahead`: the signals ahead of his train, the nearest first.
    void draw(double now, bool linked, const simulation::SignalSystem* signals, const std::vector<simulation::SignalPosition>& ahead, const Name& name, const Send& send);
    // An automated run's: the words given and sent as by its button.
    void send_words(const std::string& words) { asked_words_ = words; }

private:
    enum class State : std::uint8_t { none, waits, taken, refused };
    bool open_ = false;
    std::optional<std::uint32_t> object_;
    bool chosen_ = false; // by him: the train's way ahead does not change it
    int expected_ = 0;    // 0: not said, else into case_aspects(), one up
    char words_[512] = {};
    State state_ = State::none;
    std::string said_;
    double sent_at_ = 0.0;
    std::optional<std::string> asked_words_;
};

} // namespace openrts::viewer
