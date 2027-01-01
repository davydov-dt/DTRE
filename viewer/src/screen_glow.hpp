// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A vacuum fluorescent display's look for a cab screen's text (openRTS, the
// САВПЭ's: docs/savpe.md, "Its colour"): the dots of the label's own font in
// the phosphor's blue-green and the light about them. Made of the font
// image's coverage: the font once more in that colour, its glyphs where they
// were, and an image of each glyph's halo, laid under the text on a quad
// reaching past the character. No pass of its own: the screen's quads.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "screen_glyphs.hpp"

namespace openrts::viewer {

// Off a photo of a real САВПЭ's screen (testers 2026-12-28): its lit dots,
// the light about them.
inline constexpr std::array<std::uint8_t, 3> glow_dot_colour{96, 254, 222};
inline constexpr std::array<std::uint8_t, 3> glow_halo_colour{20, 250, 196};

// An image made here, drawn in place of a texture's file.
struct ScreenImage {
    std::string name; // the font's file and what was made of it: one name, one image
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba; // straight alpha, the colour in the clear texels too
    // Its alpha is light laid over the screen, given for a frame in the
    // display's encoding (screen_image_pixels).
    bool halo = false;
};

// The image as the frame blends it. In linear light (renderer::frame_linear)
// a halo's alpha would shine far more than in the display's encoding: it is
// taken to the 2.2, so both look the same.
[[nodiscard]] std::vector<std::uint8_t> screen_image_pixels(const ScreenImage& image, bool linear_frame);

struct GlowFont {
    std::shared_ptr<const ScreenImage> dots; // the font image in the dots' colour: the font's own UV
    std::shared_ptr<const ScreenImage> halo; // a cell for each glyph of the alphabet
    std::uint32_t across = 0;                      // the halo's cells in a row
    std::uint32_t cell_width = 0, cell_height = 0; // and their size, px
    // How far a halo goes past the character's box, in its widths and heights.
    float reach_x = 0.0f, reach_y = 0.0f;
    // Glyph k's cell in the halo's image (x0 y0 x1 y1).
    [[nodiscard]] std::array<float, 4> halo_uv(std::uint32_t glyph) const;
};

// The font `name` (its file) as `grid` cuts it into glyphs: the halo's
// ScreenImage::name, one for all the labels that write with it.
[[nodiscard]] std::string glow_name(const GlyphGrid& grid, const std::string& name);

// None: no glyph to make it of.
[[nodiscard]] std::optional<GlowFont> glow_font(const GlyphGrid& grid, const GlyphImage& font, const std::string& name);

} // namespace openrts::viewer
