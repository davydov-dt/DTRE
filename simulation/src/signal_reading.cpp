// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/signal_reading.hpp>

namespace openrts::simulation {

const formats::SignalDrawState* head_picture(const SignalHead& head) {
    if (!head.type || head.draw_state < 0.0f) return nullptr;
    const auto draw = static_cast<std::uint32_t>(head.draw_state);
    const formats::SignalDrawState* picture = nullptr;
    for (const auto& candidate : head.type->draw_states)
        if (candidate.index == draw) picture = &candidate;
    return picture;
}

void StrongestHead::add(const SignalHead& head) {
    if (!head.type || head.type->function != formats::SignalFunction::normal) return;
    const int number = reading_of(head).number();
    if (number > number_ || (number == number_ && head_ && head_dark(*head_))) {
        number_ = number;
        head_ = &head;
    }
}

} // namespace openrts::simulation
