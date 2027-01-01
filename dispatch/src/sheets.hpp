// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The block kinds of the consoles' groups of screens, each in its own source
// (dispatch/src/sheets_*.cpp), all registered by register_sheet_blocks().

#include <openrts/dispatch/blocks.hpp>

namespace openrts::dispatch {

void register_dsp_blocks(); // the ДСП's console (sheets 02-12)
void register_queue_blocks(); // the queue, the switches, the big station and the views (sheets 13-19, 46, 47, 49)
void register_auto_blocks(); // auto working, diagnostics and the server's profile (sheets 30-37, 48)
void register_author_blocks(); // the signals' editor and the topology (sheets 38-45)
void register_line_blocks(); // the ДНЦ's line (sheets 20-24)
void register_graph_blocks(); // the ГИД, the train graph (sheets 25-29, 50, 51)

} // namespace openrts::dispatch
