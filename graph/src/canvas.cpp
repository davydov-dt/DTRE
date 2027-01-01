// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/graph/canvas.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace openrts::graph {

Rect between(const Point a, const Point b) noexcept { return {{(std::min)(a.x, b.x), (std::min)(a.y, b.y)}, {(std::max)(a.x, b.x), (std::max)(a.y, b.y)}}; }

Rect joined(const Rect& a, const Rect& b) noexcept {
    return {{(std::min)(a.min.x, b.min.x), (std::min)(a.min.y, b.min.y)}, {(std::max)(a.max.x, b.max.x), (std::max)(a.max.y, b.max.y)}};
}

Point snapped(const Point p, const float step) noexcept {
    // (+ 0: no "-0" in a file.)
    return {std::round(p.x / step) * step + 0.0f, std::round(p.y / step) * step + 0.0f};
}

// --- the view ---------------------------------------------------------------------

void CanvasView::zoom_at(const Point window, const float times) noexcept {
    const auto held = to_canvas(window);
    zoom = std::clamp(zoom * times, least, most);
    at = held - window * (1.0f / zoom);
}

void CanvasView::show(const Rect& rect, const Point size, const float margin, const float closest) noexcept {
    const float wide = (std::max)(size.x - margin * 2.0f, 1.0f), high = (std::max)(size.y - margin * 2.0f, 1.0f);
    zoom = std::clamp((std::min)({wide / (std::max)(rect.width(), 1.0f), high / (std::max)(rect.height(), 1.0f), closest}), least, most);
    at = rect.centre() - size * (0.5f / zoom);
}

void CanvasView::bring(const Rect& rect, const Point size, const float margin) noexcept {
    const auto along = [&](float& from, const float low, const float high, const float room) {
        const float free = margin / zoom, shown = room / zoom;
        if (high - low + free * 2.0f > shown) from = (low + high - shown) * 0.5f; // too large: its middle
        else if (low - free < from) from = low - free;
        else if (high + free > from + shown) from = high + free - shown;
    };
    along(at.x, rect.min.x, rect.max.x, size.x);
    along(at.y, rect.min.y, rect.max.y, size.y);
}

// --- what lies on it -----------------------------------------------------------------

namespace {

using namespace canvas;

[[nodiscard]] float length(const Point p) noexcept { return std::sqrt(p.x * p.x + p.y * p.y); }

// How wide a text is with nobody to say: as many letters as it has.
[[nodiscard]] float letters(const std::string_view text) noexcept {
    std::size_t n = 0;
    for (const char c : text)
        if ((static_cast<unsigned char>(c) & 0xC0u) != 0x80u) ++n;
    return static_cast<float>(n) * 8.0f;
}

// Where the way from inside a rectangle to a point outside leaves it.
[[nodiscard]] Point way_out(const Rect& rect, const Point from, const Point to) noexcept {
    const auto d = to - from;
    float t = 1.0f;
    if (d.x > 0.0f) t = (std::min)(t, (rect.max.x - from.x) / d.x);
    if (d.x < 0.0f) t = (std::min)(t, (rect.min.x - from.x) / d.x);
    if (d.y > 0.0f) t = (std::min)(t, (rect.max.y - from.y) / d.y);
    if (d.y < 0.0f) t = (std::min)(t, (rect.min.y - from.y) / d.y);
    return from + d * (std::max)(t, 0.0f);
}

// The `order`th arc from a box to another, off the straight way to its right:
// one there and one back stand apart.
[[nodiscard]] std::array<Point, 4> arc(const Rect& a, const Rect& b, const int order, const bool alone) noexcept {
    const auto ca = a.centre(), cb = b.centre();
    const auto way = cb - ca;
    const float far = (std::max)(length(way), 1.0f);
    const Point side{way.y / far, -way.x / far};
    const float bow = (alone ? std::clamp(far * 0.06f, 6.0f, 40.0f) : std::clamp(far * 0.13f, 26.0f, 90.0f)) + static_cast<float>(order) * 44.0f;
    const float shift = alone ? 0.0f : 9.0f + static_cast<float>(order) * 9.0f;
    const auto from = ca + side * shift, to = cb + side * shift;
    const auto first = from + way * 0.33f + side * bow, second = from + way * 0.67f + side * bow;
    const auto begins = way_out(a, from, first), ends = way_out(b, to, second);
    return {begins, first, second, ends};
}

// A loop over a box's top.
[[nodiscard]] std::array<Point, 4> loop(const Rect& a, const int order) noexcept {
    const float out = 60.0f + static_cast<float>(order) * 34.0f, half = 22.0f + static_cast<float>(order) * 12.0f;
    const float x = a.centre().x;
    return {Point{x - half * 0.6f, a.min.y}, Point{x - half * 2.0f, a.min.y - out}, Point{x + half * 2.0f, a.min.y - out}, Point{x + half * 0.6f, a.min.y}};
}

// From a pin to a pin: out to the right, in from the left.
[[nodiscard]] std::array<Point, 4> cable(const Point a, const Point b) noexcept {
    const float reach = std::clamp(std::fabs(b.x - a.x) * 0.5f, 30.0f, 220.0f) + (b.x < a.x ? (std::min)((a.x - b.x) * 0.25f, 120.0f) : 0.0f);
    return {a, Point{a.x + reach, a.y}, Point{b.x - reach, b.y}, b};
}

[[nodiscard]] const NodeBox::Pin* pin_of(const NodeBox& box, const std::string_view name, const bool input) noexcept {
    for (const auto& p : box.pins)
        if (p.pin->name == name && p.pin->input == input) return &p;
    return nullptr;
}

} // namespace

Point Wire::point(const float t) const noexcept {
    const float s = 1.0f - t;
    return curve[0] * (s * s * s) + curve[1] * (3.0f * s * s * t) + curve[2] * (3.0f * s * t * t) + curve[3] * (t * t * t);
}

Rect Wire::bounds() const noexcept {
    Rect r{curve[0], curve[0]};
    for (const auto& p : curve) r = joined(r, {p, p});
    return r;
}

int Canvas::box_of(const std::string_view id) const noexcept {
    for (std::size_t i = 0; i < boxes.size(); ++i)
        if (boxes[i].id == id) return static_cast<int>(i);
    return -1;
}

Canvas lay_out(const CanvasGraph& graph, const CanvasWords& words) {
    Canvas out;
    const auto wide = [&](const std::string_view text, const bool title) { return words.width ? words.width(text, title) : letters(text); };
    const bool whole = graph.outer && graph.outer->links && !graph.outer->links->pins;
    out.boxes.reserve(graph.nodes->size() + 1);
    // One with no place of its own stands under the others, in a row.
    float below = 0.0f, beside = 0.0f;
    bool none = true;
    for (const auto& node : *graph.nodes)
        if (node.at) below = none ? node.at->y : (std::max)(below, node.at->y), none = false;
    if (!none) below += 160.0f;
    for (std::size_t i = 0; i < graph.nodes->size(); ++i) {
        const auto& node = (*graph.nodes)[i];
        const auto* kind = graph.schema->node(node.kind);
        NodeBox box{.node = i, .id = node.id};
        if (words.lines) box.lines = words.lines(node);
        // (The icon before the title, a mark after it.)
        float width = wide(node.id, true) + pad * 2.0f + 46.0f;
        for (const auto& text : box.lines) width = (std::max)(width, wide(text, false) + pad * 2.0f);
        std::size_t in = 0, outs = 0;
        if (kind) {
            float widest_in = 0.0f, widest_out = 0.0f;
            for (const auto& p : kind->pins) {
                ++(p.input ? in : outs);
                auto& widest = p.input ? widest_in : widest_out;
                widest = (std::max)(widest, wide(p.label.empty() ? p.name : p.label, false) + pad + pin_radius * 2.0f);
            }
            width = (std::max)(width, widest_in + widest_out + pad * 2.0f);
        }
        width = std::ceil(std::clamp(width, least_width, most_width) / grid) * grid;
        const auto rows = (std::max)(in, outs);
        const float high = head + static_cast<float>(box.lines.size() + rows) * line + (box.lines.empty() && rows == 0 ? 0.0f : pad);
        Point at;
        if (node.at) {
            at = *node.at;
        } else {
            at = {beside, below};
            beside += width + 40.0f;
        }
        box.rect = {at, at + Point{width, high}};
        if (kind) {
            std::size_t row[2] = {0, 0};
            const float first = at.y + head + static_cast<float>(box.lines.size()) * line + pad * 0.5f;
            for (const auto& p : kind->pins)
                box.pins.push_back({&p, {p.input ? at.x : at.x + width, first + (static_cast<float>(row[p.input ? 0 : 1]++) + 0.5f) * line}});
        }
        if (whole) box.handle = Point{box.rect.max.x, box.rect.centre().y};
        out.bounds = out.boxes.empty() ? box.rect : joined(out.bounds, box.rect);
        out.boxes.push_back(std::move(box));
    }
    if (whole && graph.outer->links->from_any) {
        NodeBox box{.id = std::string(any_node)};
        const float width = std::ceil((std::max)(wide(words.any, true) + pad * 2.0f + 30.0f, least_width) / grid) * grid;
        Point at;
        if (graph.any_at) {
            at = *graph.any_at;
        } else if (!out.boxes.empty()) {
            // Over all, a little left of what it leads to: its links pass no other node.
            float sum = 0.0f;
            int count = 0;
            for (const auto& link : *graph.links)
                if (link.from == any_node)
                    if (const int to = out.box_of(link.to); to >= 0) sum += out.boxes[static_cast<std::size_t>(to)].rect.min.x, ++count;
            at = {out.bounds.min.x, out.bounds.min.y - 100.0f};
            if (count > 0) at.x = (std::max)(at.x, sum / static_cast<float>(count) - width - 40.0f);
            at = snapped(at);
        }
        box.rect = {at, at + Point{width, head}};
        box.handle = Point{box.rect.max.x, box.rect.centre().y};
        out.bounds = out.boxes.empty() ? box.rect : joined(out.bounds, box.rect);
        out.boxes.push_back(std::move(box));
    }
    if (!graph.outer || !graph.outer->links) return out;

    std::map<std::string_view, int> by_id;
    for (std::size_t i = 0; i < out.boxes.size(); ++i) by_id.emplace(out.boxes[i].id, static_cast<int>(i));
    const auto box_of = [&](const std::string_view id) {
        const auto it = by_id.find(id);
        return it == by_id.end() ? -1 : it->second;
    };
    std::map<std::pair<int, int>, int> between_two; // how many lead there
    for (const auto& link : *graph.links) ++between_two[{box_of(link.from), box_of(link.to)}];
    std::map<std::pair<int, int>, int> laid;
    const bool choosy = graph.links->size() <= 240; // words beside each other, not over
    for (std::size_t i = 0; i < graph.links->size(); ++i) {
        const auto& link = (*graph.links)[i];
        Wire wire{.link = i, .from = box_of(link.from), .to = box_of(link.to)};
        if (wire.from < 0 || wire.to < 0) continue;
        const auto& a = out.boxes[static_cast<std::size_t>(wire.from)];
        const auto& b = out.boxes[static_cast<std::size_t>(wire.to)];
        const std::pair way{wire.from, wire.to};
        if (graph.outer->links->pins) {
            const auto* out_pin = pin_of(a, link.from_pin, false);
            const auto* in_pin = pin_of(b, link.to_pin, true);
            wire.curve = cable(out_pin ? out_pin->at : Point{a.rect.max.x, a.rect.centre().y}, in_pin ? in_pin->at : Point{b.rect.min.x, b.rect.centre().y});
        } else if (wire.from == wire.to) {
            wire.curve = loop(a.rect, laid[way]++);
        } else {
            const auto back = between_two.find({wire.to, wire.from});
            wire.curve = arc(a.rect, b.rect, laid[way]++, back == between_two.end() && between_two[way] == 1);
        }
        if (words.link) wire.text = words.link(link);
        if (!wire.text.empty()) {
            const Point half{wide(wire.text, false) * 0.5f + 6.0f, label_high * 0.5f};
            constexpr float tries[] = {0.5f, 0.42f, 0.58f, 0.34f, 0.66f, 0.26f, 0.74f};
            for (const float t : tries) {
                const auto at = wire.point(t);
                const Rect place{at - half, at + half};
                if (t == tries[0]) wire.label = place;
                if (!choosy) break;
                const bool over = std::any_of(out.boxes.begin(), out.boxes.end(), [&](const NodeBox& box) { return box.rect.meets(place); })
                                  || std::any_of(out.wires.begin(), out.wires.end(), [&](const Wire& other) { return !other.text.empty() && other.label.meets(place); });
                if (over) continue;
                wire.label = place;
                break;
            }
        }
        out.wires.push_back(std::move(wire));
    }
    return out;
}

Wire pulled(const NodeBox& from, const Pin* pin, const Point to) noexcept {
    Wire wire;
    if (pin) {
        Point at = from.rect.centre();
        for (const auto& p : from.pins)
            if (p.pin == pin) at = p.at;
        wire.curve = pin->input ? cable(to, at) : cable(at, to);
        return wire;
    }
    const auto centre = from.rect.centre();
    const auto start = from.rect.has(to) ? centre : way_out(from.rect, centre, to);
    wire.curve = {start, start + (to - start) * 0.33f, start + (to - start) * 0.67f, to};
    return wire;
}

// --- what is under the mouse ----------------------------------------------------------

float distance(const Wire& wire, const Point p) noexcept {
    constexpr int pieces = 24;
    float best = 1e30f;
    auto a = wire.curve[0];
    for (int i = 1; i <= pieces; ++i) {
        const auto b = wire.point(static_cast<float>(i) / pieces);
        const auto d = b - a, q = p - a;
        const float along = std::clamp((q.x * d.x + q.y * d.y) / (std::max)(d.x * d.x + d.y * d.y, 1e-6f), 0.0f, 1.0f);
        best = (std::min)(best, length(q - d * along));
        a = b;
    }
    return best;
}

Hit hit(const Canvas& canvas, const Point at, const float reach) {
    // The last drawn lies on top.
    for (std::size_t i = canvas.boxes.size(); i-- > 0;) {
        const auto& box = canvas.boxes[i];
        const int index = static_cast<int>(i);
        if (!box.rect.grown((std::max)(pin_radius, handle_radius) + reach).has(at)) continue;
        for (std::size_t k = 0; k < box.pins.size(); ++k)
            if (length(at - box.pins[k].at) <= pin_radius + reach) return {.what = Hit::What::pin, .box = index, .pin = static_cast<int>(k)};
        if (box.handle && length(at - *box.handle) <= handle_radius + reach * 0.5f) return {.what = Hit::What::handle, .box = index};
        if (box.rect.has(at)) return {.what = Hit::What::node, .box = index};
    }
    for (std::size_t i = canvas.wires.size(); i-- > 0;)
        if (!canvas.wires[i].text.empty() && canvas.wires[i].label.has(at)) return {.what = Hit::What::link, .wire = static_cast<int>(i)};
    Hit best;
    float nearest = reach;
    for (std::size_t i = 0; i < canvas.wires.size(); ++i) {
        const auto& wire = canvas.wires[i];
        if (!wire.bounds().grown(reach).has(at)) continue;
        if (const float d = distance(wire, at); d <= nearest) nearest = d, best = {.what = Hit::What::link, .wire = static_cast<int>(i)};
    }
    return best;
}

Taken taken(const Canvas& canvas, const Rect& rect) {
    Taken out;
    for (std::size_t i = 0; i < canvas.boxes.size(); ++i)
        if (canvas.boxes[i].rect.meets(rect)) out.boxes.push_back(static_cast<int>(i));
    for (std::size_t i = 0; i < canvas.wires.size(); ++i)
        if (rect.has(canvas.wires[i].curve[0]) && rect.has(canvas.wires[i].curve[3]) && rect.has(canvas.wires[i].point(0.5f))) out.wires.push_back(static_cast<int>(i));
    return out;
}

} // namespace openrts::graph
