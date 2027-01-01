// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A track of a stretch with the semi-automatic block as a station's desk has it: the lamp that burns, in words, and
// what its buttons do now (signalling/state.hpp, LineBlock).

#include <openrts/dispatch/blocks.hpp>
#include <openrts/signalling/commands.hpp>
#include <openrts/signalling/state.hpp>

#include <optional>
#include <string>

namespace openrts::dispatch {

struct LineBlockView {
    const char* word = ""; // the lamp, or what is waited for
    Tone tone = Tone::normal;
    bool receiving = false; // the train, or the consent, is this station's to receive by
    bool closed = false;    // from the exit's opening to the arrival
    bool idle = false;      // no consent either way
    bool ours = false;      // the station has something to answer: a consent asked of it, a train that is in
    bool waits = false;     // it has asked itself, and waits
    struct Button {
        const char* text = "";
        signalling::BlockSignal signal = signalling::BlockSignal::ask;
        bool can = false;
    };
    Button first, second;    // the consent of the neighbour; its own consent and the arrival
    bool artificial = false; // the arrival can only be the artificial one
};
// `out`: the way the station sends by the track.
[[nodiscard]] LineBlockView line_block_view(const signalling::StretchTrackState& track, int out);

// The words of a signal in an action: "desk.lineblock:<stretch>:<track>:consent".
[[nodiscard]] const char* block_signal_word(signalling::BlockSignal signal);
struct BlockAction {
    std::size_t stretch = 0, track = 0;
    signalling::BlockSignal signal = signalling::BlockSignal::ask;
};
[[nodiscard]] std::optional<BlockAction> block_action(const std::string& text); // "<stretch>:<track>:<word>"

} // namespace openrts::dispatch
