// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "controls_help.hpp"

#include "gamepad.hpp"
#include "key_layout.hpp"
#include "ui_text.hpp"

#include <string>
#include <string_view>

#ifdef OPENRTS_HAS_IMGUI
#include <GLFW/glfw3.h>
#include <imgui.h>
#endif

namespace openrts::viewer {

#ifdef OPENRTS_HAS_IMGUI
namespace {

// A section: its title, then a table of keys and what they do.
bool begin_section(const char* title, const char* id) {
    ImGui::Spacing();
    ImGui::SeparatorText(tr(title));
    constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable(id, 2, flags)) return false;
    ImGui::TableSetupColumn("##keys", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.5f);
    ImGui::TableSetupColumn("##action", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

// `keys` and `action` are the English texts (translated here).
void row(const char* keys, const char* action) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextWrapped("%s", tr(keys));
    ImGui::TableSetColumnIndex(1);
    ImGui::TextWrapped("%s", tr(action));
}

void note(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", tr(text));
    ImGui::PopStyleColor();
}

} // namespace
#endif

void draw_controls_help() {
#ifdef OPENRTS_HAS_IMGUI
    const char* layout = key_layout() == KeyLayout::rts ? tr("RTS (Num0 / Num1)") : tr("openRTS (no numeric keypad)");
    ImGui::TextWrapped("%s", trf("Key layout: %s (Settings, \"Keys\").", layout).c_str());

    if (begin_section("Camera and world", "##controls_camera")) {
        row("RMB + mouse", "look around");
        row("Caps Lock / side button (back)", "mouse lock: the cursor hides and the view turns with the mouse; the dot in the middle clicks the cab's controls; again: off");
        row("Mouse wheel (hold)", "Zoom while held (let go: back)");
        row("W A S D", "move the free camera");
        row("Q / E", "down / up");
        row("Shift", "faster");
        row("Wheel", "the free camera's speed");
        row("F", "free / orbit camera");
        row("Ctrl+F", "from the cab (or on foot) to the free camera; again: back into the cab (without one, or the dispatcher: on foot where the camera is)");
        row("V", "the camera follows the train");
        row("T", "track diagram (yellow lines) on / off, for developers (Settings, \"For developers\")");
        row("L", "switch and signal labels");
        row("Ctrl+Num*", "objects' bounds from their .sd (ESD_Bounding_Box, ESD_Complex) and the pickups' loading zones, each point with its place on the track: for checking a route (as in RTS)");
        row("F10", "renderer: RTS / experimental");
        row("F1", "photo mode: the world stands, the HUD hides, the camera flies; Esc leaves");
        row("Ctrl+S", "a screenshot into DTRE_SCREENSHOTS (photo mode)");
        row("Pause", "pause");
        row("Alt+Enter", "full screen / window");
        ImGui::EndTable();
    }

    if (begin_section("Locomotive without a DLL (openRTS only)", "##controls_train")) {
        row("Home / End", "throttle");
        row("Page Up / Page Down", "reverser");
        row("] / [", "driver's brake valve (395)");
        row(". / ,", "independent brake");
        row("K", "EP brake on / off");
        row("Space (hold)", "horn");
        row("B", "whistle on / off");
        row("X (hold)", "sand");
        row("P", "pantographs down / up");
        row("Y / U", "left / right doors (standing)");
        ImGui::EndTable();
    }

    if (begin_section("Engineer and cab", "##controls_cab")) {
        row("Enter", "in the chair: rise at the desk and sit back / sit down / open a door / climb up");
        row("E / Shift+E (openRTS layout)", "on foot: E does what Enter does (a door, the window, the chair, a switch at hand); Shift+E what Ctrl+Enter does (climb in, go out, go through, a ladder)");
        row("Ctrl+Enter", "get up from the chair, step into the gangway; at a door outside: climb up");
        row("Arrows, Shift, End", "walk, run, slower");
        row("W A S D", "Walk on W A S D while standing (seated: the cab's keys)");
        row("C (hold)", "crouch (on foot)");
        row(walk_collision_key_name(), "on foot outside: collide with objects / walk through them");
        row(window_key_name(), "open the window");
        row(head_out_key_name(), "lean out");
        row(car_menu_key_name(), "the car menu at the coupling or bogie under the cursor (outside)");
        row(key_layout() == KeyLayout::rts ? "Ctrl+Num3" : "Alt+`", "Unload a pickup (the car menu)");
        row(flashlight_key_name(), "the flashlight on / off");
        row(clock_key_name(), "the time of day on the screen / off (shown anyway while time runs faster)");
        row(tape_key_name(), "the tape (RTS_TAPES, read by RTS's lenta.xls): start on the locomotive driven / stop");
        if (key_layout() == KeyLayout::rts) row("Num5", "which locomotive the tape records");
        row("F12", "settings for developers and the inspector (the map's objects)");
        row("RMB + mouse", "look around");
        row("Mouse", "click: a control; wheel: a handle one position (not buttons and switches); drag: handles and blinds");
        row("F3", "view from the last car, the first, then the cab; a click on a car in the free camera orbits that car; the wheel nearer, Ctrl+wheel zoom");
        row("Wheel at the chair", "off the controls: the head nearer to what the cursor points at, or back");
        row("Wheel on a screen", "the eye up close to the cab's screen under the cursor, reading it; the wheel back lets it go");
        row("Ctrl+wheel", "zoom (in the cab too)");
        row("Num+ / Num-", "field of view narrower / wider, as RTS (15..90 degrees)");
        row("Num* / Ctrl+0", "field of view back as it started, the zoom off, the eye back from a screen");
        row("Alt", "captions of the cab's controls");
        ImGui::EndTable();
    }

    if (begin_section("Information (as in RTS)", "##controls_info")) {
        row("Esc", "the menu: saves, settings, the track map, the exit");
        row("Shift+Esc", "the openRTS panel and the DLL cab window: show / hide");
        row("F2", "quick save");
        row("Ctrl+F2", "Console: the game's messages, warnings and errors");
        row("F4", "the driver's summary: moving or standing, speed and limit, pressures, the next signal and platform, the time");
        row("F5", "the train's cars; again: the next page");
        row("Shift+F5", "the train as a whole");
        row("Ctrl+F5", "speed limits and the kilometre");
        row("Ctrl+F4", "the track's profile at the top: the grade, the kilometres, the limits, the signals and the stations; again with the crossings and the route's КТСМ / УКСПС, again off; the wheel over it changes the span, a drag shifts it, a double click puts it back (openRTS)");
        row("F6", "the stations ahead and the sidings (yellow); in a scenario with a timetable, the timetable");
        row(board_key_name(), "a scenario's stop: start the boarding of the passengers");
        row("F7", "platform and siding names");
        row("Ctrl+F7", "signal names");
        row("Ctrl+Alt+F7", "the Track control window");
        row("Ctrl+T", "Track control: teleport to the cursor");
        row("F11", "the scenario's window: its messages");
        row("Ctrl+F11", "the САВПЭ's timetable while driving: the stops, their times, the next one, late or early (openRTS)");
        row("F8", "the scenario's menu: reports");
        row("Ctrl+F9", "the speed recorder tape: the tapes drawn as on a 3SL-2M's paper (openRTS)");
        row("Ctrl+R", "Registration cassette: insert / extract");
        row("Ctrl+F6", "save the view for a bug report");
        ImGui::EndTable();
    }
    if (begin_section("Network game", "##keys_network")) {
        row("Tab", "the chat's line; Enter sends it to everyone, /л <nick> <text> to one player");
        row("Mouse side button (forward)", "held: talk on the radio (or Backspace, or the right Ctrl: the chat's \"Voice settings\")");
        row("Right Ctrl", "held: talk aloud, not on the radio: heard within 50 m (another key: the chat's \"Voice settings\")");
        // The key's own name ("Delete" alone is the editor's "Удалить").
        row("Delete / Insert", "a call on the radio: its tone at those who would hear you, \"Calling: …\" on their screens (Delete; "
                               "Insert or the chat's \"Radio call\" alone: its \"Voice settings\")");
        row("Shift + Delete", "the radio's channel: train or station (shunting) one, for your talks and calls");
        ImGui::EndTable();
    }
    if (begin_section("Gamepad (as the keyboard and the mouse)", "##keys_gamepad")) {
        // As the game took them at its start (viewer_state.ini's gamepad_*).
        static const auto bindings = remembered_pad_bindings();
        for (std::size_t i = 0; i < pad_controls; ++i) {
            const auto& b = bindings[i];
            if (b.kind == PadTarget::Kind::none) continue;
            std::string action;
            if (b.kind == PadTarget::Kind::mouse) {
                switch (b.code) {
                case 0: action = tr("the left mouse button: a tap clicks, held holds; held with RT / LT the wheel (a handle a position, no click), with the right stick a drag"); break;
                case 1: action = tr("the right mouse button"); break;
                case 2: action = tr("the mouse wheel held: with RT / LT the zoom"); break;
                case 3: action = tr("the mouse's back side button (the mouse lock)"); break;
                default: action = tr("the mouse's forward side button (held: the radio)"); break;
                }
            } else if (b.code == GLFW_KEY_CAPS_LOCK) {
                action = tr("Caps Lock: the mouse lock (the right stick turns the view)");
            } else if (b.code == GLFW_KEY_ESCAPE) {
                action = tr("Esc: the menu");
            } else {
                action = trf("the key %s", pad_target_name(b).c_str());
            }
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            // The buttons' own names (A, LB, View) as printed on the pad; the D-pad's in words.
            const char* label = pad_control_name(static_cast<PadControl>(i));
            ImGui::TextUnformatted(std::string_view(label).starts_with("D-pad") ? tr(label) : label);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", action.c_str());
        }
        row("Right stick", "the mouse: in the mouse lock the view (a control in hand: drags it), else the cursor");
        row("Left stick", "the arrows: walk");
        ImGui::EndTable();
        note("The keys are RTS's cabs': A / D the controller, ; / ' the driver's brake valve, [ / ] the independent brake, W / S the reverser, "
             "M the vigilance button, Space the horn, X the sand. Another key: viewer_state.ini's gamepad_<control> (gamepad_rt=A, "
             "gamepad_y=Ctrl+F5, gamepad_x=none; the controls: a b x y lb rb back start l3 r3 up down left right lt rt).");
    }
#endif
}

} // namespace openrts::viewer
