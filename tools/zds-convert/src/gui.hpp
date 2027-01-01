// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openrts-zds-convert's window (started with no arguments): a ZDSimulator
// route from Steam, the RTS folder (the menu's, else the registry's), the
// sky of one of its routes, the place on the MSTS map, where the route goes
// (openRTS's mod or RTS's ROUTES), and the conversion. Drawn with the start
// menu's look (viewer/src/menu_style.hpp); its choices kept in
// viewer_state.ini as zds_*.

namespace openrts::zds {

// Runs the window till it is closed; the program's exit code. `capture`: a
// file the window is drawn into after a second, then it closes (a smoke
// test).
[[nodiscard]] int run_window(const char* capture = nullptr);

} // namespace openrts::zds
