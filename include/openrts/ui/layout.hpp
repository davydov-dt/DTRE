// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Layout helpers for windows that may be narrow (the map editor's docked
// ones, 2026-12-05: the inspector's rows ran past its right edge).

namespace openrts::ui {

// Before the next item, `label` its text (a button's, "label##id" taken
// as shown): beside the last item when it fits in the row, else a row
// lower. In place of ImGui::SameLine() between buttons.
void same_line_for(const char* label);
// The same for an item `width` pixels wide (an input with its label).
void same_line_if_fits(float width);

// Where text should wrap here, as PushTextWrapPos takes it: the column's
// edge or the window's shown one, whichever comes first. ImGui's own (0)
// follows the widest item in a window with a horizontal scrollbar, past
// what is shown.
[[nodiscard]] float wrap_pos_here();
// From the cursor to the window's shown right edge, pixels (a table's
// width in a window that scrolls sideways).
[[nodiscard]] float visible_width();

// A button whose label wraps at the window's (or the column's) edge
// ("label##id" as ImGui's: the id kept whatever the lines). True when
// pressed.
bool wrapped_button(const char* label);

// A checkbox whose label wraps at the window's (or the column's) edge,
// the text clickable as ImGui's own label. True when it changed.
bool wrapped_checkbox(const char* label, bool* value);

// Text that wraps at the column's edge or the window's shown one (in a
// table's cell, a window that scrolls sideways): in the colour pushed.
void wrapped_text(const char* text, const char* text_end = nullptr);
// The same in the disabled colour (hints, explanations).
void wrapped_hint(const char* text, const char* text_end = nullptr);

// A line of a dispatcher's list of station routes for one that stands set
// already: `label`, then `words` who set it, in a colour of their own; the
// words a line lower where they do not fit. True when clicked.
bool standing_route_row(const char* label, const char* words, const char* id, bool selected = false);

// Collapsed windows as wide as their title, open again at the width they
// had (testers 2026-12-22: collapsed windows stretched across the screen).
// Once a frame, before ImGui::NewFrame (its first call before the layout
// file is read: the widths are kept there).
void narrow_collapsed_windows();

} // namespace openrts::ui
