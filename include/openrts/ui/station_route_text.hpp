// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <openrts/ui/text.hpp>

// A station route that stands set already, in the dispatchers' lists: the server's window and console,
// the game's console panel.
namespace openrts::ui {

// By whom, as net::ConsoleRouteChoice::standing counts them; empty: it is not set.
[[nodiscard]] inline const char* standing_route_words(const unsigned by) {
    switch (by) {
    case 1: return tr("set from the АРМ");
    case 2: return tr("set on the map");
    case 3: return tr("the train has it");
    default: return "";
    }
}

} // namespace openrts::ui
