// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "game_keys.hpp"

#include "key_layout.hpp"
#include "legacy_cab.hpp"
#include "ui_text.hpp"

#ifdef OPENRTS_HAS_GLFW
#include <GLFW/glfw3.h>
#endif

namespace openrts::viewer {

#ifdef OPENRTS_HAS_GLFW
namespace {

constexpr int all_mods = GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT;

} // namespace
#endif

std::vector<GameKey> own_game_keys() {
    std::vector<GameKey> out;
#ifdef OPENRTS_HAS_GLFW
    // Most of the game's keys are read whatever else is held (scene_input's
    // pressed() and down()): any modifiers.
    const auto any = [&out](const int key, const char* what) { out.push_back({.key = key, .mods = 0, .mask = 0, .what = tr(what)}); };
    const auto with = [&out](const int key, const int mods, const char* what) { out.push_back({.key = key, .mods = mods, .mask = all_mods, .what = tr(what)}); };
    // The camera and the world.
    for (const int k : {GLFW_KEY_W, GLFW_KEY_A, GLFW_KEY_S, GLFW_KEY_D, GLFW_KEY_Q, GLFW_KEY_E}) any(k, "the free camera; on foot: walking");
    any(GLFW_KEY_CAPS_LOCK, "the mouse lock");
    with(GLFW_KEY_F, GLFW_MOD_CONTROL, "from the cab to the free camera and back");
    any(GLFW_KEY_V, "the camera follows the train");
    any(GLFW_KEY_T, "the track diagram; with Ctrl: Track control's teleport");
    any(GLFW_KEY_L, "switch and signal labels");
    any(GLFW_KEY_F10, "renderer: RTS / experimental");
    any(GLFW_KEY_PAUSE, "pause");
    any(GLFW_KEY_F1, "pause");
    any(GLFW_KEY_ESCAPE, "the menu: saves, settings, the track map, the exit");
    any(GLFW_KEY_KP_ADD, "field of view narrower / wider, as RTS (15..90 degrees)");
    any(GLFW_KEY_KP_SUBTRACT, "field of view narrower / wider, as RTS (15..90 degrees)");
    with(GLFW_KEY_KP_ADD, GLFW_MOD_CONTROL, "in a scenario: the whole game faster / slower (up to x48); without one: the clock on / back");
    with(GLFW_KEY_KP_SUBTRACT, GLFW_MOD_CONTROL, "in a scenario: the whole game faster / slower (up to x48); without one: the clock on / back");
    any(GLFW_KEY_KP_MULTIPLY, "field of view back as it started, the zoom off");
    with(GLFW_KEY_0, GLFW_MOD_CONTROL, "field of view back as it started, the zoom off");
    // The engineer.
    any(GLFW_KEY_ENTER, "the engineer: a door, a window, the chair; with Alt: full screen");
    any(GLFW_KEY_KP_ENTER, "the engineer: a door, a window, the chair; with Alt: full screen");
    for (const int k : {GLFW_KEY_UP, GLFW_KEY_DOWN, GLFW_KEY_LEFT, GLFW_KEY_RIGHT}) any(k, "walk, run, slower");
    if (key_layout() == KeyLayout::rts) {
        any(GLFW_KEY_KP_0, "open the window");
        any(GLFW_KEY_KP_1, "lean out");
        any(GLFW_KEY_KP_2, "the flashlight on / off");
        any(GLFW_KEY_KP_3, "the car menu at the coupling or bogie under the cursor (outside)");
        any(GLFW_KEY_KP_4, "the time of day on the screen");
        any(GLFW_KEY_KP_5, "the tape");
        any(GLFW_KEY_KP_7, "a scenario's stop: start the boarding of the passengers");
        with(GLFW_KEY_EQUAL, GLFW_MOD_CONTROL, "in a scenario: the whole game faster / slower (up to x48); without one: the clock on / back");
        with(GLFW_KEY_MINUS, GLFW_MOD_CONTROL, "in a scenario: the whole game faster / slower (up to x48); without one: the clock on / back");
        any(GLFW_KEY_KP_DIVIDE, "on foot outside: walk through the world's objects / collide with them again");
    } else {
        any(GLFW_KEY_MINUS, "open the window; with Shift: the time of day on the screen; with Ctrl: slower time or the clock back");
        any(GLFW_KEY_EQUAL, "lean out; with Shift or Ctrl: walking through objects, the boarding; with Ctrl+Shift: faster time or the clock on");
        any(GLFW_KEY_GRAVE_ACCENT, "the car menu, the flashlight, the tape");
    }
    // The cabs' КЛУБ keypad (the digits, *, /, Enter) where a cab has one.
    for (int k = GLFW_KEY_KP_0; k <= GLFW_KEY_KP_9; ++k) any(k, "the КЛУБ's keypad in a cab that has one");
    any(GLFW_KEY_KP_DIVIDE, "the КЛУБ's keypad in a cab that has one");
    any(GLFW_KEY_KP_DECIMAL, "the VR view centred");
    // The information windows.
    any(GLFW_KEY_F2, "quick save");
    any(GLFW_KEY_F3, "the view from the train's ends");
    any(GLFW_KEY_F4, "the drive card; with Ctrl: the track's profile");
    any(GLFW_KEY_F5, "the train's cars; with Ctrl: the limits");
    any(GLFW_KEY_F6, "the stations ahead; with Ctrl: the view saved for a bug report");
    any(GLFW_KEY_F7, "platform and siding names, signal names, Track control");
    any(GLFW_KEY_F8, "the scenario's menu: reports");
    any(GLFW_KEY_F9, "the speed recorder tape");
    any(GLFW_KEY_F11, "the scenario's window: its messages; with Ctrl: the САВПЭ's timetable");
    any(GLFW_KEY_F12, "settings for developers and the inspector (the map's objects)");
    // The network game: the chat, the voice, the radio call.
    any(GLFW_KEY_TAB, "the chat");
    any(GLFW_KEY_BACKSPACE, "talk on the radio (when it is the chosen key)");
    any(GLFW_KEY_DELETE, "a call on the radio; with Shift: the radio's channel");
    any(GLFW_KEY_INSERT, "a call on the radio; in VR: the view centred");
    // A locomotive without a DLL (and Track control's test trains).
    any(GLFW_KEY_HOME, "throttle");
    any(GLFW_KEY_END, "throttle");
    any(GLFW_KEY_PAGE_UP, "reverser");
    any(GLFW_KEY_PAGE_DOWN, "reverser");
    any(GLFW_KEY_RIGHT_BRACKET, "driver's brake valve (395)");
    any(GLFW_KEY_LEFT_BRACKET, "driver's brake valve (395)");
    any(GLFW_KEY_PERIOD, "independent brake");
    any(GLFW_KEY_COMMA, "independent brake");
    any(GLFW_KEY_K, "EP brake on / off");
    any(GLFW_KEY_SPACE, "horn");
    any(GLFW_KEY_X, "sand");
    any(GLFW_KEY_B, "whistle on / off");
    any(GLFW_KEY_P, "pantographs down / up");
    any(GLFW_KEY_Y, "left / right doors (standing)");
    any(GLFW_KEY_U, "left / right doors (standing)");
#endif
    return out;
}

std::vector<GameKey> cab_game_keys(const std::vector<std::pair<std::string, std::string>>& cab_keys) {
    std::vector<GameKey> out;
#ifdef OPENRTS_HAS_GLFW
    for (const auto& [text, what] : cab_keys) {
        const auto key = parse_cab_key(text);
        if (!key.key) continue;
        out.push_back({.key = key.key,
                       .mods = (key.shift ? GLFW_MOD_SHIFT : 0) | (key.ctrl ? GLFW_MOD_CONTROL : 0),
                       .mask = GLFW_MOD_SHIFT | GLFW_MOD_CONTROL,
                       .what = trf("the cab's %s", what.empty() ? text.c_str() : what.c_str())});
    }
#endif
    return out;
}

const GameKey* game_key_hit(const std::vector<GameKey>& keys, const int key, const int mods) {
    for (const auto& k : keys)
        if (k.key == key && (mods & k.mask) == k.mods) return &k;
    return nullptr;
}

} // namespace openrts::viewer
