// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A train display's canvas (docs/train-displays.md, "The canvas"): drawing
// commands in the display's pixels, made anew for each drawing (immediate
// mode) by the display's Luau script (surface.DrawRect ...) or by its car's
// DLL (OpenRTS_CanvasBegin ... OpenRTS_CanvasEnd), and drawn into the same
// image as its RmlUi document, over it. The commands' numbers and values
// travel between the DLL host and the game (dllhost/protocol.hpp) and are
// the ones of include/openrts/dllhost/openrts_ts.h: never renumbered.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openrts::formats {

enum class CanvasOp : std::uint8_t {
    draw_color = 1,            // r g b [a]: 0..255, what the shapes are drawn in (a texture tinted)
    rect = 2,                  // x y w h: filled
    outlined_rect = 3,         // x y w h [thickness]
    line = 4,                  // x0 y0 x1 y1 [width]
    poly = 5,                  // x y u v, x y u v, ...: a convex polygon (textured with the material, if one is set)
    text_color = 6,            // r g b [a]
    font = 7,                  // text: the family; [size bold italic]
    text_pos = 8,              // x y: the text's top left
    text = 9,                  // text: the string (UTF-8); [align: 0 left, 1 centre, 2 right of text_pos]
    material = 10,             // text: an image's path from the display's folder ("/" first: the game's root); "" none
    textured_rect = 11,        // x y w h
    textured_rect_uv = 12,     // x y w h u0 v0 u1 v1
    textured_rect_rotated = 13, // x y w h degrees: x y its centre, turned counter-clockwise
    scissor = 14,              // x y w h: drawn only inside; no values: everywhere again
    circle = 15,               // x y radius [thickness]: thickness 0 filled
};

struct CanvasCommand {
    CanvasOp op = CanvasOp::rect;
    std::vector<float> values;
    std::string text;
};

// What one list may hold: more commands are left out, longer texts cut.
inline constexpr std::size_t canvas_max_commands = 1024;
inline constexpr std::size_t canvas_max_text = 512;     // bytes
inline constexpr std::size_t canvas_max_points = 64;    // of a polygon
inline constexpr float canvas_max_coordinate = 16384.0f;

// The numbers a command takes: the fewest and the most.
struct CanvasArity {
    std::size_t least = 0, most = 0;
};

[[nodiscard]] constexpr CanvasArity canvas_arity(const CanvasOp op) noexcept {
    switch (op) {
    case CanvasOp::draw_color:
    case CanvasOp::text_color: return {3, 4};
    case CanvasOp::rect: return {4, 4};
    case CanvasOp::outlined_rect: return {4, 5};
    case CanvasOp::line: return {4, 5};
    case CanvasOp::poly: return {12, canvas_max_points * 4};
    case CanvasOp::font: return {0, 3};
    case CanvasOp::text_pos: return {2, 2};
    case CanvasOp::text: return {0, 1};
    case CanvasOp::material: return {0, 0};
    case CanvasOp::textured_rect: return {4, 4};
    case CanvasOp::textured_rect_uv: return {8, 8};
    case CanvasOp::textured_rect_rotated: return {5, 5};
    case CanvasOp::scissor: return {0, 4};
    case CanvasOp::circle: return {3, 4};
    }
    return {1, 0}; // unknown: never valid
}

// A command as the canvas takes it: a known one, its numbers as many as it
// takes and finite, within reach, a text no longer than allowed.
[[nodiscard]] inline bool canvas_command_valid(const CanvasCommand& command) noexcept {
    const auto arity = canvas_arity(command.op);
    const auto count = command.values.size();
    if (count < arity.least || count > arity.most) return false;
    if (command.op == CanvasOp::poly && count % 4 != 0) return false;
    if (command.op == CanvasOp::scissor && count != 0 && count != 4) return false;
    for (const float value : command.values) {
        if (!std::isfinite(value) || std::fabs(value) > canvas_max_coordinate) return false;
    }
    return command.text.size() <= canvas_max_text;
}

} // namespace openrts::formats
