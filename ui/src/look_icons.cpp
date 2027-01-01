// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The map editor's icons (openrts/ui/look.hpp): openRTS's own, each drawn
// here as strokes and fills on a 16 x 16 grid and rasterized at the font's
// size into its atlas, as glyphs from U+E000 on. No icon font is shipped.
//
// A shape's text: commands and numbers, spaces between them.
//   S / F        the next subpaths are stroked (the default) / filled
//   W w          the strokes' width, grid units (1.3 by default)
//   M x y        a subpath begins; L x y, H x, V y: lines
//   C x1 y1 x2 y2 x y   a cubic curve;  Q x1 y1 x y   a quadratic one
//   A cx cy r a0 a1     an arc round a centre, degrees from the east, clockwise
//   Z            the subpath closed
//   O cx cy r    a circle;  R x y w h r   a rectangle, its corners rounded
// Lines on half units (2.5, 8.5) fall on whole pixels at 16 px.

#include "look_icons.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

namespace openrts::ui::look {

namespace {

struct Shape {
    Icon icon;
    const char* path;
};

// In the order of Icon (checked below).
constexpr Shape shapes[] = {
    // The play session and the project.
    {Icon::play, "F M5 3 L13 8 L5 13 Z"},
    {Icon::pause, "F R4 3 3 10 0.8 R9 3 3 10 0.8"},
    {Icon::stop, "F R3.5 3.5 9 9 1.5"},
    {Icon::build, "M2.5 13.5 L8.2 7.8 W3.2 M7.6 4.2 L11.8 8.4"},
    {Icon::save, "M2.5 2.5 H10.5 L13.5 5.5 V13.5 H2.5 Z M5.5 2.5 V6 H9.5 V2.5 M5 13.5 V9.5 H11 V13.5"},
    {Icon::undo, "M3 6.5 H9.5 C14 6.5 14 12.5 9.5 12.5 H5.5 M5.5 4 L3 6.5 L5.5 9"},
    {Icon::redo, "M13 6.5 H6.5 C2 6.5 2 12.5 6.5 12.5 H10.5 M10.5 4 L13 6.5 L10.5 9"},
    // The tools.
    {Icon::cursor, "M4.5 2 V12.5 L7.2 10 L9 14 L10.7 13.2 L8.9 9.3 H12.5 Z"},
    {Icon::move, "M8 2 V14 M2 8 H14 M6 4 L8 2 L10 4 M6 12 L8 14 L10 12 M4 6 L2 8 L4 10 M12 6 L14 8 L12 10"},
    {Icon::rotate, "A8 8 5.5 25 318 M12.6 1.2 V4.7 H9.1"},
    {Icon::scale, "R2.5 8 5.5 5.5 1 M8.5 7.5 L13.5 2.5 M9.5 2.5 H13.5 V6.5"},
    {Icon::terrain, "M1.5 13 L6 4.5 L8.8 9.2 L10.6 6.8 L14.5 13 Z"},
    {Icon::track, "M6.4 2 L3.8 14 M9.6 2 L12.2 14 M4.3 5 H11.7 M3.1 8.5 H12.9 M2 12 H14"},
    {Icon::signal, "R5 1.5 6 8.5 3 M8 10 V14.5 M5.5 14.5 H10.5 F O8 4.4 1.15 O8 7.2 1.15"},
    // The Edit bar's options.
    {Icon::globe, "O8 8 6 M2 8 H14 M8 2 C4.8 5 4.8 11 8 14 M8 2 C11.2 5 11.2 11 8 14"},
    {Icon::cube, "M8 1.5 L13.5 4.5 V11.2 L8 14.5 L2.5 11.2 V4.5 Z M2.5 4.5 L8 7.8 L13.5 4.5 M8 7.8 V14.5"},
    {Icon::pivot, "O8 8 2.4 M8 1.5 V4.2 M8 11.8 V14.5 M1.5 8 H4.2 M11.8 8 H14.5"},
    {Icon::centre, "R2.5 2.5 11 11 2 F O8 8 1.7"},
    {Icon::magnet, "M3.5 2.5 V8.5 C3.5 14.5 12.5 14.5 12.5 8.5 V2.5 H9.5 V8.5 C9.5 10.5 6.5 10.5 6.5 8.5 V2.5 Z M3.5 5.5 H6.5 M9.5 5.5 H12.5"},
    {Icon::ruler, "M2 10.5 L10.5 2 L14 5.5 L5.5 14 Z M4.6 9.9 L5.9 11.2 M6.6 7.9 L7.9 9.2 M8.6 5.9 L9.9 7.2"},
    {Icon::grid, "R2.5 2.5 11 11 1 M2.5 6.2 H13.5 M2.5 9.8 H13.5 M6.2 2.5 V13.5 M9.8 2.5 V13.5"},
    {Icon::eye, "M1.5 8 C4 3.2 12 3.2 14.5 8 C12 12.8 4 12.8 1.5 8 Z O8 8 2.1"},
    {Icon::eye_off, "M1.5 8 C4 3.2 12 3.2 14.5 8 C12 12.8 4 12.8 1.5 8 Z M3 2.5 L13 13.5"},
    {Icon::layers, "M8 2 L14 5 L8 8 L2 5 Z M2 8 L8 11 L14 8 M2 11 L8 14 L14 11"},
    {Icon::camera, "R1.5 4.5 9 7 1.5 M10.5 7 L14.5 4.5 V11.5 L10.5 9"},
    // Files and projects.
    {Icon::folder, "M1.5 3.5 H6 L7.5 5.2 H14.5 V12.5 H1.5 Z"},
    {Icon::file, "M3.5 1.5 H9.5 L12.5 4.5 V14.5 H3.5 Z M9.5 1.5 V4.5 H12.5"},
    {Icon::file_plus, "M3.5 1.5 H9.5 L12.5 4.5 V14.5 H3.5 Z M8 6.8 V11.8 M5.5 9.3 H10.5"},
    {Icon::convert, "M2.5 5.5 H13 M10.5 3 L13 5.5 L10.5 8 M13.5 10.5 H3 M5.5 8 L3 10.5 L5.5 13"},
    {Icon::download, "M8 2 V10 M4.5 6.5 L8 10 L11.5 6.5 M2.5 11.5 V13.5 H13.5 V11.5"},
    {Icon::package, "M8 1.5 L13.5 4.5 V11.2 L8 14.5 L2.5 11.2 V4.5 Z M2.5 4.5 L8 7.8 L13.5 4.5 M8 7.8 V14.5 M5.2 3 L10.8 6.2"},
    {Icon::image, "R1.5 2.5 13 11 1.5 M1.5 11 L5.5 7 L8.5 10 L10.5 8 L14.5 12 F O10.8 5.8 1.1"},
    // Common marks.
    {Icon::search, "O7 7 4.5 M10.3 10.3 L14 14"},
    {Icon::plus, "M8 3 V13 M3 8 H13"},
    {Icon::minus, "M3 8 H13"},
    {Icon::close, "M4 4 L12 12 M12 4 L4 12"},
    {Icon::check, "M3 8.5 L6.5 12 L13 4.5"},
    {Icon::chevron_right, "M6 3.5 L10.5 8 L6 12.5"},
    {Icon::chevron_down, "M3.5 6 L8 10.5 L12.5 6"},
    {Icon::dots, "F O3.5 8 1.25 O8 8 1.25 O12.5 8 1.25"},
    {Icon::info, "O8 8 6 M8 7.5 V11.5 F O8 5 0.9"},
    {Icon::warning, "M8 2 L14.5 13.5 H1.5 Z M8 6.5 V10 F O8 11.7 0.8"},
    {Icon::error, "O8 8 6 M5.8 5.8 L10.2 10.2 M10.2 5.8 L5.8 10.2"},
    {Icon::help, "O8 8 6 M6.2 6.4 C6.2 3.9 9.8 3.9 9.8 6.4 C9.8 7.8 8 7.8 8 9.4 F O8 11.4 0.8"},
    {Icon::trash, "M3 4.5 H13 M6 4.5 V2.5 H10 V4.5 M4.5 4.5 L5 13.5 H11 L11.5 4.5 M6.8 7 V11 M9.2 7 V11"},
    {Icon::copy, "R5.5 5.5 8 8 1.2 M3.5 10.5 H2.5 V2.5 H10.5 V3.5"},
    {Icon::edit, "M2.5 13.5 L3.2 10.5 L10.8 2.9 L13.1 5.2 L5.5 12.8 Z M9.3 4.4 L11.6 6.7"},
    {Icon::lock, "R3.5 7 9 6.5 1.2 M5.5 7 V5 C5.5 1.8 10.5 1.8 10.5 5 V7"},
    {Icon::refresh, "A8 8 5.5 195 318 M12.6 1.2 V4.7 H9.1 A8 8 5.5 15 138 M3.4 14.8 V11.3 H6.9"},
    // What an object is, what a window shows.
    {Icon::light, "M5.5 9.8 C2.8 7.6 4 2.5 8 2.5 C12 2.5 13.2 7.6 10.5 9.8 V11.5 H5.5 Z M6.5 14 H9.5"},
    {Icon::sound, "M2.5 6 H5 L8.5 3 V13 L5 10 H2.5 Z M10.6 5.6 C12 7 12 9 10.6 10.4 M12.4 3.8 C14.8 6.2 14.8 9.8 12.4 12.2"},
    {Icon::tree, "M8 1.5 L12.3 7.5 H10 L13 12 H3 L6 7.5 H3.7 Z M8 12 V14.5"},
    {Icon::object, "M8 2.5 L13.5 8 L8 13.5 L2.5 8 Z"},
    {Icon::map, "M1.5 4 L6 2.5 L10 4 L14.5 2.5 V12 L10 13.5 L6 12 L1.5 13.5 Z M6 2.5 V12 M10 4 V13.5"},
    {Icon::train, "R3.5 1.5 9 10 2.2 M3.5 7 H12.5 M5.5 14.5 L6.6 11.5 M10.5 14.5 L9.4 11.5 F O6 9.2 0.85 O10 9.2 0.85"},
    {Icon::plug, "M6 2 V5 M10 2 V5 M4 5 H12 V7.5 C12 10.6 4 10.6 4 7.5 Z M8 10 V14"},
    {Icon::terminal, "R1.5 2.5 13 11 1.5 M4 6 L6.5 8 L4 10 M8 10.5 H11.5"},
    {Icon::list, "M2.5 3.5 H7 M3.5 3.5 V12.5 H5.5 M3.5 8 H5.5 M7.5 8 H13.5 M7.5 12.5 H13.5"},
    {Icon::sliders, "M2 4.5 H14 M2 8 H14 M2 11.5 H14 F O5.5 4.5 1.7 O10.5 8 1.7 O6.5 11.5 1.7"},
    {Icon::clock, "O8 8 6 M8 4.5 V8 L10.5 9.5"},
    {Icon::compass, "O8 8 6 F M10.9 5.1 L9 9 L5.1 10.9 L7 7 Z"},
    {Icon::pin, "M8 14.5 C4.5 10.5 3.5 8.5 3.5 6.5 C3.5 0.8 12.5 0.8 12.5 6.5 C12.5 8.5 11.5 10.5 8 14.5 Z O8 6.3 1.7"},
    {Icon::fullscreen, "M2.5 6 V2.5 H6 M10 2.5 H13.5 V6 M13.5 10 V13.5 H10 M6 13.5 H2.5 V10"},
    {Icon::tile, "R2.5 2.5 11 11 1.5 M8 2.5 V13.5 M2.5 8 H13.5"},
    {Icon::speed_post, "O8 5.5 4 M8 9.5 V14.5 M5.5 14.5 H10.5"},
    {Icon::crossing, "M3 2.5 L13 10.5 M13 2.5 L3 10.5 M8 6.5 V14.5"},
    {Icon::prefab, "R2.5 2.5 4.5 4.5 1 R2.5 9 4.5 4.5 1 R9 9 4.5 4.5 1 M11.25 1.7 L14.3 4.75 L11.25 7.8 L8.2 4.75 Z"},
    {Icon::road, "M5.8 2.5 L2.5 13.5 M10.2 2.5 L13.5 13.5 M8 3 V5 M8 7 V9.2 M8 11.2 V13.5"},
    // The figures and the blocks.
    {Icon::plane, "M1.5 11.5 L5.5 4.5 H14.5 L10.5 11.5 Z"},
    {Icon::wedge, "M1.5 12.5 L10 4.5 V12.5 Z M10 4.5 L14 3 V11 L10 12.5"},
    {Icon::cylinder, "M3 4 C3 1.6 13 1.6 13 4 C13 6.4 3 6.4 3 4 Z M3 4 V12 C3 14.4 13 14.4 13 12 V4"},
    {Icon::ball, "O8 8 6 M2 8 C2 10.8 14 10.8 14 8"},
    {Icon::stairs, "M2 13.5 V10.5 H5.8 V7.5 H9.6 V4.5 H13.5 V13.5 Z"},
    {Icon::block, "R3.5 3.5 9 9 0.5 F R1.5 1.5 4 4 0.6 R10.5 1.5 4 4 0.6 R1.5 10.5 4 4 0.6 R10.5 10.5 4 4 0.6"},
    {Icon::graph, "R1.5 5.5 4.5 4.5 1 R10 1.5 4.5 4.5 1 R10 10 4.5 4.5 1 M6 7 L10 4.2 M6 8.6 L10 11.8"},
};

static_assert(std::size(shapes) == icon_count, "a shape for each icon");

struct Subpath {
    std::vector<float> xy; // its points, x then y
    bool closed = false;
    bool fill = false;
    float width = 1.3f;
};

// The shape's subpaths, curves as short lines.
std::vector<Subpath> parse(const char* text) {
    std::vector<Subpath> out;
    bool fill = false;
    float width = 1.3f;
    float x = 0.0f, y = 0.0f;
    const char* at = text;
    const auto number = [&] {
        char* end = nullptr;
        const float value = std::strtof(at, &end);
        at = end;
        return value;
    };
    const auto begin = [&] {
        out.push_back({});
        out.back().fill = fill;
        out.back().width = width;
    };
    const auto to = [&](const float px, const float py) {
        if (out.empty()) begin();
        out.back().xy.push_back(px);
        out.back().xy.push_back(py);
        x = px;
        y = py;
    };
    constexpr float pi = 3.14159265358979f;
    const auto arc = [&](const float cx, const float cy, const float r, const float a0, const float a1) {
        const int steps = (std::max)(2, static_cast<int>(std::ceil(std::abs(a1 - a0) / 10.0f)));
        for (int i = 0; i <= steps; ++i) {
            const float a = (a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(steps)) * pi / 180.0f;
            to(cx + r * std::cos(a), cy + r * std::sin(a));
        }
    };
    while (*at) {
        const char command = *at++;
        switch (command) {
        case 'S': fill = false; break;
        case 'F': fill = true; break;
        case 'W': width = number(); break;
        case 'M': {
            begin();
            const float px = number(), py = number();
            to(px, py);
            break;
        }
        case 'L': {
            const float px = number(), py = number();
            to(px, py);
            break;
        }
        case 'H': to(number(), y); break;
        case 'V': to(x, number()); break;
        case 'C': {
            const float x0 = x, y0 = y;
            const float x1 = number(), y1 = number(), x2 = number(), y2 = number(), x3 = number(), y3 = number();
            constexpr int steps = 14;
            for (int i = 1; i <= steps; ++i) {
                const float t = static_cast<float>(i) / steps, u = 1.0f - t;
                to(u * u * u * x0 + 3.0f * u * u * t * x1 + 3.0f * u * t * t * x2 + t * t * t * x3,
                   u * u * u * y0 + 3.0f * u * u * t * y1 + 3.0f * u * t * t * y2 + t * t * t * y3);
            }
            break;
        }
        case 'Q': {
            const float x0 = x, y0 = y;
            const float x1 = number(), y1 = number(), x2 = number(), y2 = number();
            constexpr int steps = 10;
            for (int i = 1; i <= steps; ++i) {
                const float t = static_cast<float>(i) / steps, u = 1.0f - t;
                to(u * u * x0 + 2.0f * u * t * x1 + t * t * x2, u * u * y0 + 2.0f * u * t * y1 + t * t * y2);
            }
            break;
        }
        case 'A': {
            const float cx = number(), cy = number(), r = number(), a0 = number(), a1 = number();
            begin();
            arc(cx, cy, r, a0, a1);
            break;
        }
        case 'Z':
            if (!out.empty()) out.back().closed = true;
            break;
        case 'O': {
            const float cx = number(), cy = number(), r = number();
            begin();
            arc(cx, cy, r, 0.0f, 350.0f);
            out.back().closed = true;
            break;
        }
        case 'R': {
            const float rx = number(), ry = number(), w = number(), h = number(), r = number();
            begin();
            if (r <= 0.0f) {
                to(rx, ry), to(rx + w, ry), to(rx + w, ry + h), to(rx, ry + h);
            } else {
                arc(rx + w - r, ry + r, r, -90.0f, 0.0f);
                arc(rx + w - r, ry + h - r, r, 0.0f, 90.0f);
                arc(rx + r, ry + h - r, r, 90.0f, 180.0f);
                arc(rx + r, ry + r, r, 180.0f, 270.0f);
            }
            out.back().closed = true;
            break;
        }
        default: break; // spaces
        }
    }
    return out;
}

// The distance from a point to a segment.
float distance(const float px, const float py, const float ax, const float ay, const float bx, const float by) {
    const float dx = bx - ax, dy = by - ay;
    const float length = dx * dx + dy * dy;
    float t = length > 0.0f ? ((px - ax) * dx + (py - ay) * dy) / length : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const float ex = px - (ax + dx * t), ey = py - (ay + dy * t);
    return std::sqrt(ex * ex + ey * ey);
}

} // namespace

std::vector<unsigned char> icon_coverage(const Icon icon, const int size) {
    std::vector<unsigned char> out(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);
    const auto index = static_cast<std::size_t>(icon);
    if (index >= icon_count || size <= 0) return out;
    const auto subpaths = parse(shapes[index].path);
    const float scale = static_cast<float>(size) / 16.0f;
    for (int row = 0; row < size; ++row) {
        for (int column = 0; column < size; ++column) {
            // The pixel's centre on the grid.
            const float px = (static_cast<float>(column) + 0.5f) / scale, py = (static_cast<float>(row) + 0.5f) / scale;
            float coverage = 0.0f;
            for (const auto& s : subpaths) {
                const std::size_t count = s.xy.size() / 2;
                if (count == 0) continue;
                float nearest = 1e9f;
                bool inside = false;
                const std::size_t segments = count == 1 ? 1 : (s.closed || s.fill) ? count : count - 1;
                for (std::size_t i = 0; i < segments; ++i) {
                    const std::size_t j = (i + 1) % count;
                    const float ax = s.xy[i * 2], ay = s.xy[i * 2 + 1], bx = s.xy[j * 2], by = s.xy[j * 2 + 1];
                    nearest = (std::min)(nearest, distance(px, py, ax, ay, bx, by));
                    // Even-odd: the edges a ray to the east crosses.
                    if (s.fill && (ay > py) != (by > py) && px < (bx - ax) * (py - ay) / (by - ay) + ax) inside = !inside;
                }
                // In pixels from here on.
                nearest *= scale;
                float c = 0.0f;
                if (s.fill) {
                    c = inside ? (std::min)(1.0f, 0.5f + nearest) : (std::max)(0.0f, 0.5f - nearest);
                } else {
                    const float half = (std::max)(s.width * scale * 0.5f, 0.5f);
                    c = std::clamp(half + 0.5f - nearest, 0.0f, 1.0f);
                }
                coverage = (std::max)(coverage, c);
            }
            out[static_cast<std::size_t>(row) * static_cast<std::size_t>(size) + static_cast<std::size_t>(column)] =
                static_cast<unsigned char>(std::lround(coverage * 255.0f));
        }
    }
    return out;
}

} // namespace openrts::ui::look
