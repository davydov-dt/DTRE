// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The dispatchers' consoles' texts by their groups of screens, joined by
// dispatch_texts() (text_dispatch.cpp).

#include "text_tables.hpp"

namespace openrts::ui {

[[nodiscard]] std::span<const TextPair> dispatch_dsp_texts(); // the ДСП's console (sheets 02-12)
[[nodiscard]] std::span<const TextPair> dispatch_queue_texts(); // the queue, the switches, the big station and the views (sheets 13-19, 46, 47, 49)
[[nodiscard]] std::span<const TextPair> dispatch_auto_texts(); // auto working, diagnostics and the server's profile (sheets 30-37, 48)
[[nodiscard]] std::span<const TextPair> dispatch_author_texts(); // the signals' editor and the topology (sheets 38-45)
[[nodiscard]] std::span<const TextPair> dispatch_line_texts(); // the ДНЦ's line (sheets 20-24)
[[nodiscard]] std::span<const TextPair> dispatch_graph_texts(); // the ГИД, the train graph (sheets 25-29, 50, 51)
[[nodiscard]] std::span<const TextPair> signalling_texts(); // the interlocking, the simulator and its windows (signalling/, the АРМ's --sim)
[[nodiscard]] std::span<const TextPair> hump_texts(); // a hump yard: its duty officer's console, the humping on the server
[[nodiscard]] std::span<const TextPair> timetables_texts(); // the timetables' library (timetables/)
[[nodiscard]] std::span<const TextPair> diagram_texts(); // the station diagrams' builder and openrts-signalling (diagram/, stage 1a)

} // namespace openrts::ui
