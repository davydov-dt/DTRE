// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// All that a signal head can show: its script run with every answer the route may give it (the way set or not, the
// block, `enabled`, the aspect of the next signal). openRTS's own signalling lights a mast's lamps and tells the
// scripts of its neighbours the aspect the mast's own script has with those lamps (docs/signalling-file.md).

#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/signal_script.hpp>

#include <cstdint>
#include <vector>

namespace openrts::simulation {

struct SignalOutcome {
    int aspect = 0;     // formats::SignalAspect
    int draw_state = 0; // the draw state's own number
    // m/s, -1 none: a script gets the table's by def_draw_state alone, one that sets the draw state itself leaves none.
    // Of several with the same lamps and aspect, the lowest.
    float speed = -1.0f;
    bool way = false;   // it can be so with the way set (route_set) ...
    bool no_way = false; // ... and with it not set
    // By the type's table of aspects alone, never by the script: the white of a shunting signal whose script leaves it
    // to the dispatcher.
    bool by_table = false;
    friend bool operator==(const SignalOutcome&, const SignalOutcome&) = default;
};

// `features`: the head's sig_feature bits. `script` may be null: the type's table alone. A run that leaves the draw
// state as it was is no outcome (a few scripts forget it: what burns then is what burnt before).
[[nodiscard]] std::vector<SignalOutcome> signal_outcomes(const formats::SignalType& type, const formats::SignalScript* script, std::uint32_t features);

} // namespace openrts::simulation
