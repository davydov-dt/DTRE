// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Characters a screen's font lacks (openRTS; RTS leaves their places blank,
// docs/reverse/cab-screens.md, "Characters a font lacks"). Signal names are
// written with Latin I and V (ЧII, НМIV), and the КЛУБ fonts most cabs share
// list neither, or list the Ukrainian І with nothing drawn in its cell. Such
// a character is drawn with a look-alike the font has (Latin H as Cyrillic
// Н, I as І), else, for I and V, put together from parts of the font's own
// Т, Н and Х: their places measured on the font image, so the colour, the
// dots and the strokes are the font's.

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace openrts::viewer {

// A font image's coverage, row by row from the top: its alpha, or for an
// image without transparency its brightness.
struct GlyphImage {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> coverage;
};
// From RGBA8 pixels.
[[nodiscard]] GlyphImage glyph_image(std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba);

// Where a label's glyphs are on its texture (UV): glyph k of the alphabet
// has its cell at origin + (k % per_row * step_u, k / per_row * step_v),
// size width x height (negative: the font runs backwards).
struct GlyphGrid {
    std::u32string_view alphabet;
    std::uint32_t per_row = 0;
    float origin_u = 0.0f, origin_v = 0.0f;
    float width = 0.0f, height = 0.0f, step_u = 0.0f, step_v = 0.0f;
};

// Part of a glyph's cell (0..1 across and down it) drawn into part of the
// character's box (0..1).
struct GlyphPiece {
    std::uint32_t glyph = 0; // in the alphabet
    std::array<float, 4> from{0.0f, 0.0f, 1.0f, 1.0f};
    std::array<float, 4> to{0.0f, 0.0f, 1.0f, 1.0f};
};

// Whether `c` may be drawn with other glyphs than its own (glyph_pieces
// then looks at the image); the others are drawn as RTS does.
[[nodiscard]] bool glyph_has_stand_in(char32_t c);

// How to draw `c`: its own glyph when the font has it drawn, else a
// look-alike's, else (I, V) parts of others. `image` null: not known, a
// glyph the alphabet lists taken as drawn (and nothing put together).
// Empty: nothing to draw.
[[nodiscard]] std::vector<GlyphPiece> glyph_pieces(char32_t c, const GlyphGrid& grid, const GlyphImage* image);

} // namespace openrts::viewer
