// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The semi-automatic block's row (line_block.hpp).

#include "line_block.hpp"

#include <openrts/ui/text.hpp>

#include <cstdlib>
#include <string_view>

namespace openrts::dispatch {

namespace sg = signalling;
using ui::tr;

LineBlockView line_block_view(const sg::StretchTrackState& t, const int out) {
    LineBlockView v;
    v.closed = t.taken();
    v.first = {tr("Ask for the consent"), sg::BlockSignal::ask, !t.taken() && !t.consent_for(out)};
    v.second = {tr("Give consent"), sg::BlockSignal::consent, !t.taken() && !t.consent_for(out)};
    if (t.taken()) {
        v.receiving = t.dir != out;
        v.tone = t.block == sg::LineBlock::arrived ? Tone::warn : Tone::error;
        v.word = v.receiving ? tr("on the way here") : tr("on the way from here");
        if (v.receiving) {
            v.ours = t.block == sg::LineBlock::arrived;
            v.second = {tr("Give the arrival"), sg::BlockSignal::arrival, v.ours};
            v.artificial = !v.ours;
        }
        return v;
    }
    if (t.block == sg::LineBlock::consent) {
        v.receiving = t.dir != out;
        v.word = v.receiving ? tr("consent given") : tr("consent received");
        v.tone = v.receiving ? Tone::warn : Tone::ok;
        if (v.receiving) v.second = {tr("Take the consent back"), sg::BlockSignal::withdraw, true};
    } else {
        v.idle = true;
        v.word = tr("free");
    }
    if (t.asked == out) {
        v.waits = true;
        v.word = tr("waits for consent");
        v.tone = Tone::warn;
        v.first = {tr("Ask no more"), sg::BlockSignal::withdraw, true};
    } else if (t.asked != 0) {
        v.ours = true;
        v.word = tr("consent is asked");
        v.tone = Tone::warn;
        v.second = {tr("Give consent"), sg::BlockSignal::consent, true};
    }
    return v;
}

const char* block_signal_word(const sg::BlockSignal signal) {
    switch (signal) {
    case sg::BlockSignal::ask: return "ask";
    case sg::BlockSignal::consent: return "consent";
    case sg::BlockSignal::withdraw: return "withdraw";
    case sg::BlockSignal::arrival: return "arrival";
    default: return "artificial_arrival";
    }
}

std::optional<BlockAction> block_action(const std::string& text) {
    BlockAction a;
    char* end = nullptr;
    a.stretch = std::strtoull(text.c_str(), &end, 10);
    if (!end || *end != ':') return std::nullopt;
    a.track = std::strtoull(end + 1, &end, 10);
    if (!end || *end != ':') return std::nullopt;
    const std::string_view word = end + 1;
    for (const auto signal : {sg::BlockSignal::ask, sg::BlockSignal::consent, sg::BlockSignal::withdraw, sg::BlockSignal::arrival, sg::BlockSignal::artificial_arrival})
        if (word == block_signal_word(signal)) {
            a.signal = signal;
            return a;
        }
    return std::nullopt;
}

} // namespace openrts::dispatch
