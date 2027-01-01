// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The interlocking's АРМ in the game's console mode (--mp-console;
// docs/native-signalling-implementation.md, "The console mode in the game"):
// the same workplace as openrts-arm's (dispatch/workplace.hpp) in a window of
// the game, on the line of the server the game is connected to. The game's
// own console (the map, the players, the chat, the voice) stays as it is:
// this is one more window, opened by its button.
//
// The interlocking's messages (protocol v2, types 48 to 79) go by the game's
// own connection (NetSession::take_signalling, send_signalling); the server
// takes this console onto its line when the window is first opened.

#include <memory>
#include <string>

namespace openrts::viewer {

class NetSession;

class ArmConsole {
public:
    ArmConsole();
    ~ArmConsole();
    ArmConsole(const ArmConsole&) = delete;
    ArmConsole& operator=(const ArmConsole&) = delete;

    // Once a frame of a console's game, inside the ImGui frame: the button
    // and, once asked for, the workplace's window. server: the server's
    // address as the windows name it.
    void draw(NetSession& net, const std::string& server);
    // Esc is the workplace's now (a route being picked there), not the game's menu's.
    [[nodiscard]] bool takes_escape() const;

    // This game is a console's: its window (window_viewer.cpp) turns ImGui's
    // docking on and loads the АРМ's fonts. Said before the window is made.
    static void set_mode(bool on);
    [[nodiscard]] static bool mode();
    // The interface's fonts with the АРМ's (dispatch::load_fonts) into the
    // current ImGui atlas, in place of ui::load_fonts().
    static void load_fonts();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::viewer
