// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The tables of a train's card (line_desk.cpp, train_papers.cpp).

#include <functional>
#include <string>
#include <vector>

#include <imgui.h>

namespace openrts::dispatch {

// A table as wide and as high as what it holds: a column takes its longest cell (to some 24 letters,
// the rest goes on under it) and lets its title stand in three lines. Where that is more than `room`
// it scrolls, sideways too: nothing of it is cut.
struct SheetTable {
    const char* id = "";
    std::vector<const char*> titles; // none: rows only
    std::vector<std::vector<std::string>> rows;
    std::vector<int> right;          // the columns of figures: to the right
    int freeze = 0;                  // the first columns that stay in sight when it scrolls sideways
    bool total = false;              // the last row is the sum of the others
    std::vector<std::size_t> heads;  // rows that head those under them, with their sum
    // Rows that a click marks; none: they are only read.
    std::function<bool(std::size_t row)> marked;
    std::function<void(std::size_t row)> click;
};
// The widest word of a text, in the font of now: a column narrower than it would break the word.
[[nodiscard]] float longest_word(const char* text);
// The size it would like.
[[nodiscard]] ImVec2 sheet_table_size(const SheetTable& table);
void draw_sheet_table(const SheetTable& table, ImVec2 room);

} // namespace openrts::dispatch
