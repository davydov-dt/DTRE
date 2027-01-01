// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "display_canvas.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace openrts::viewer {
namespace {

using formats::CanvasCommand;
using formats::CanvasOp;

constexpr float pi = 3.14159265358979f;

[[nodiscard]] std::uint8_t channel(const float value) {
    return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0l, 255l));
}

[[nodiscard]] CanvasColour colour_of(const std::vector<float>& values) {
    return {channel(values[0]), channel(values[1]), channel(values[2]), values.size() > 3 ? channel(values[3]) : std::uint8_t{255}};
}

[[nodiscard]] float value_or(const std::vector<float>& values, const std::size_t at, const float fallback) {
    return at < values.size() ? values[at] : fallback;
}

struct Builder {
    std::vector<CanvasVertex> vertices;
    std::vector<int> indices;

    void clear() {
        vertices.clear();
        indices.clear();
    }
    int add(const float x, const float y, const CanvasColour colour, const float u = 0.0f, const float v = 0.0f) {
        vertices.push_back({.x = x, .y = y, .colour = colour, .u = u, .v = v});
        return static_cast<int>(vertices.size() - 1);
    }
    // Corners in order round the quad.
    void quad(const float (&x)[4], const float (&y)[4], const CanvasColour colour, const float (&u)[4], const float (&v)[4]) {
        const int first = add(x[0], y[0], colour, u[0], v[0]);
        for (int i = 1; i < 4; ++i) add(x[i], y[i], colour, u[i], v[i]);
        for (const int i : {0, 1, 2, 0, 2, 3}) indices.push_back(first + i);
    }
    void rect(const float x, const float y, const float w, const float h, const CanvasColour colour, const float u0 = 0.0f,
              const float v0 = 0.0f, const float u1 = 1.0f, const float v1 = 1.0f) {
        if (w <= 0.0f || h <= 0.0f) return;
        quad({x, x + w, x + w, x}, {y, y, y + h, y + h}, colour, {u0, u1, u1, u0}, {v0, v0, v1, v1});
    }
};

} // namespace

std::size_t run_canvas(const std::span<const CanvasCommand> commands, CanvasPainter& painter, const float width, const float height) {
    CanvasColour draw;
    CanvasColour text_colour;
    CanvasFont font;
    float text_x = 0.0f, text_y = 0.0f;
    std::string material;
    bool clipped = false;
    Builder shape;
    std::size_t drawn = 0;
    const auto count = (std::min)(commands.size(), formats::canvas_max_commands);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& command = commands[i];
        if (!formats::canvas_command_valid(command)) continue;
        const auto& n = command.values;
        shape.clear();
        switch (command.op) {
        case CanvasOp::draw_color: draw = colour_of(n); break;
        case CanvasOp::text_color: text_colour = colour_of(n); break;
        case CanvasOp::font:
            if (!command.text.empty()) font.family = command.text;
            if (!n.empty()) font.size = std::clamp(n[0], 4.0f, 512.0f);
            font.bold = n.size() > 1 && n[1] != 0.0f;
            font.italic = n.size() > 2 && n[2] != 0.0f;
            break;
        case CanvasOp::text_pos:
            text_x = n[0];
            text_y = n[1];
            break;
        case CanvasOp::material: material = command.text; break;
        case CanvasOp::rect: shape.rect(n[0], n[1], n[2], n[3], draw); break;
        case CanvasOp::outlined_rect: {
            const float x = n[0], y = n[1], w = n[2], h = n[3];
            const float t = std::clamp(value_or(n, 4, 1.0f), 0.0f, (std::min)(w, h) * 0.5f);
            if (w <= 0.0f || h <= 0.0f || t <= 0.0f) break;
            shape.rect(x, y, w, t, draw);
            shape.rect(x, y + h - t, w, t, draw);
            shape.rect(x, y + t, t, h - 2.0f * t, draw);
            shape.rect(x + w - t, y + t, t, h - 2.0f * t, draw);
            break;
        }
        case CanvasOp::line: {
            const float x0 = n[0], y0 = n[1], x1 = n[2], y1 = n[3];
            const float half = std::clamp(value_or(n, 4, 1.0f), 0.0f, 256.0f) * 0.5f;
            const float dx = x1 - x0, dy = y1 - y0, length = std::hypot(dx, dy);
            if (length <= 1e-4f || half <= 0.0f) break;
            const float nx = -dy / length * half, ny = dx / length * half;
            shape.quad({x0 + nx, x1 + nx, x1 - nx, x0 - nx}, {y0 + ny, y1 + ny, y1 - ny, y0 - ny}, draw, {0, 1, 1, 0}, {0, 0, 1, 1});
            break;
        }
        case CanvasOp::poly: {
            const int first = static_cast<int>(shape.vertices.size());
            const std::size_t points = n.size() / 4;
            for (std::size_t p = 0; p < points; ++p) shape.add(n[p * 4], n[p * 4 + 1], draw, n[p * 4 + 2], n[p * 4 + 3]);
            for (std::size_t p = 1; p + 1 < points; ++p) {
                shape.indices.push_back(first);
                shape.indices.push_back(first + static_cast<int>(p));
                shape.indices.push_back(first + static_cast<int>(p) + 1);
            }
            painter.fill(shape.vertices, shape.indices, material);
            ++drawn;
            continue;
        }
        case CanvasOp::circle: {
            const float cx = n[0], cy = n[1], r = n[2];
            const float t = std::clamp(value_or(n, 3, 1.0f), 0.0f, r);
            if (r <= 0.0f) break;
            const int segments = std::clamp(static_cast<int>(r * 0.75f), 16, 128);
            if (t <= 0.0f || t >= r) {
                const int centre = shape.add(cx, cy, draw);
                for (int s = 0; s <= segments; ++s) {
                    const float a = 2.0f * pi * static_cast<float>(s) / static_cast<float>(segments);
                    shape.add(cx + std::cos(a) * r, cy + std::sin(a) * r, draw);
                    if (s > 0) {
                        shape.indices.push_back(centre);
                        shape.indices.push_back(centre + s);
                        shape.indices.push_back(centre + s + 1);
                    }
                }
            } else {
                const float inner = r - t;
                for (int s = 0; s <= segments; ++s) {
                    const float a = 2.0f * pi * static_cast<float>(s) / static_cast<float>(segments);
                    const int outer_at = shape.add(cx + std::cos(a) * r, cy + std::sin(a) * r, draw);
                    shape.add(cx + std::cos(a) * inner, cy + std::sin(a) * inner, draw);
                    if (s > 0) {
                        const int o0 = outer_at - 2, i0 = outer_at - 1, o1 = outer_at, i1 = outer_at + 1;
                        for (const int k : {o0, o1, i1, o0, i1, i0}) shape.indices.push_back(k);
                    }
                }
            }
            break;
        }
        case CanvasOp::textured_rect:
            if (n[2] <= 0.0f || n[3] <= 0.0f) break;
            shape.rect(n[0], n[1], n[2], n[3], draw);
            painter.fill(shape.vertices, shape.indices, material);
            ++drawn;
            continue;
        case CanvasOp::textured_rect_uv:
            if (n[2] <= 0.0f || n[3] <= 0.0f) break;
            shape.rect(n[0], n[1], n[2], n[3], draw, n[4], n[5], n[6], n[7]);
            painter.fill(shape.vertices, shape.indices, material);
            ++drawn;
            continue;
        case CanvasOp::textured_rect_rotated: {
            const float cx = n[0], cy = n[1], hw = n[2] * 0.5f, hh = n[3] * 0.5f;
            if (hw <= 0.0f || hh <= 0.0f) break;
            // Counter-clockwise on the screen (its y down), as Garry's Mod's.
            const float a = n[4] * pi / 180.0f, c = std::cos(a), s = std::sin(a);
            float x[4], y[4];
            const float dx[4] = {-hw, hw, hw, -hw}, dy[4] = {-hh, -hh, hh, hh};
            for (int k = 0; k < 4; ++k) {
                x[k] = cx + dx[k] * c + dy[k] * s;
                y[k] = cy - dx[k] * s + dy[k] * c;
            }
            shape.quad(x, y, draw, {0, 1, 1, 0}, {0, 0, 1, 1});
            painter.fill(shape.vertices, shape.indices, material);
            ++drawn;
            continue;
        }
        case CanvasOp::text: {
            if (command.text.empty()) break;
            const float w = painter.text_width(font, command.text);
            const int align = static_cast<int>(value_or(n, 0, 0.0f));
            const float x = align == 1 ? text_x - w * 0.5f : align == 2 ? text_x - w : text_x;
            painter.text(font, x, text_y, text_colour, command.text);
            if (align == 0) text_x += w; // as Garry's Mod's: the next text goes on after it
            ++drawn;
            break;
        }
        case CanvasOp::scissor:
            if (n.empty()) {
                if (clipped) painter.scissor(std::nullopt);
                clipped = false;
            } else {
                const float x0 = std::clamp(n[0], 0.0f, width), y0 = std::clamp(n[1], 0.0f, height);
                const float x1 = std::clamp(n[0] + (std::max)(n[2], 0.0f), x0, width);
                const float y1 = std::clamp(n[1] + (std::max)(n[3], 0.0f), y0, height);
                painter.scissor(CanvasRect{x0, y0, x1 - x0, y1 - y0});
                clipped = true;
            }
            break;
        }
        if (!shape.indices.empty()) {
            painter.fill(shape.vertices, shape.indices, std::string{});
            ++drawn;
        }
    }
    if (clipped) painter.scissor(std::nullopt);
    return drawn;
}

} // namespace openrts::viewer
