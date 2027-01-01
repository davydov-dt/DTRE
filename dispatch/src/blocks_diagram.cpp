// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A diagram as a block, and what is drawn over it: frames around objects,
// numbered marks, notes, labels with leaders, dimmed areas, the pointer
// (include/openrts/dispatch/blocks.hpp).

#include "blocks_internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace openrts::dispatch {

using namespace detail;

namespace {

ImVec2 operator+(const ImVec2 a, const ImVec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }

// The objects' boxes together.
std::optional<ImRect> box_of(const std::vector<diagram::Pick>& objects, const diagram::Layout& layout, const diagram::Geometry& g) {
    std::optional<ImRect> out;
    for (const auto& pick : objects) {
        const auto b = diagram::object_box(layout, g, pick);
        if (!b) continue;
        if (out) out->Add(*b);
        else out = *b;
    }
    return out;
}

ImVec2 corner_of(const ImRect& b, const std::string& corner) {
    const ImVec2 c = b.GetCenter();
    if (corner == "t") return {c.x, b.Min.y};
    if (corner == "b") return {c.x, b.Max.y};
    if (corner == "l") return {b.Min.x, c.y};
    if (corner == "r") return {b.Max.x, c.y};
    if (corner == "tl") return b.Min;
    if (corner == "tr") return {b.Max.x, b.Min.y};
    if (corner == "bl") return {b.Min.x, b.Max.y};
    if (corner == "br") return b.Max;
    return c;
}

// Where an overlay stands: on its objects' box, or its first point; moved by (dx, dy).
ImVec2 place(const Overlay& o, const diagram::Layout& layout, const diagram::Geometry& g, const ImRect& rect) {
    ImVec2 p = rect.GetCenter();
    if (const auto b = box_of(o.objects, layout, g)) p = corner_of(*b, o.corner);
    else if (!o.points.empty()) p = g.to_screen(o.points.front());
    return {p.x + o.dx, p.y + o.dy};
}

// A box's top left corner from where it stands and how it is anchored there.
ImVec2 anchored(const ImVec2 at, const ImVec2 size, const std::string& anchor) {
    ImVec2 p = at;
    const char h = anchor.empty() ? 'm' : anchor[0];
    const char v = anchor.size() < 2 ? 'm' : anchor[1];
    if (h == 'm') p.x -= size.x / 2;
    else if (h == 'r') p.x -= size.x;
    if (v == 'm') p.y -= size.y / 2;
    else if (v == 'b') p.y -= size.y;
    return {std::floor(p.x), std::floor(p.y)};
}

void dashed_rect(ImDrawList* list, const ImRect& b, const ImU32 colour, const float width) {
    dashes(list, b.Min, {b.Max.x, b.Min.y}, colour, width, 6.0f, 4.0f);
    dashes(list, {b.Max.x, b.Min.y}, b.Max, colour, width, 6.0f, 4.0f);
    dashes(list, b.Max, {b.Min.x, b.Max.y}, colour, width, 6.0f, 4.0f);
    dashes(list, {b.Min.x, b.Max.y}, b.Min, colour, width, 6.0f, 4.0f);
}

// The mouse pointer, as a still picture shows where the dispatcher clicks.
void pointer(ImDrawList* list, const ImVec2 p) {
    const ImVec2 points[] = {{p.x, p.y},           {p.x, p.y + 17.0f},          {p.x + 4.5f, p.y + 13.0f}, {p.x + 8.0f, p.y + 20.0f},
                             {p.x + 11.0f, p.y + 18.5f}, {p.x + 7.5f, p.y + 12.0f}, {p.x + 13.0f, p.y + 12.0f}};
    list->AddConcavePolyFilled(points, 7, IM_COL32(245, 246, 248, 255));
    list->AddPolyline(points, 7, IM_COL32(10, 10, 12, 255), ImDrawFlags_Closed, 1.3f);
}

} // namespace

void draw_codes(const CodesShown& codes, const diagram::Layout& layout, const diagram::LiveState& state, const diagram::Geometry& g, const ImRect& rect) {
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 red = diagram::colour("lamp_red"), yellow = diagram::colour("lamp_yellow"), green = diagram::colour("lamp_green");
    std::vector<std::vector<diagram::Point>> ways;
    for (const auto& r : state.routes) ways.push_back(r.path);
    const float width = std::max(2.0f, g.line * 0.6f), off = g.line * 0.5f + width * 0.5f + 1.5f;
    const auto on_way = [&](const diagram::Layout::Piece& p) { return diagram::Layout::on_path({(p.a.x + p.b.x) / 2, (p.a.y + p.b.y) / 2}, ways, 0.05); };
    std::set<std::string_view> routed; // the sections a route runs over: along it alone
    for (const auto& p : layout.pieces)
        if (codes.contains(p.section) && on_way(p)) routed.insert(p.section);
    list->PushClipRect(rect.Min, rect.Max, true);
    for (const auto& p : layout.pieces) {
        const auto it = codes.find(p.section);
        if (it == codes.end() || (routed.contains(p.section) && !on_way(p))) continue;
        const ImVec2 a = g.to_screen(p.a), b = g.to_screen(p.b);
        const float dx = b.x - a.x, dy = b.y - a.y, length = std::sqrt(dx * dx + dy * dy);
        if (length < 1.0f) continue;
        // On the lower side of the track, whichever way the piece is written.
        const float side = dx < 0.0f ? -1.0f : 1.0f;
        const ImVec2 n{-dy / length * off * side, dx / length * off * side};
        const ImVec2 from = a + n, to = b + n;
        if (it->second != signalling::CabCode::red_yellow) {
            list->AddLine(from, to, it->second == signalling::CabCode::green ? green : yellow, width);
            continue;
        }
        list->AddLine(from, to, yellow, width);
        dashes(list, from, to, red, width, 8.0f, 8.0f);
    }
    list->PopClipRect();
}

void draw_overlays(const std::vector<Overlay>& overlays, const diagram::Layout& layout, const diagram::Geometry& g, const ImRect& rect,
                   Context& context) {
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    list->PushClipRect(rect.Min, rect.Max, true);
    for (const auto& o : overlays) {
        const ImU32 col = tone_colour(o.tone);
        const std::string& k = o.kind;
        if (k == "frame") {
            std::optional<ImRect> b = box_of(o.objects, layout, g);
            if (!b && o.points.size() >= 2) {
                const ImVec2 a = g.to_screen(o.points[0]);
                const ImVec2 c = g.to_screen(o.points[1]);
                b = ImRect{{std::min(a.x, c.x), std::min(a.y, c.y)}, {std::max(a.x, c.x), std::max(a.y, c.y)}};
            }
            if (!b) continue;
            b->Expand(o.pad);
            b->Translate({o.dx, o.dy});
            if (o.dash) dashed_rect(list, *b, col, 2.0f);
            else list->AddRect(b->Min, b->Max, col, 3.0f, 0, o.width > 0.0f ? o.width : 2.0f);
            if (o.number > 0) number_mark(list, b->Min.x - 4.0f, b->Min.y - 4.0f, o.number, 10.0f, o.toned ? col : 0);
            if (!o.text.empty()) {
                const Face f = face(context, o.font);
                const ImVec2 size = text_size(f, o.text);
                const ImVec2 at{b->Min.x + (o.number > 0 ? 12.0f : 0.0f), b->Min.y - size.y - 3.0f};
                list->AddRectFilled({at.x - 3.0f, at.y - 1.0f}, {at.x + size.x + 3.0f, at.y + size.y + 1.0f}, diagram::mix(window, IM_COL32_BLACK, 0.3f), 2.0f);
                text_at(list, f, at, col, o.text);
            }
        } else if (k == "ring") {
            const ImVec2 p = place(o, layout, g, rect);
            const float r = o.width > 0.0f ? o.width : g.line * 2.6f;
            if (o.dash) {
                ImVec2 prev{p.x + r, p.y};
                for (int a = 1; a <= 24; ++a) {
                    const float t = static_cast<float>(a) / 24.0f * 6.2831853f;
                    const ImVec2 next{p.x + r * std::cos(t), p.y + r * std::sin(t)};
                    if (a % 2 == 1) list->AddLine(prev, next, col, 2.0f);
                    prev = next;
                }
            } else {
                list->AddCircle(p, r, col, 28, 2.0f);
            }
        } else if (k == "mark") {
            const ImVec2 p = place(o, layout, g, rect);
            number_mark(list, p.x, p.y, o.number, o.width > 0.0f ? o.width : 10.0f, o.tone == Tone::error ? 0 : col);
        } else if (k == "note") {
            // A box of a few lines: its title bold, each line in its tone.
            const Face bold = face(context, "bold");
            const Face plain = face(context, o.font);
            const float pad = 8.0f;
            float w = o.width;
            const float wrap = w > 0.0f ? w - 2 * pad : 0.0f;
            float h = pad;
            float widest = 0.0f;
            if (!o.title.empty()) {
                const ImVec2 s = text_size(bold, o.title, wrap);
                widest = std::max(widest, s.x);
                h += s.y + 3.0f;
            }
            for (const auto& [line, tone] : o.lines) {
                const ImVec2 s = text_size(plain, line, wrap);
                widest = std::max(widest, s.x);
                h += s.y + 2.0f;
            }
            h += pad - 2.0f;
            if (w <= 0.0f) w = widest + 2 * pad;
            const ImVec2 p = anchored(place(o, layout, g, rect), {w, h}, o.anchor == "mm" ? "lt" : o.anchor);
            list->AddRectFilled(p, {p.x + w, p.y + h}, IM_COL32(24, 26, 31, 245), 3.0f);
            list->AddRect(p, {p.x + w, p.y + h}, diagram::mix(col, window, 0.3f), 3.0f, 0, 1.5f);
            float y = p.y + pad;
            if (!o.title.empty()) {
                text_at(list, bold, {p.x + pad, y}, col, o.title, wrap);
                y += text_size(bold, o.title, wrap).y + 3.0f;
            }
            for (const auto& [line, tone] : o.lines) {
                text_at(list, plain, {p.x + pad, y}, tone_colour(tone), line, wrap);
                y += text_size(plain, line, wrap).y + 2.0f;
            }
        } else if (k == "label") {
            // A short text in a small box, a leader from it when `to` or a second point is given.
            const Face f = face(context, o.font);
            const ImVec2 size = text_size(f, o.text);
            const ImVec2 at = place(o, layout, g, rect);
            const ImVec2 p = anchored(at, {size.x + 10.0f, size.y + 4.0f}, o.anchor);
            const ImRect box{p, {p.x + size.x + 10.0f, p.y + size.y + 4.0f}};
            std::optional<ImVec2> end;
            if (o.to) {
                if (const auto b = diagram::object_box(layout, g, *o.to)) end = b->GetCenter();
            } else if (o.objects.empty() && o.points.size() >= 2) {
                end = g.to_screen(o.points[1]);
            } else if (!o.objects.empty() && (o.dx != 0.0f || o.dy != 0.0f)) {
                if (const auto b = box_of(o.objects, layout, g)) end = corner_of(*b, o.corner);
            }
            if (end && !box.Contains(*end)) {
                const ImVec2 c = box.GetCenter();
                const ImVec2 from{std::clamp(end->x, box.Min.x, box.Max.x), std::clamp(end->y, box.Min.y, box.Max.y)};
                (void)c;
                list->AddLine(from, *end, col, 1.5f);
            }
            list->AddRectFilled(box.Min, box.Max, IM_COL32(20, 22, 26, 240), 3.0f);
            list->AddRect(box.Min, box.Max, col, 3.0f, 0, 1.5f);
            text_at(list, f, {box.Min.x + 5.0f, box.Min.y + 2.0f}, o.tone == Tone::normal ? ImGui::GetColorU32(ImGuiCol_Text) : diagram::mix(col, IM_COL32_WHITE, 0.35f), o.text);
        } else if (k == "leader") {
            const ImVec2 a = place(o, layout, g, rect);
            std::optional<ImVec2> b;
            if (o.to) {
                if (const auto box = diagram::object_box(layout, g, *o.to)) b = box->GetCenter();
            } else if (o.points.size() >= 2) {
                b = g.to_screen(o.points[1]);
            }
            if (b) list->AddLine(a, *b, col, 1.5f);
        } else if (k == "line" || k == "glow") {
            if (o.points.size() < 2) continue;
            const float w = o.width > 0.0f ? o.width : k == "glow" ? g.line * 2.3f : 2.0f;
            const ImU32 c = k == "glow" ? diagram::mix(col, window, 0.66f) : col;
            for (std::size_t i = 0; i + 1 < o.points.size(); ++i) {
                const ImVec2 a = g.to_screen(o.points[i]) + ImVec2{o.dx, o.dy};
                const ImVec2 b = g.to_screen(o.points[i + 1]) + ImVec2{o.dx, o.dy};
                if (o.dash) dashes(list, a, b, c, w, 7.0f, 5.0f);
                else list->AddLine(a, b, c, w);
            }
        } else if (k == "cursor") {
            pointer(list, place(o, layout, g, rect));
        } else if (k == "dim") {
            ImRect b = rect;
            if (o.points.size() >= 2) {
                const ImVec2 a = g.to_screen(o.points[0]);
                const ImVec2 c = g.to_screen(o.points[1]);
                b = ImRect{{std::min(a.x, c.x), std::min(a.y, c.y)}, {std::max(a.x, c.x), std::max(a.y, c.y)}};
            }
            list->AddRectFilled(b.Min, b.Max, (window & 0x00FFFFFF) | (static_cast<ImU32>(o.fraction > 0.0f ? o.fraction * 255.0f : 150.0f) << 24));
            if (!o.text.empty()) {
                const Face f = face(context, o.font.empty() ? "bold" : o.font);
                const ImVec2 size = text_size(f, o.text);
                text_at(list, f, {b.GetCenter().x - size.x / 2, b.Min.y + 8.0f}, col, o.text);
            }
        } else if (k == "pill") {
            // A running delay at an object: a pie and the time left.
            const Face f = face(context, "mono");
            const float rr = 6.5f;
            const float tw = text_size(f, o.text).x;
            const float pw = 6 + 2 * rr + 4 + tw + 6;
            const float ph = 19.0f;
            const ImVec2 p = anchored(place(o, layout, g, rect), {pw, ph}, o.anchor);
            list->AddRectFilled(p, {p.x + pw, p.y + ph}, IM_COL32(14, 14, 16, 255), ph / 2);
            list->AddRect(p, {p.x + pw, p.y + ph}, col, ph / 2, 0, 1.5f);
            countdown_at(list, {p.x + 6 + rr, p.y + ph / 2}, rr - 1.0f, o.fraction, col, IM_COL32(14, 14, 16, 255));
            text_at(list, f, {p.x + 6 + 2 * rr + 4, p.y + (ph - f.size) / 2}, col, o.text);
        } else if (k == "text") {
            const Face f = face(context, o.font);
            const ImVec2 size = text_size(f, o.text, o.width);
            const ImVec2 p = anchored(place(o, layout, g, rect), size, o.anchor);
            text_at(list, f, p, col, o.text, o.width);
        }
    }
    list->PopClipRect();
}

diagram::Geometry draw_diagram(DiagramView& view, Context& context, const ImVec2 size, const char* id) {
    const diagram::Layout* layout = view.layout;
    if (!layout && context.layout) layout = context.layout(view.station);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImRect rect{p, p + size};
    ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    if (!layout) return {};
    if (view.pending_state) {
        live_state_from(*view.pending_state, layout, view.state);
        view.pending_state.reset();
    }
    diagram::DrawOptions options;
    options.view = view.view;
    options.yscale = view.yscale;
    options.section_names = view.section_names;
    options.track_numbers = view.track_numbers;
    options.stretches = view.stretches;
    options.platforms = view.platforms;
    options.stretch_arrows = view.stretch_arrows;
    options.train_numbers = view.train_numbers;
    options.still = context.still;
    options.time = context.time;
    options.background = ImGui::GetColorU32(ImGuiCol_WindowBg);
    options.fonts = context.fonts ? &context.fonts->diagram : nullptr;
    diagram::Interaction interaction;
    auto* list = ImGui::GetWindowDrawList();
    const auto geometry = diagram::draw(list, rect, *layout, view.state, options, &interaction);
    if (interaction.hovered || interaction.clicked || interaction.right_clicked || interaction.middle_clicked) {
        context.interaction = interaction;
        context.interaction_id = id;
    }
    draw_overlays(view.overlays, *layout, geometry, rect, context);
    if (view.frame) list->AddRect(rect.Min, rect.Max, ImGui::GetColorU32(ImGuiCol_Border));
    return geometry;
}

} // namespace openrts::dispatch
