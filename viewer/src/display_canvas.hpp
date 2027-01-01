// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A train display's canvas (formats::CanvasCommand) carried out: its state
// (the colours, the font, the text's place, the material, the scissor) kept
// over the list, each shape made triangles in the display's pixels and
// given to a painter (the display's RmlUi drawing in the game, a recorder in
// the tests). Nothing here needs the GPU.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <openrts/formats/display_canvas.hpp>

namespace openrts::viewer {

struct CanvasColour {
    std::uint8_t r = 255, g = 255, b = 255, a = 255;
};

struct CanvasVertex {
    float x = 0.0f, y = 0.0f;
    CanvasColour colour;
    float u = 0.0f, v = 0.0f;
};

struct CanvasFont {
    std::string family = "Arial";
    float size = 16.0f; // px
    bool bold = false;
    bool italic = false;
};

struct CanvasRect {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

// What the canvas draws with.
class CanvasPainter {
public:
    virtual ~CanvasPainter() = default;
    // Triangles in the display's pixels; `material` an image's path as the
    // command gave it ("": untextured).
    virtual void fill(std::span<const CanvasVertex> vertices, std::span<const int> indices, const std::string& material) = 0;
    // A line of text, its top left at (x, y).
    virtual void text(const CanvasFont& font, float x, float y, CanvasColour colour, std::string_view text) = 0;
    // Its width and its line's height, px.
    virtual float text_width(const CanvasFont& font, std::string_view text) = 0;
    virtual float line_height(const CanvasFont& font) = 0;
    // Drawn only inside `rect` from here (none: everywhere).
    virtual void scissor(const std::optional<CanvasRect>& rect) = 0;
};

// Carries the commands out on a display of `width` x `height` pixels; the
// commands drawn (an invalid one, or one past the limit, left out).
std::size_t run_canvas(std::span<const formats::CanvasCommand> commands, CanvasPainter& painter, float width, float height);

} // namespace openrts::viewer
