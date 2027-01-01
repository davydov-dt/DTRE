// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

namespace openrts::viewer::exit_code {

inline constexpr int success = 0;
inline constexpr int content_failed = 2;   // shape, route or ACE file could not be loaded
inline constexpr int device_failed = 3;    // no WebGPU adapter/device
inline constexpr int upload_failed = 4;    // headless texture upload failed
inline constexpr int platform_failed = 5;  // GLFW unavailable or failed to initialise
inline constexpr int window_failed = 6;
inline constexpr int surface_failed = 7;
inline constexpr int renderer_failed = 8;  // renderer, overlay or scene GPU setup failed
inline constexpr int network_failed = 9;   // the server could not be joined (its "status:" line says why)
inline constexpr int server_gone = 10;     // the network game's server stopped, or the connection to it broke
inline constexpr int device_lost = 11;     // the graphics device was lost while running (renderer::device_lost)
inline constexpr int quit_game = 12;       // the menu's "Quit the game": the start menu closes too
inline constexpr int gpu_busy = 13;        // a benchmark not started: other programs use the video card (--benchmark-ignore-busy)

} // namespace openrts::viewer::exit_code
