// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The Assets window's second view (docs/editor.md, "Tiles"): files as
// tiles, a picture with the name under it, a folder as a folder. Drawn in
// the theme's own colours; only the tiles in sight are drawn and ask for
// their pictures.

#include <openrts/editor/host.hpp>

#include <imgui.h>

#include <functional>
#include <string>
#include <vector>

namespace openrts::editor {

struct AssetTile {
    std::string name;    // under the picture, whole, on as many lines as it takes
    std::string note;    // a line under the name ("" none): what is wrong with it
    ImVec4 note_colour{};
    std::string picture; // the game's path of its picture ("" none: its kind in letters)
    bool folder = false;
    bool up = false; // the way out of a folder: `folder` too
    bool chosen = false;
};

struct TileView {
    static constexpr float least = 96.0f, most = 256.0f;
    bool on = false;      // tiles instead of the table (kept between runs, as the size)
    float size = 128.0f;  // a tile's side, pixels: the least, they fill the width
    std::string place; // whose files they are: another one starts at its top
    // The rows as last laid out: again when the list or the width changes.
    std::string laid_for;
    std::vector<float> tops; // each row's, then the end
};

struct TileEvents {
    int clicked = -1; // chosen
    int opened = -1;  // double clicked, or Enter on a folder
};

// `count` tiles in a scrolled area; `place` is the folder or the search they
// are of, `list` names what they are (laid out again when it changes). `scroll_to`: a tile to bring into sight
// (-1 none). `on_item` right after a tile, it the last item: its menu, its drag.
TileEvents draw_tiles(TileView& view, const char* id, ImVec2 area, int count, const std::string& place, const std::string& list, const std::function<AssetTile(int)>& tile,
                      const std::function<Thumbnail(const std::string&)>& thumbnail, int scroll_to, const std::function<void(int)>& on_item);

} // namespace openrts::editor
