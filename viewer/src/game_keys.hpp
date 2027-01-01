// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The keys the game answers itself, for the script mods' keys
// (docs/mods-api.md §6.13): a mod's key on one of them is not run, the
// game's goes first, and the "Scripts" window says which game key it is
// (decided 2026-12-18: a mod's key on B must not release the brakes along
// with its own action). Keep the list in step with window_viewer.cpp's
// scene_input and the windows' keys when a game key is added.
//
// A locomotive's DLL reads the keyboard itself (GetAsyncKeyState): a key
// its cab's .sd does not list may reach it all the same; those are not
// known here.
namespace openrts::viewer {

struct GameKey {
    int key = 0;      // GLFW key code
    int mods = 0;     // GLFW_MOD_* the game takes it with
    int mask = 0;     // the modifiers it minds: 0 any, the game answers the key whatever else is held
    std::string what; // what the game does with it (translated)
};

// The game's own keys in the key layout chosen now (key_layout.hpp): the
// camera's, the engineer's, the information windows', the chat's and the
// radio's, a locomotive's without a DLL.
[[nodiscard]] std::vector<GameKey> own_game_keys();

// The player's cab's keys (AssignKey texts and what each works) as game
// keys: Shift and Ctrl minded, Alt not, as the cab takes them.
[[nodiscard]] std::vector<GameKey> cab_game_keys(const std::vector<std::pair<std::string, std::string>>& cab_keys);

// The game key that `key` pressed with `mods` sets off; nullptr: none.
[[nodiscard]] const GameKey* game_key_hit(const std::vector<GameKey>& keys, int key, int mods);

} // namespace openrts::viewer
