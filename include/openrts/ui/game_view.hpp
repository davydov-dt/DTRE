// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where the game's picture lies on the window this frame (docs/editor.md,
// stage 1, "the game's interface in the panel"): the whole window, or the
// map editor's Edit/Play panel. The game's HUD, hints and labels in the
// world are placed and drawn by it, so they stay on the picture.

#include <imgui.h>

namespace openrts::ui {

struct GameView {
    ImVec2 pos{};  // its top left corner, window pixels
    ImVec2 size{}; // its width and height
    // A point at a share of its width and height (0..1).
    [[nodiscard]] ImVec2 at(const float x, const float y) const noexcept { return {pos.x + size.x * x, pos.y + size.y * y}; }
    [[nodiscard]] ImVec2 bottom_right() const noexcept { return {pos.x + size.x, pos.y + size.y}; }
    // A point given in pixels from its top left corner.
    [[nodiscard]] ImVec2 offset(const float x, const float y) const noexcept { return {pos.x + x, pos.y + y}; }
};

// This frame's: the editor's panel when it set one, else the window.
[[nodiscard]] GameView game_view();
// The game is in the editor's panel this frame.
[[nodiscard]] bool game_in_panel();

// The editor, each frame after laying out its panel (after NewFrame):
// the picture's place and the draw list of the panel (the game's
// background lines go there, under the game's windows). Cleared: the
// window is the game's again.
void set_game_view(const GameView& view, ImDrawList* panel_list);
void clear_game_view();
// The game's picture is on the screen this frame: always without the
// editor; in it, when its Edit or Play panel is (not with its Map tab in
// front, 2026-12-05).
[[nodiscard]] bool game_shown();

// Round the game's windows of a frame (the viewer's panels): a mark before
// them, then after them, when the picture is not shown, those begun since
// are neither drawn nor take the mouse (the lamp gizmo, the frame rate,
// the track control stayed over the editor's Map tab). The editor's (of its
// dock class, or docked) and what they opened stay.
[[nodiscard]] int game_windows_start();
void game_windows_end(int start);

// Drawn over the game's picture, clipped to it: the foreground (over the
// game's windows) and the background (under them). In the map editor both
// are its panel's list: over the picture, under every window and popup
// (the editor's menus are over the game); a list never shown while its
// picture is not (game_shown).
[[nodiscard]] ImDrawList* game_foreground();
// This frame a menu covers the game (its Esc menu, a modal window): the
// foreground is drawn under the windows then, not over the menu.
void set_game_covered();
[[nodiscard]] ImDrawList* game_background();

// The editor's docking: windows of this class dock into its dock space
// (the game's own windows, of no class, never do).
void set_dock_class(ImGuiID id);
[[nodiscard]] bool editor_docking();
// Before the Begin of a window the editor docks (the settings panel, the
// inspector's, the console): of its class, when the editor runs.
void dockable_next_window();
// Before the Begin of one of the game's own windows (the track control,
// the tape, a dialog; `window_name` as Begin gets it): in the map editor
// it stays inside the game's picture, at most its size, put back inside
// when dragged out (the user, 2026-12-05: the game's windows in the game,
// not over the editor). Elsewhere nothing.
void keep_in_game_view(const char* window_name);
// Before the Begin of a window the editor docks: at its first showing (no
// layout of its own yet) a tab beside `window_name` (its "###id").
void dock_next_beside(const char* window_name);

} // namespace openrts::ui
