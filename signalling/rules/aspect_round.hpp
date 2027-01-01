// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// All the signals of a line at once (situation.cpp): what the World asks the aspect table at every tick.

#include <openrts/signalling/aspect_table.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace openrts::signalling {

// What all the signals of a line show, asked together at every tick: the same answers as indication()'s, with the
// questions of the line itself asked once and the routes put by their signals first.
class AspectRound {
public:
    AspectRound(std::shared_ptr<const AspectTable> table, const Infrastructure& in);
    [[nodiscard]] const AspectTable& table() const noexcept { return *table_; }
    // `state`'s routes stay where they are till the last aspect() of the round.
    void begin(const State& state);
    [[nodiscard]] Aspect aspect(SignalId signal) const;

private:
    friend struct SignalNow;
    std::shared_ptr<const AspectTable> table_;
    const Infrastructure& in_;
    const State* state_ = nullptr;
    // By signal, in the table's trees, past what never changes (its kind, whether a block ends at it); `closed`: with
    // no route set from it besides, as most of them are at any moment.
    struct Start {
        std::uint16_t set = 0, closed = 0, reducing = 0;
    };
    std::vector<Start> start_;
    std::vector<const RouteInstance*> set_; // by signal: State::from_signal
    std::vector<SignalId> filled_;          // which of them there are
};

} // namespace openrts::signalling
