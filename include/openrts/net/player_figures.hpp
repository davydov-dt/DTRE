// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Another player's figure between the words of it (v2::PlayerBody, four a
// second at most): where it stands now, how it walks. Drawn a little behind,
// so there is a next word to walk to; a figure not heard of for long, or
// told to be none (the free camera), is not drawn at all.

#include <deque>
#include <optional>

#include <openrts/net/v2/messages.hpp>

namespace openrts::net {

class FigureTrail {
public:
    static constexpr double every = 0.25;    // a moving figure is told so often, s
    static constexpr double delay = 0.30;    // drawn so far behind, s
    static constexpr double silence = 11.0;  // unheard of for so long: gone (it is told every 5 s)
    static constexpr double jump = 8.0;      // a longer way between two words: put there, not walked, m

    // `now`: s of any steady clock, the same as at()'s.
    void told(const v2::PlayerBody& body, double now);

    struct Shown {
        v2::PlayerBody body;      // its place and heading as they are now
        double speed = 0.0;       // over the ground or the floor, m/s
    };
    // None: no figure.
    [[nodiscard]] std::optional<Shown> at(double now) const;

private:
    struct Word {
        double time{};
        v2::PlayerBody body;
    };
    std::deque<Word> words_;
};

// The way from a to b, m, both on the ground or both in one car; nothing
// between a place on the ground and one in a car, or in two cars.
[[nodiscard]] std::optional<double> way_between(const v2::PlayerBody& a, const v2::PlayerBody& b) noexcept;

} // namespace openrts::net
