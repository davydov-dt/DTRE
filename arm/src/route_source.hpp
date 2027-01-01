// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A real route of the game as the trainer's line (docs/native-signalling-implementation.md,
// "The trainer on a real route"): the route's track and signals read from the game's folder, the
// stations derived and their diagrams laid out, the interlocking built: the same way the server
// goes with --signalling-route (signalling/route_line.hpp), with no server and no file between.

#include <openrts/signalling/sim/line.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace openrts::arm {

// The routes of a game's folder: the folders of its ROUTES that hold a track database.
[[nodiscard]] std::vector<std::string> list_routes(const std::filesystem::path& root);

// The route's line; `note`: what was built and how long it took, in the interface's language.
// Nothing is written into the game's folder. Safe to call off the window's thread.
[[nodiscard]] signalling::sim::LineResult open_route(const std::filesystem::path& root, const std::string& route, std::string& note);

} // namespace openrts::arm
