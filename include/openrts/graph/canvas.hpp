// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A graph on its canvas (docs/graph-editor.md): where its nodes, their pins
// and the links between them are, what is under the mouse, what a rectangle
// takes, how the view moves. No window and no drawing: an editor draws what
// lay_out() gives, and the tests check it without a screen.
//
// The canvas's units are those of Node::at: a unit is a pixel at 100 %.

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/graph/document.hpp>
#include <openrts/graph/schema.hpp>

namespace openrts::graph {

[[nodiscard]] constexpr Point operator+(const Point a, const Point b) noexcept { return {a.x + b.x, a.y + b.y}; }
[[nodiscard]] constexpr Point operator-(const Point a, const Point b) noexcept { return {a.x - b.x, a.y - b.y}; }
[[nodiscard]] constexpr Point operator*(const Point a, const float k) noexcept { return {a.x * k, a.y * k}; }

struct Rect {
    Point min, max;

    [[nodiscard]] constexpr float width() const noexcept { return max.x - min.x; }
    [[nodiscard]] constexpr float height() const noexcept { return max.y - min.y; }
    [[nodiscard]] constexpr Point centre() const noexcept { return {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f}; }
    [[nodiscard]] constexpr bool has(const Point p) const noexcept { return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y; }
    [[nodiscard]] constexpr bool meets(const Rect& o) const noexcept { return min.x <= o.max.x && max.x >= o.min.x && min.y <= o.max.y && max.y >= o.min.y; }
    [[nodiscard]] constexpr Rect grown(const float by) const noexcept { return {{min.x - by, min.y - by}, {max.x + by, max.y + by}}; }
    bool operator==(const Rect&) const = default;
};
// The rectangle between two points, whichever is where.
[[nodiscard]] Rect between(Point a, Point b) noexcept;
[[nodiscard]] Rect joined(const Rect& a, const Rect& b) noexcept;

// --- the view ------------------------------------------------------------------

// Which part of the canvas a window shows: the canvas's point at its top left
// corner, how many pixels a unit is.
struct CanvasView {
    static constexpr float least = 0.08f, most = 2.5f;
    Point at;
    float zoom = 1.0f;

    [[nodiscard]] Point to_window(const Point canvas) const noexcept { return (canvas - at) * zoom; }
    [[nodiscard]] Point to_canvas(const Point window) const noexcept { return window * (1.0f / zoom) + at; }
    // The canvas dragged by so many pixels.
    void drag(const Point pixels) noexcept { at = at - pixels * (1.0f / zoom); }
    // Larger or smaller, what is under `window` (pixels) staying there.
    void zoom_at(Point window, float times) noexcept;
    // The rectangle in the middle of a window `size` large, as large as it
    // fits (`closest`: no larger than so), `margin` pixels free round it.
    void show(const Rect& rect, Point size, float margin, float closest) noexcept;
    // The rectangle brought in sight by the shortest way, the zoom kept.
    void bring(const Rect& rect, Point size, float margin) noexcept;
    // What a window of the size shows of the canvas.
    [[nodiscard]] Rect shown(Point size) const noexcept { return {at, to_canvas(size)}; }
};

// --- what lies on it -----------------------------------------------------------

// The sizes on the canvas, units.
namespace canvas {
inline constexpr float grid = 20.0f;       // nodes snap to it
inline constexpr float head = 28.0f;       // a node's title
inline constexpr float line = 20.0f;       // a line of its text, a pin's row
inline constexpr float pad = 10.0f;        // round its text
inline constexpr float least_width = 140.0f, most_width = 320.0f;
inline constexpr float pin_radius = 5.0f;  // a pin's radius
inline constexpr float handle_radius = 7.0f; // the round handle a link is pulled from
inline constexpr float label_high = 20.0f; // a link's words
} // namespace canvas

[[nodiscard]] Point snapped(Point p, float step = canvas::grid) noexcept;

struct NodeBox {
    static constexpr std::size_t any = static_cast<std::size_t>(-1);
    std::size_t node = any; // of the graph's nodes; any: the one "any node" links go from
    std::string id;         // "*" that one's
    Rect rect;
    std::vector<std::string> lines; // under its title
    struct Pin {
        const graph::Pin* pin = nullptr;
        Point at; // the middle of it, at the node's side
    };
    std::vector<Pin> pins;
    std::optional<Point> handle; // where a link of whole nodes is pulled from

    [[nodiscard]] bool is_any() const noexcept { return node == any; }
};

// A link as a curve: a cubic one by its four points.
struct Wire {
    std::size_t link = 0;    // of the graph's links
    int from = -1, to = -1;  // the boxes
    std::array<Point, 4> curve{};
    std::string text;        // "" none
    Rect label{};            // where the text goes

    [[nodiscard]] Point point(float t) const noexcept; // 0..1
    [[nodiscard]] Rect bounds() const noexcept;
};

// What draws it says how its words look.
struct CanvasWords {
    std::function<float(std::string_view text, bool title)> width; // units; none: 8 a letter
    std::function<std::vector<std::string>(const Node& node)> lines;
    std::function<std::string(const Link& link)> link;
    std::string any; // the "any node" source's title
};

struct CanvasGraph {
    const Schema* schema = nullptr;
    const NodeKind* outer = nullptr; // the kind of the node the graph is in (Schema::top)
    const std::vector<Node>* nodes = nullptr;
    const std::vector<Link>* links = nullptr;
    std::optional<Point> any_at;
};

struct Canvas {
    std::vector<NodeBox> boxes; // as the nodes, then the "any node" source
    std::vector<Wire> wires;    // those of the links both of whose ends are there
    Rect bounds{};              // round all the boxes

    [[nodiscard]] int box_of(std::string_view id) const noexcept; // -1: none
};

[[nodiscard]] Canvas lay_out(const CanvasGraph& graph, const CanvasWords& words);
// A link being pulled from a box (or one of its pins) to a point.
[[nodiscard]] Wire pulled(const NodeBox& from, const Pin* pin, Point to) noexcept;

// --- what is under the mouse -----------------------------------------------------

struct Hit {
    enum class What : unsigned char { nothing, node, handle, pin, link } what = What::nothing;
    int box = -1;
    int pin = -1;  // of the box's pins
    int wire = -1; // a link
    explicit operator bool() const noexcept { return what != What::nothing; }
    bool operator==(const Hit&) const = default;
};
// `reach`: how far from a line or a pin still counts, units.
[[nodiscard]] Hit hit(const Canvas& canvas, Point at, float reach);
// The boxes a rectangle touches; the links it has whole.
struct Taken {
    std::vector<int> boxes, wires;
};
[[nodiscard]] Taken taken(const Canvas& canvas, const Rect& rect);
// How far a point is from a wire.
[[nodiscard]] float distance(const Wire& wire, Point p) noexcept;

// --- putting them in order --------------------------------------------------------

// Places for the boxes, in their order: a linked graph from left to right by
// the steps from its beginning (`start`: a box, -1: the first), one with no
// links in rows, by their places in the space of a blend where they have one.
[[nodiscard]] std::vector<Point> arrange(const Canvas& canvas, const CanvasGraph& graph, int start);

enum class Align : unsigned char { left, centre, right, top, middle, bottom, across, down }; // across, down: even gaps
// Places for the rectangles, in their order.
[[nodiscard]] std::vector<Point> align(const std::vector<Rect>& rects, Align how);

} // namespace openrts::graph
