// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// How the hump console looks as a block one (hump_desk.hpp, by_blocks): its colours, its keys and displays, and the
// light plates its shelf stands on. The parts of the console are the same in both looks: a button asks on_plates()
// which it is drawn in.

#include <openrts/dispatch/blocks.hpp>

#include <imgui.h>

namespace openrts::dispatch::hump_look {

inline constexpr ImU32 tile = IM_COL32(231, 221, 198, 255);        // a cell
inline constexpr ImU32 tile_beside = IM_COL32(207, 196, 171, 255); // ... past the console's borders
inline constexpr ImU32 tile_dark = IM_COL32(198, 183, 151, 255);   // the seams between them,
inline constexpr ImU32 tile_light = IM_COL32(243, 236, 219, 255);  // ... their lit side
inline constexpr ImU32 rust = IM_COL32(182, 112, 62, 255);         // the edge of a plate
inline constexpr ImU32 way = IM_COL32(74, 70, 64, 255);            // a free track
inline constexpr ImU32 slot = IM_COL32(32, 32, 32, 255);           // the frame of a lit one
inline constexpr ImU32 white = IM_COL32(255, 252, 238, 255);
inline constexpr ImU32 red = IM_COL32(255, 44, 36, 255);
inline constexpr ImU32 amber = IM_COL32(255, 176, 32, 255);
inline constexpr ImU32 ink = IM_COL32(24, 26, 28, 255);            // the inscriptions
inline constexpr ImU32 chosen = IM_COL32(0, 112, 214, 255);        // what the mouse has chosen and may choose
inline constexpr ImU32 steel = IM_COL32(82, 88, 92, 255);

// While it lives, what is drawn stands on a light plate: the style's colours are the plate's, the buttons keys.
class Plates {
public:
    Plates();
    ~Plates();
    Plates(const Plates&) = delete;
    Plates& operator=(const Plates&) = delete;
};
[[nodiscard]] bool on_plates() noexcept;
// A tone's colour for a text here: darker on a plate.
[[nodiscard]] ImU32 tone_ink(Tone tone);

// A key: an ImGui item (IsItemActive() and the like work after it), dark, lit in its colour. Its label is made
// smaller where it does not fit.
bool key(const char* label, bool lit, ImU32 colour, ImVec2 size);
// A lever for a retarder, up while it is raised: what it works over it, its key under it, there too the arrow that
// would work it now, or a word on it (`note`). An ImGui item as key().
void lever(const char* id, const char* name, const char* key, const char* arrow, const char* note, bool up, bool stays, ImVec2 size, ImFont* bold);
// Red digits on dark glass.
void display(ImDrawList* list, ImVec2 at, ImVec2 size, const char* text, bool lit, ImFont* font);
// A plate of the shelf: a child window of that size with its name on a sticker. end_plate() after it always.
void begin_plate(const char* name, ImVec2 size, ImFont* bold);
void end_plate();
// A text with the middle of its capitals at `centre` (x: its middle; its left with `left`). Returns its width.
float caps(ImDrawList* list, ImFont* font, float size, ImVec2 centre, ImU32 colour, const char* text, bool left = false);

} // namespace openrts::dispatch::hump_look
