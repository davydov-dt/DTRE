// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Blocks of the signals' editor and the topology (sheets 38-45): the kinds this group's
// scenes need beyond the common ones (include/openrts/dispatch/blocks.hpp),
// registered by name for {kind: "…"} in a scene. Every text they show is the
// scene's own (data), a colour is a meaning's name (diagram::colour) or a tone.
//
//   {kind: "editor_bar", buttons: [{icon: "play|pause|stop", text, key, disabled, action}], launch: "shown",
//    launch_width, after: [{text, key, action}], mode: "…"}
//        the map editor's main bar: play, pause, stop, the launch settings, «Собрать», the mode at the right
//   {kind: "lens_view", height, top, bottom, axis: "y, м", ticks: ["5,0", …], mast: 7.55, housings: [[7.41, 7.12], …],
//    lenses: [{name, colour, y, lights: 3, title, sub, selected}]}
//        a signal's model from the front: its lenses at their heights, the heads' lights merged into each
//   {kind: "aspect_matrix", label_width, columns: ["…"], rows: [{name, cells: [{lights: "Ж* Ж", text, was}]}]}
//        which row of a signal's table works in each case: its lenses («*»: flashing), a changed cell tinted
//   {kind: "author_diagram", height, frame, diagram: {…the diagram block's keys…}, grid: true,
//    sections: {"1СП": "local", …}, selected_section, stubs: [{section, a: [x, y], b: [x, y]}],
//    joints: {skip: [[x, y]], add: [[x, y]], gauge: [[x, y]], gauge_mark: "г", ghost: [{at: [x, y], tone}]},
//    shapes: [{disc: [x, y], radius, tone, glyph: "updown"} | {arrow: [[x, y], [x, y]], tone, from_gap, to_gap}],
//    handles: [{button: "…", tone, action, at: [x, y], dx, dy, anchor: "rt", leader: [x, y]}]}
//        a station's diagram as the topology's editor shows it: the sections in colours of their own, the
//        insulated joints as strokes (a fouling-point one flagged, a proposed or a former one ghosted), the
//        grid's cells, handles (real buttons) at their places
//   {kind: "author_legend", items: [["section|joint|gauge|ghost|selected|dash|ring|dot|handle|light|lens", "colour", "text", "mark"]]}
//        the signs of the two above
//   {kind: "stretch_line", height, length: 9100, stations: [{name, sub, border}, {…}],
//    tracks: [{name, dir: -1, note, other: {text, tone, dim, chip}, blocks: [{name, length, text, signal, selected, signal_selected}]}]}
//        a stretch between two stations to scale: its tracks' block sections and their signals

#include "blocks_internal.hpp"
#include "sheets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using core::json5::Value;
using namespace detail;

namespace {

ImVec2 operator+(const ImVec2 a, const ImVec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }
ImVec2 operator-(const ImVec2 a, const ImVec2 b) noexcept { return {a.x - b.x, a.y - b.y}; }
ImVec2 operator*(const ImVec2 a, const float k) noexcept { return {a.x * k, a.y * k}; }

constexpr ImU32 light = IM_COL32(236, 238, 242, 255); // a joint's rim, a handle's edge
constexpr ImU32 ink = IM_COL32(12, 12, 14, 255);
constexpr ImU32 magenta = IM_COL32(255, 0, 255, 255); // diagram::colour() of an unknown name

// ---------------------------------------------------------------- reading the scene's object

std::string str(const Value& o, const char* key) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_string() ? v->string : std::string();
}
float num(const Value& o, const char* key, const float fallback = 0.0f) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_number() ? static_cast<float>(v->number) : fallback;
}
bool flag(const Value& o, const char* key, const bool fallback = false) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_boolean() ? v->boolean : fallback;
}
const std::vector<Value>& arr(const Value& o, const char* key) {
    static const std::vector<Value> none;
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_array() ? v->items : none;
}
bool is_point(const Value* v) {
    return v && v->is_array() && v->items.size() == 2 && v->items[0].is_number() && v->items[1].is_number();
}
diagram::Point point_of(const Value& v) {
    return {v.items[0].number, v.items[1].number};
}
std::vector<diagram::Point> points_of(const Value& o, const char* key) {
    std::vector<diagram::Point> out;
    for (const auto& p : arr(o, key))
        if (is_point(&p)) out.push_back(point_of(p));
    return out;
}

// A block's model, made of its data once.
template <typename T, typename Make>
T& model_of(Block& b, Make make) {
    if (!b.model) {
        static const Value none;
        b.model = std::make_shared<T>(make(b.data ? *b.data : none));
    }
    return *std::static_pointer_cast<T>(b.model);
}

// A colour by its name: a meaning of the diagram's style ("selected", "lamp_yellow", "yellow"), a tone, "dim".
ImU32 named_colour(const std::string& name, const ImU32 fallback) {
    if (name.empty()) return fallback;
    if (name == "dim") return ImGui::GetColorU32(ImGuiCol_TextDisabled);
    if (const ImU32 c = diagram::colour(name); c != magenta) return c;
    if (const ImU32 c = diagram::colour("lamp_" + name); c != magenta) return c;
    if (const Tone tone = tone_from(name); tone != Tone::normal) return tone_colour(tone);
    return fallback;
}

// A box's top left corner from where it stands: l/m/r then t/m/b.
ImVec2 anchored(const ImVec2 at, const ImVec2 size, const std::string& anchor) {
    ImVec2 p = at;
    const char h = anchor.empty() ? 'l' : anchor[0];
    const char v = anchor.size() < 2 ? 't' : anchor[1];
    if (h == 'm') p.x -= size.x / 2;
    else if (h == 'r') p.x -= size.x;
    if (v == 'm') p.y -= size.y / 2;
    else if (v == 'b') p.y -= size.y;
    return {std::floor(p.x), std::floor(p.y)};
}

void text_anchored(ImDrawList* list, const Face& f, const ImVec2 at, const std::string& anchor, const ImU32 colour, const std::string& s) {
    text_at(list, f, anchored(at, text_size(f, s), anchor), colour, s);
}

// A dashed circle: a flashing lens of a still picture.
void dashed_ring(ImDrawList* list, const ImVec2 c, const float r, const ImU32 colour) {
    constexpr int steps = 24;
    ImVec2 prev{c.x + r, c.y};
    for (int a = 1; a <= steps; ++a) {
        const float t = static_cast<float>(a) / static_cast<float>(steps) * 6.2831853f;
        const ImVec2 next{c.x + r * std::cos(t), c.y + r * std::sin(t)};
        if (a % 2 == 1) list->AddLine(prev, next, colour, 1.5f);
        prev = next;
    }
}

float block_height(const Block& b, const float fallback) {
    if (b.height > 0.0f) return b.height;
    if (b.height < 0.0f) return std::max(40.0f, ImGui::GetContentRegionAvail().y + b.height);
    return fallback;
}

// ---------------------------------------------------------------- the map editor's main bar

struct BarButton {
    std::string icon;
    std::string text;
    std::string key;
    std::string action;
    bool disabled = false;
};

struct EditorBar {
    std::vector<BarButton> buttons;
    std::vector<BarButton> after;
    std::string launch;
    float launch_width = 420.0f;
    std::string mode;
};

BarButton bar_button_from(const Value& v) {
    return {str(v, "icon"), str(v, "text"), str(v, "key"), str(v, "action"), flag(v, "disabled")};
}

void bar_icon(ImDrawList* list, const std::string& icon, const ImVec2 c, const float s, const ImU32 colour) {
    if (icon == "play") {
        list->AddTriangleFilled({c.x - s * 0.4f, c.y - s * 0.5f}, {c.x + s * 0.5f, c.y}, {c.x - s * 0.4f, c.y + s * 0.5f}, colour);
    } else if (icon == "pause") {
        list->AddRectFilled({c.x - s * 0.36f, c.y - s * 0.45f}, {c.x - s * 0.1f, c.y + s * 0.45f}, colour);
        list->AddRectFilled({c.x + s * 0.1f, c.y - s * 0.45f}, {c.x + s * 0.36f, c.y + s * 0.45f}, colour);
    } else if (icon == "stop") {
        list->AddRectFilled({c.x - s * 0.4f, c.y - s * 0.4f}, {c.x + s * 0.4f, c.y + s * 0.4f}, colour);
    }
}

void editor_bar(Block& b, Context& context) {
    auto& m = model_of<EditorBar>(b, [](const Value& o) {
        EditorBar bar;
        for (const auto& v : arr(o, "buttons")) bar.buttons.push_back(bar_button_from(v));
        for (const auto& v : arr(o, "after")) bar.after.push_back(bar_button_from(v));
        bar.launch = str(o, "launch");
        bar.launch_width = num(o, "launch_width", 420.0f);
        bar.mode = str(o, "mode");
        return bar;
    });
    const ImGuiStyle& style = ImGui::GetStyle();
    const Face small = face(context, "small");
    const float fh = ImGui::GetFrameHeight();
    const float th = ImGui::GetTextLineHeight();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float right = start.x + ImGui::GetContentRegionAvail().x;
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    float x = start.x;
    int id = 0;
    const auto button = [&](const BarButton& bt) {
        const float icon_w = bt.icon.empty() ? 0.0f : 20.0f;
        const float key_w = bt.key.empty() ? 0.0f : text_size(small, bt.key).x + 10.0f;
        const float w = std::ceil(2 * style.FramePadding.x + 4.0f + icon_w + ImGui::CalcTextSize(bt.text.c_str()).x + key_w);
        ImGui::SetCursorScreenPos({x, start.y});
        ImGui::PushID(id++);
        if (bt.disabled) ImGui::BeginDisabled();
        const bool pressed = ImGui::InvisibleButton("##bar", {w, fh});
        const bool hovered = ImGui::IsItemHovered();
        const bool held = ImGui::IsItemActive();
        if (bt.disabled) ImGui::EndDisabled();
        ImGui::PopID();
        ImU32 fill = ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
        if (bt.disabled) fill = diagram::mix(fill, window, 0.55f);
        const ImU32 text = ImGui::GetColorU32(bt.disabled ? ImGuiCol_TextDisabled : ImGuiCol_Text);
        list->AddRectFilled({x, start.y}, {x + w, start.y + fh}, fill, style.FrameRounding);
        float tx = x + style.FramePadding.x + 2.0f;
        if (!bt.icon.empty()) {
            bar_icon(list, bt.icon, {tx + 7.0f, start.y + fh / 2}, 13.0f, text);
            tx += icon_w;
        }
        list->AddText({std::floor(tx), std::floor(start.y + (fh - th) / 2)}, text, bt.text.c_str());
        if (!bt.key.empty())
            text_at(list, small, {x + w - style.FramePadding.x - key_w + 8.0f, start.y + (fh - small.size) / 2}, diagram::mix(text, fill, 0.4f), bt.key);
        if (pressed && !bt.action.empty()) context.actions.push_back(bt.action);
        x += w + 6.0f;
    };
    for (const auto& bt : m.buttons) button(bt);
    if (!m.launch.empty()) {
        x += 8.0f;
        const float w = std::min(m.launch_width, std::max(120.0f, right - x));
        ImGui::SetCursorScreenPos({x, start.y});
        ImGui::SetNextItemWidth(w);
        if (ImGui::BeginCombo("##launch", m.launch.c_str())) {
            ImGui::Selectable(m.launch.c_str(), true);
            ImGui::EndCombo();
        }
        x += w + 10.0f;
    }
    for (const auto& bt : m.after) button(bt);
    // The mode at the right edge; under the bar when the window is too narrow for it.
    float bottom = start.y + fh;
    if (!m.mode.empty()) {
        const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        const float w = ImGui::CalcTextSize(m.mode.c_str()).x;
        if (x + 10.0f + w <= right) {
            list->AddText({std::floor(right - w), std::floor(start.y + (fh - th) / 2)}, dim, m.mode.c_str());
        } else {
            const Face plain = face(context, "");
            const float wrap = std::max(80.0f, right - start.x);
            text_at(list, plain, {start.x, bottom + style.ItemSpacing.y}, dim, m.mode, wrap);
            bottom += style.ItemSpacing.y + text_size(plain, m.mode, wrap).y;
        }
    }
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy({std::max(1.0f, right - start.x), bottom - start.y});
}

// ---------------------------------------------------------------- a signal model's lenses from the front

struct Lens {
    std::string name;
    std::string colour;
    std::string title;
    std::string sub;
    float y = 0.0f;
    int lights = 0;
    bool selected = false;
};

struct LensView {
    float top = 8.0f;
    float bottom = 5.0f;
    float mast = 7.5f;
    std::string axis;
    std::vector<std::pair<std::string, float>> ticks;
    std::vector<std::pair<float, float>> housings;
    std::vector<Lens> lenses;
};

void lens_view(Block& b, Context& context) {
    auto& m = model_of<LensView>(b, [](const Value& o) {
        LensView view;
        view.top = num(o, "top", 8.0f);
        view.bottom = num(o, "bottom", 5.0f);
        view.mast = num(o, "mast", view.top);
        view.axis = str(o, "axis");
        for (const auto& t : arr(o, "ticks")) {
            if (!t.is_string()) continue;
            std::string number = t.string;
            std::replace(number.begin(), number.end(), ',', '.');
            view.ticks.emplace_back(t.string, std::strtof(number.c_str(), nullptr));
        }
        for (const auto& h : arr(o, "housings"))
            if (is_point(&h)) view.housings.emplace_back(static_cast<float>(h.items[0].number), static_cast<float>(h.items[1].number));
        for (const auto& l : arr(o, "lenses")) {
            Lens lens;
            lens.name = str(l, "name");
            lens.colour = str(l, "colour");
            lens.title = str(l, "title");
            lens.sub = str(l, "sub");
            lens.y = num(l, "y");
            lens.lights = static_cast<int>(num(l, "lights"));
            lens.selected = flag(l, "selected");
            view.lenses.push_back(std::move(lens));
        }
        return view;
    });
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float h = block_height(b, 490.0f);
    auto* list = ImGui::GetWindowDrawList();
    const Face small = face(context, "small");
    const Face plain = face(context, "");
    const Face bold = face(context, "bold");
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const float y0 = p.y + 20.0f;
    const float y1 = p.y + h - 4.0f;
    const float span = std::max(0.01f, m.top - m.bottom);
    const auto Y = [&](const float metres) { return y0 + (m.top - metres) / span * (y1 - y0); };
    list->PushClipRect(p, {p.x + width, p.y + h}, true);
    // The axis of heights.
    const float ax = p.x + 38.0f;
    list->AddLine({ax, Y(m.top)}, {ax, Y(m.bottom)}, ImGui::GetColorU32(ImGuiCol_Border));
    for (const auto& [label, metres] : m.ticks) {
        list->AddLine({ax - 4.0f, Y(metres)}, {ax, Y(metres)}, dim);
        text_anchored(list, small, {ax - 6.0f, Y(metres)}, "rm", dim, label);
    }
    if (!m.axis.empty()) text_anchored(list, small, {ax - 2.0f, p.y + 1.0f}, "rt", dim, m.axis);
    // The mast, the heads' housings, the lenses.
    const float cx = p.x + 116.0f;
    const float r = 17.0f;
    list->AddRectFilled({cx - 5.0f, Y(m.mast)}, {cx + 5.0f, y1}, IM_COL32(98, 104, 114, 255));
    for (const auto& [from, to] : m.housings) {
        const ImVec2 a{cx - r - 9.0f, Y(from) - r - 9.0f};
        const ImVec2 c{cx + r + 9.0f, Y(to) + r + 9.0f};
        list->AddRectFilled(a, c, IM_COL32(22, 24, 28, 255), r);
        list->AddRect(a, c, IM_COL32(110, 116, 126, 255), r, 0, 1.5f);
    }
    for (const auto& lens : m.lenses) {
        const ImVec2 c{cx, Y(lens.y)};
        const ImU32 colour = named_colour(lens.colour, diagram::colour("lamp_off"));
        list->AddCircleFilled(c, r, colour, 28);
        list->AddCircle(c, r, IM_COL32(206, 210, 218, 255), 28, 1.0f);
        if (lens.selected) list->AddCircle(c, r + 5.0f, diagram::colour("selected"), 32, 2.0f);
        // The heads' own lights that were merged into this lens: small dots.
        for (int k = 0; k < lens.lights; ++k) {
            const ImVec2 d{cx + r + 18.0f + static_cast<float>(k) * 9.0f, c.y - r + 3.0f};
            list->AddCircleFilled(d, 3.0f, colour, 10);
            list->AddCircle(d, 3.0f, IM_COL32(206, 210, 218, 255), 10, 1.0f);
        }
        const float lx = cx + r + 56.0f;
        list->AddLine({cx + r + 2.0f, c.y}, {lx - 4.0f, c.y}, dim, 1.0f);
        const float room = std::max(60.0f, p.x + width - lx);
        const Face& f = lens.selected ? bold : plain;
        text_at(list, f, {lx, c.y - 9.0f}, text, lens.title, room);
        text_at(list, small, {lx, c.y - 9.0f + text_size(f, lens.title, room).y + 2.0f}, dim, lens.sub, room);
    }
    list->PopClipRect();
    ImGui::Dummy({width, h});
}

// ---------------------------------------------------------------- lenses in a row; the matrix of a signal's table

struct LampSpec {
    std::string colour;
    bool flashing = false;
};

// "Ж* Ж": the lit lenses by their letters, «*» after a flashing one.
std::vector<LampSpec> lamps_from(const std::string& spec) {
    static const std::pair<const char*, const char*> letters[] = {
        {"Ж", "lamp_yellow"}, {"З", "lamp_green"}, {"К", "lamp_red"}, {"Б", "lamp_white"}, {"С", "lamp_blue"}};
    std::vector<LampSpec> out;
    std::size_t at = 0;
    while (at < spec.size()) {
        const std::size_t end = std::min(spec.find(' ', at), spec.size());
        const std::string token = spec.substr(at, end - at);
        at = end + 1;
        if (token.empty()) continue;
        LampSpec lamp{"lamp_off", token.back() == '*'};
        for (const auto& [letter, colour] : letters)
            if (token.starts_with(letter)) lamp.colour = colour;
        out.push_back(lamp);
    }
    return out;
}

float lamps_width(const std::vector<LampSpec>& lamps, const float r = 6.0f) {
    float w = 0.0f;
    for (const auto& lamp : lamps) w += 2 * r + 5.0f + (lamp.flashing ? 5.0f : 0.0f);
    return lamps.empty() ? 0.0f : w - 5.0f;
}

// The lamps from x, centred on cy; a flashing one is lit while `lit`, in a still picture lit and ringed.
void draw_lamps(ImDrawList* list, const std::vector<LampSpec>& lamps, float x, const float cy, const Context& context, const float r = 6.0f) {
    const bool phase = context.still || std::fmod(context.time, 1.0) < 0.6;
    for (const auto& lamp : lamps) {
        if (lamp.flashing) x += 2.5f;
        const ImVec2 c{x + r, cy};
        const ImU32 colour = diagram::colour(lamp.colour);
        const bool on = !lamp.flashing || phase;
        list->AddCircleFilled(c, r, on ? colour : diagram::mix(colour, IM_COL32(22, 24, 28, 255), 0.82f), 16);
        list->AddCircle(c, r, IM_COL32(206, 210, 218, 255), 16, 1.0f);
        if (lamp.flashing) dashed_ring(list, c, r + 3.5f, colour);
        x += 2 * r + 5.0f + (lamp.flashing ? 2.5f : 0.0f);
    }
}

struct MatrixCell {
    std::vector<LampSpec> lamps;
    std::string text;
    std::string was;
};

struct MatrixRow {
    std::string name;
    std::vector<MatrixCell> cells;
};

struct AspectMatrix {
    float label_width = 130.0f;
    std::vector<std::string> columns;
    std::vector<MatrixRow> rows;
};

void aspect_matrix(Block& b, Context& context) {
    auto& m = model_of<AspectMatrix>(b, [](const Value& o) {
        AspectMatrix matrix;
        matrix.label_width = num(o, "label_width", 130.0f);
        for (const auto& c : arr(o, "columns"))
            if (c.is_string()) matrix.columns.push_back(c.string);
        for (const auto& r : arr(o, "rows")) {
            MatrixRow row;
            row.name = str(r, "name");
            for (const auto& c : arr(r, "cells")) row.cells.push_back({lamps_from(str(c, "lights")), str(c, "text"), str(c, "was")});
            matrix.rows.push_back(std::move(row));
        }
        return matrix;
    });
    if (m.columns.empty()) return;
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const Face plain = face(context, "");
    const Face small = face(context, "small");
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 line = ImGui::GetColorU32(ImGuiCol_TableBorderLight);
    const float lw = std::min(m.label_width, width * 0.3f);
    const float cw = (width - lw) / static_cast<float>(m.columns.size());
    // The cases along the top, each wrapped in its column.
    float head = 0.0f;
    for (const auto& title : m.columns) head = std::max(head, text_size(plain, title, cw - 12.0f).y);
    for (std::size_t j = 0; j < m.columns.size(); ++j)
        text_at(list, plain, {p.x + lw + static_cast<float>(j) * cw + 8.0f, p.y + 2.0f}, dim, m.columns[j], cw - 12.0f);
    float y = p.y + head + 6.0f;
    const float top = y;
    for (std::size_t i = 0; i < m.rows.size(); ++i) {
        const auto& row = m.rows[i];
        // What it was goes under the row's number where a cell is too narrow for both.
        bool two_lines = false;
        for (const auto& cell : row.cells) {
            const float need = 8.0f + lamps_width(cell.lamps) + 8.0f + text_size(plain, cell.text).x + (cell.was.empty() ? 0.0f : 10.0f + text_size(small, cell.was).x) + 8.0f;
            two_lines = two_lines || need > cw;
        }
        const float name_h = text_size(plain, row.name, lw - 12.0f).y;
        const float rh = std::max(two_lines ? 46.0f : 30.0f, name_h + 10.0f);
        const float cy = y + (two_lines ? 15.0f : rh / 2);
        if (i % 2 == 1) list->AddRectFilled({p.x, y}, {p.x + width, y + rh}, ImGui::GetColorU32(ImGuiCol_TableRowBgAlt));
        text_at(list, plain, {p.x + 8.0f, y + (rh - name_h) / 2}, text, row.name, lw - 12.0f);
        for (std::size_t j = 0; j < row.cells.size() && j < m.columns.size(); ++j) {
            const auto& cell = row.cells[j];
            const float cx = p.x + lw + static_cast<float>(j) * cw;
            if (!cell.was.empty()) list->AddRectFilled({cx + 1.0f, y + 1.0f}, {cx + cw - 1.0f, y + rh - 1.0f}, diagram::mix(diagram::colour("warn"), window, 0.82f));
            list->PushClipRect({cx, y}, {cx + cw, y + rh}, true);
            draw_lamps(list, cell.lamps, cx + 8.0f, cy, context);
            const float tx = cx + 8.0f + lamps_width(cell.lamps) + 8.0f;
            text_at(list, plain, {tx, cy - plain.size / 2}, text, cell.text);
            if (!cell.was.empty()) {
                const ImVec2 size = text_size(small, cell.was);
                if (two_lines) text_at(list, small, {tx, y + 28.0f}, diagram::colour("warn"), cell.was);
                else text_at(list, small, {cx + cw - 8.0f - size.x, cy - size.y / 2}, diagram::colour("warn"), cell.was);
            }
            list->PopClipRect();
        }
        y += rh;
        list->AddLine({p.x, y}, {p.x + width, y}, line);
    }
    for (std::size_t j = 0; j <= m.columns.size(); ++j) {
        const float x = std::min(p.x + lw + static_cast<float>(j) * cw, p.x + width - 1.0f);
        list->AddLine({x, top}, {x, y}, line);
    }
    ImGui::Dummy({width, y - p.y + 2.0f});
}

// ---------------------------------------------------------------- the topology editor's diagram

struct Stub {
    std::string section;
    diagram::Point a;
    diagram::Point b;
};

struct GhostJoint {
    diagram::Point at;
    std::string tone;
};

struct Shape {
    std::string kind; // disc, arrow
    std::vector<diagram::Point> points;
    std::string tone;
    std::string glyph;
    float radius = 10.0f;
    float from_gap = 0.0f;
    float to_gap = 0.0f;
};

struct Handle {
    std::vector<Item> items; // the button
    diagram::Point at;
    float dx = 0.0f;
    float dy = 0.0f;
    std::string anchor;
    std::optional<diagram::Point> leader;
};

struct AuthorDiagram {
    std::shared_ptr<DiagramView> view;
    bool frame = false;
    bool grid = false;
    std::map<std::string, std::string, std::less<>> sections;
    std::string selected;
    std::vector<Stub> stubs;
    bool joints = false;
    std::vector<diagram::Point> skip;
    std::vector<diagram::Point> extra;
    std::vector<diagram::Point> gauge;
    std::string gauge_mark;
    std::vector<GhostJoint> ghosts;
    std::vector<Shape> shapes;
    std::vector<Handle> handles;
};

AuthorDiagram author_diagram_from(const Value& o) {
    AuthorDiagram d;
    static const Value none;
    const auto* view = o.find("diagram");
    d.view = diagram_from(view ? *view : none);
    d.frame = flag(o, "frame");
    d.grid = flag(o, "grid");
    if (const auto* s = o.find("sections"); s && s->is_object())
        for (const auto& [section, colour] : s->members)
            if (colour.is_string()) d.sections[section] = colour.string;
    d.selected = str(o, "selected_section");
    for (const auto& s : arr(o, "stubs")) {
        const auto* a = s.find("a");
        const auto* c = s.find("b");
        if (is_point(a) && is_point(c)) d.stubs.push_back({str(s, "section"), point_of(*a), point_of(*c)});
    }
    if (const auto* j = o.find("joints"); j && j->is_object()) {
        d.joints = true;
        d.skip = points_of(*j, "skip");
        d.extra = points_of(*j, "add");
        d.gauge = points_of(*j, "gauge");
        d.gauge_mark = str(*j, "gauge_mark");
        for (const auto& g : arr(*j, "ghost"))
            if (const auto* at = g.find("at"); is_point(at)) d.ghosts.push_back({point_of(*at), str(g, "tone")});
    } else {
        d.joints = flag(o, "joints");
    }
    for (const auto& s : arr(o, "shapes")) {
        Shape shape;
        shape.tone = str(s, "tone");
        shape.glyph = str(s, "glyph");
        shape.from_gap = num(s, "from_gap");
        shape.to_gap = num(s, "to_gap");
        if (const auto* disc = s.find("disc"); is_point(disc)) {
            shape.kind = "disc";
            shape.points.push_back(point_of(*disc));
            shape.radius = num(s, "radius", 10.0f);
        } else if (s.find("arrow")) {
            shape.kind = "arrow";
            shape.points = points_of(s, "arrow");
        }
        if (!shape.kind.empty()) d.shapes.push_back(std::move(shape));
    }
    for (const auto& h : arr(o, "handles")) {
        Handle handle;
        handle.items.push_back(item_from(h));
        if (const auto* at = h.find("at"); is_point(at)) handle.at = point_of(*at);
        handle.dx = num(h, "dx");
        handle.dy = num(h, "dy");
        handle.anchor = str(h, "anchor");
        if (const auto* to = h.find("leader"); is_point(to)) handle.leader = point_of(*to);
        d.handles.push_back(std::move(handle));
    }
    return d;
}

bool same(const diagram::Point a, const diagram::Point b) {
    return std::abs(a.x - b.x) < 1e-3 && std::abs(a.y - b.y) < 1e-3;
}
bool among(const std::vector<diagram::Point>& points, const diagram::Point p) {
    return std::any_of(points.begin(), points.end(), [&](const diagram::Point q) { return same(p, q); });
}

// A joint's stroke: its two ends across the track at p, k px to each side.
std::pair<ImVec2, ImVec2> joint_stroke(const diagram::Layout& layout, const diagram::Geometry& g, const diagram::Point p, const float k) {
    const diagram::Point dir = layout.track_direction(p);
    const ImVec2 a = g.to_screen(p);
    const ImVec2 c = g.to_screen({p.x + dir.x * 0.01, p.y + dir.y * 0.01});
    const float l = std::max(1e-6f, std::hypot(c.x - a.x, c.y - a.y));
    const ImVec2 n{-(c.y - a.y) / l, (c.x - a.x) / l};
    return {a - n * k, a + n * k};
}

// An insulated joint over the coloured sections: a dark stroke with a light rim.
void joint_tick(ImDrawList* list, const ImVec2 a, const ImVec2 b) {
    list->AddLine(a, b, light, 5.0f);
    list->AddLine(a, b, ink, 2.6f);
}

// A fouling-point joint's flag with its letter.
void gauge_flag(ImDrawList* list, const ImVec2 corner, const std::string& mark, const Context& context) {
    list->AddRectFilled(corner, {corner.x + 15.0f, corner.y + 15.0f}, light);
    if (mark.empty()) return;
    Face f = face(context, "bold");
    f.size = 13.0f;
    text_anchored(list, f, {corner.x + 7.5f, corner.y + 7.5f}, "mm", ink, mark);
}

// A proposed joint, or the place a moved one had: a ring and a dashed stroke.
void ghost_joint(ImDrawList* list, const ImVec2 centre, const ImVec2 a, const ImVec2 b, const float k, const ImU32 colour) {
    list->AddCircle(centre, k + 4.0f, colour, 24, 1.6f);
    dashes(list, a, b, colour, 3.0f, 3.0f, 2.0f);
}

void author_diagram(Block& b, Context& context) {
    auto& m = model_of<AuthorDiagram>(b, author_diagram_from);
    DiagramView& view = *m.view;
    const diagram::Layout* layout = view.layout;
    if (!layout && context.layout) layout = context.layout(view.station);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size{b.width > 0.0f ? b.width : ImGui::GetContentRegionAvail().x, block_height(b, std::max(80.0f, ImGui::GetContentRegionAvail().y))};
    const ImRect rect{p, p + size};
    // The handles are buttons over the diagram: they take the mouse first.
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton(b.id.empty() ? "##author_diagram" : b.id.c_str(), size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    if (!layout) return;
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
    const diagram::Geometry g = diagram::draw(list, rect, *layout, view.state, options, &interaction);
    if (interaction.hovered || interaction.clicked || interaction.right_clicked || interaction.middle_clicked) {
        context.interaction = interaction;
        context.interaction_id = b.id;
    }
    if (!b.id.empty()) {
        context.diagrams[b.id] = g;
        context.layouts[b.id] = layout;
    }
    const auto G = [&](const diagram::Point q) { return g.to_screen(q); };
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    list->PushClipRect(rect.Min, rect.Max, true);
    // The grid's cells: a dot at each.
    if (m.grid && g.unit > 6.0f) {
        const auto v = view.view.value_or(std::array<double, 4>{layout->view[0], layout->view[1], layout->view[2], layout->view[3]});
        for (int gx = static_cast<int>(std::ceil(v[0])); gx <= static_cast<int>(std::floor(v[2])); ++gx)
            for (int gy = static_cast<int>(std::ceil(v[1])); gy <= static_cast<int>(std::floor(v[3])); ++gy)
                list->AddCircleFilled(G({static_cast<double>(gx), static_cast<double>(gy)}), 1.3f, IM_COL32(74, 80, 92, 255), 6);
    }
    // The sections in their colours over the tracks; the chosen one on a wider band.
    if (!m.sections.empty()) {
        const float w = std::clamp(g.unit * 0.2f, 4.0f, 9.0f);
        const ImU32 chosen = diagram::colour("selected");
        if (!m.selected.empty()) {
            for (const auto& piece : layout->pieces)
                if (piece.section == m.selected) list->AddLine(G(piece.a), G(piece.b), chosen, w + 7.0f);
            for (const auto& stub : m.stubs)
                if (stub.section == m.selected) list->AddLine(G(stub.a), G(stub.b), chosen, w + 7.0f);
        }
        const auto band = [&](const std::string& section, const diagram::Point a, const diagram::Point c) {
            const auto it = m.sections.find(section);
            if (it == m.sections.end()) return;
            const ImU32 colour = named_colour(it->second, diagram::colour("track"));
            list->AddLine(G(a), G(c), colour, w);
            list->AddCircleFilled(G(a), w / 2 - 0.2f, colour, 12);
            list->AddCircleFilled(G(c), w / 2 - 0.2f, colour, 12);
        };
        for (const auto& piece : layout->pieces) band(piece.section, piece.a, piece.b);
        for (const auto& stub : m.stubs) band(stub.section, stub.a, stub.b);
    }
    // The insulated joints.
    if (m.joints) {
        const float k = std::max(7.0f, g.unit * 0.32f);
        const auto tick = [&](const diagram::Point q) {
            const auto [a, c] = joint_stroke(*layout, g, q, k);
            joint_tick(list, a, c);
            if (among(m.gauge, q)) {
                const ImVec2 at = G(q);
                gauge_flag(list, {at.x + 3.0f, at.y - k - 13.0f}, m.gauge_mark, context);
            }
        };
        for (const auto& q : layout->joints)
            if (!among(m.skip, q)) tick(q);
        for (const auto& q : m.extra) tick(q);
        for (const auto& ghost : m.ghosts) {
            const auto [a, c] = joint_stroke(*layout, g, ghost.at, k);
            ghost_joint(list, G(ghost.at), a, c, k, named_colour(ghost.tone, diagram::colour("info")));
        }
    }
    list->PopClipRect();
    draw_overlays(view.overlays, *layout, g, rect, context);
    // Handles drawn as signs: a disc one drags, an arrow from the place the generator gave.
    list->PushClipRect(rect.Min, rect.Max, true);
    for (const auto& shape : m.shapes) {
        const ImU32 colour = named_colour(shape.tone, diagram::colour("preview"));
        if (shape.kind == "disc" && !shape.points.empty()) {
            const ImVec2 c = G(shape.points.front());
            const float r = shape.radius;
            list->AddCircleFilled(c, r, shape.glyph.empty() ? diagram::mix(colour, window, 0.2f) : colour, 24);
            list->AddCircle(c, r, light, 24, 1.4f);
            if (shape.glyph == "updown") { // dragged across the tracks
                const float s = r * 0.62f;
                list->AddLine({c.x, c.y - s + 2.0f}, {c.x, c.y + s - 2.0f}, ink, 1.8f);
                list->AddTriangleFilled({c.x, c.y - s - 1.0f}, {c.x + 3.6f, c.y - s + 3.6f}, {c.x - 3.6f, c.y - s + 3.6f}, ink);
                list->AddTriangleFilled({c.x, c.y + s + 1.0f}, {c.x - 3.6f, c.y + s - 3.6f}, {c.x + 3.6f, c.y + s - 3.6f}, ink);
            }
        } else if (shape.kind == "arrow" && shape.points.size() >= 2) {
            ImVec2 a = G(shape.points[0]);
            ImVec2 c = G(shape.points[1]);
            const float l = std::hypot(c.x - a.x, c.y - a.y);
            if (l <= shape.from_gap + shape.to_gap + 4.0f) continue;
            const ImVec2 u = (c - a) * (1.0f / l);
            a = a + u * shape.from_gap;
            c = c - u * shape.to_gap;
            const ImVec2 base = c - u * 8.0f;
            list->AddLine(a, base, colour, 1.6f);
            list->AddTriangleFilled(c, {base.x - u.y * 5.0f, base.y + u.x * 5.0f}, {base.x + u.y * 5.0f, base.y - u.x * 5.0f}, colour);
        }
    }
    list->PopClipRect();
    if (m.frame || view.frame) list->AddRect(rect.Min, rect.Max, ImGui::GetColorU32(ImGuiCol_Border));
    // The handles: buttons at their places, a leader to what each is about.
    const ImGuiStyle& style = ImGui::GetStyle();
    for (std::size_t i = 0; i < m.handles.size(); ++i) {
        auto& handle = m.handles[i];
        const Item& it = handle.items.front();
        const ImVec2 box{std::ceil(ImGui::CalcTextSize(it.text.c_str()).x + 2 * style.FramePadding.x + 8.0f), ImGui::GetFrameHeight()};
        const ImVec2 at = G(handle.at);
        ImVec2 corner = anchored({at.x + handle.dx, at.y + handle.dy}, box, handle.anchor);
        // Kept inside the diagram.
        corner.x = std::clamp(corner.x, rect.Min.x + 2.0f, std::max(rect.Min.x + 2.0f, rect.Max.x - box.x - 2.0f));
        corner.y = std::clamp(corner.y, rect.Min.y + 2.0f, std::max(rect.Min.y + 2.0f, rect.Max.y - box.y - 2.0f));
        if (handle.leader) {
            const ImVec2 to = G(*handle.leader);
            const ImVec2 from{std::clamp(to.x, corner.x, corner.x + box.x), std::clamp(to.y, corner.y, corner.y + box.y)};
            list->AddLine(from, to, it.tone == Tone::normal ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : tone_colour(it.tone), 1.2f);
        }
        ImGui::SetCursorScreenPos(corner);
        ImGui::PushID(static_cast<int>(i));
        draw_items(handle.items, context);
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(size);
}

// ---------------------------------------------------------------- the signs of the author's diagrams

struct Sign {
    std::string symbol;
    std::string colour;
    std::string text;
    std::string mark;
};

void author_legend(Block& b, Context& context) {
    auto& signs = model_of<std::vector<Sign>>(b, [](const Value& o) {
        std::vector<Sign> out;
        for (const auto& v : arr(o, "items")) {
            if (!v.is_array() || v.items.size() < 3) continue;
            const auto at = [&](const std::size_t i) { return i < v.items.size() && v.items[i].is_string() ? v.items[i].string : std::string(); };
            out.push_back({at(0), at(1), at(2), at(3)});
        }
        return out;
    });
    if (signs.empty()) return;
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float row = ImGui::GetTextLineHeight() + 8.0f;
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    float x = start.x;
    float y = start.y;
    for (const auto& sign : signs) {
        const float need = 36.0f + ImGui::CalcTextSize(sign.text.c_str()).x;
        if (x > start.x && x + need > start.x + width + 0.5f) {
            x = start.x;
            y += row;
        }
        const float cy = y + row / 2;
        const ImU32 colour = named_colour(sign.colour, diagram::colour("track"));
        const std::string& k = sign.symbol;
        if (k == "section") {
            list->AddLine({x, cy}, {x + 26.0f, cy}, colour, 6.0f);
        } else if (k == "selected") {
            list->AddLine({x, cy}, {x + 26.0f, cy}, diagram::colour("selected"), 12.0f);
            list->AddLine({x, cy}, {x + 26.0f, cy}, colour, 6.0f);
        } else if (k == "joint") {
            joint_tick(list, {x + 13.0f, cy - 8.0f}, {x + 13.0f, cy + 8.0f});
        } else if (k == "gauge") {
            joint_tick(list, {x + 9.0f, cy - 6.0f}, {x + 9.0f, cy + 8.0f});
            gauge_flag(list, {x + 12.0f, cy - 12.0f}, sign.mark, context);
        } else if (k == "ghost") {
            ghost_joint(list, {x + 13.0f, cy}, {x + 13.0f, cy - 8.0f}, {x + 13.0f, cy + 8.0f}, 6.0f, sign.colour.empty() ? diagram::colour("info") : colour);
        } else if (k == "dash") {
            dashes(list, {x, cy}, {x + 28.0f, cy}, sign.colour.empty() ? diagram::colour("preview") : colour, 4.0f, 8.0f, 5.0f);
        } else if (k == "ring") {
            list->AddCircle({x + 13.0f, cy}, 8.0f, sign.colour.empty() ? dim : colour, 20, 1.6f);
        } else if (k == "dot") {
            list->AddCircleFilled({x + 13.0f, cy}, 2.0f, IM_COL32(120, 126, 138, 255), 8);
        } else if (k == "handle") {
            list->AddCircleFilled({x + 13.0f, cy}, 8.0f, sign.colour.empty() ? diagram::colour("preview") : colour, 20);
            list->AddCircle({x + 13.0f, cy}, 8.0f, light, 20, 1.2f);
        } else if (k == "light") {
            list->AddCircleFilled({x + 13.0f, cy}, 3.0f, colour, 10);
            list->AddCircle({x + 13.0f, cy}, 3.0f, IM_COL32(206, 210, 218, 255), 10, 1.0f);
        } else if (k == "lens") {
            list->AddCircle({x + 13.0f, cy}, 7.0f, diagram::colour("selected"), 20, 2.0f);
        }
        list->AddText({std::floor(x + 34.0f), std::floor(y + 4.0f)}, text, sign.text.c_str());
        x += need + 24.0f;
    }
    ImGui::Dummy({width, y + row - start.y});
}

// ---------------------------------------------------------------- a stretch to scale

struct StretchBlock {
    std::string name;
    std::string text;
    std::string signal;
    float length = 0.0f;
    bool selected = false;
    bool signal_selected = false;
};

struct StretchNote {
    std::string text;
    Tone tone = Tone::normal;
    bool dim = false;
    bool chip = false;
};

struct StretchLine {
    std::string name;
    int dir = +1;
    std::string note;
    StretchNote other;
    std::vector<StretchBlock> blocks;
};

struct StretchEndStation {
    std::string name;
    std::string sub;
    std::string border;
};

struct Stretch {
    float length = 0.0f;
    std::vector<StretchEndStation> stations;
    std::vector<StretchLine> tracks;
};

void stretch_line(Block& b, Context& context) {
    auto& m = model_of<Stretch>(b, [](const Value& o) {
        Stretch s;
        s.length = num(o, "length");
        for (const auto& v : arr(o, "stations")) s.stations.push_back({str(v, "name"), str(v, "sub"), str(v, "border")});
        for (const auto& v : arr(o, "tracks")) {
            StretchLine line;
            line.name = str(v, "name");
            line.dir = num(v, "dir", 1.0f) < 0.0f ? -1 : +1;
            line.note = str(v, "note");
            if (const auto* other = v.find("other"); other && other->is_object()) {
                line.other.text = str(*other, "text");
                line.other.tone = tone_from(str(*other, "tone"));
                line.other.dim = flag(*other, "dim");
                line.other.chip = flag(*other, "chip");
            }
            float total = 0.0f;
            for (const auto& k : arr(v, "blocks")) {
                StretchBlock block;
                block.name = str(k, "name");
                block.text = str(k, "text");
                block.signal = str(k, "signal");
                block.length = num(k, "length");
                block.selected = flag(k, "selected");
                block.signal_selected = flag(k, "signal_selected");
                total += block.length;
                line.blocks.push_back(std::move(block));
            }
            s.length = std::max(s.length, total);
            s.tracks.push_back(std::move(line));
        }
        return s;
    });
    if (m.tracks.empty() || m.length <= 0.0f) return;
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float gap = 76.0f; // between two tracks
    const float n = static_cast<float>(m.tracks.size());
    const float h = block_height(b, 156.0f + (n - 1.0f) * gap);
    const Face small = face(context, "small");
    const Face plain = face(context, "");
    const Face bold = face(context, "bold");
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border);
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 chosen = diagram::colour("selected");
    list->AddRectFilled(p, {p.x + width, p.y + h}, diagram::mix(window, IM_COL32(30, 34, 40, 255), 0.5f));
    list->AddRect(p, {p.x + width, p.y + h}, border);
    list->PushClipRect(p, {p.x + width, p.y + h}, true);
    const float side = std::clamp(width * 0.09f, 84.0f, 118.0f); // a station's box at each end
    const float x0 = p.x + side;
    const float x1 = p.x + width - side;
    const auto X = [&](const float metres) { return x0 + metres / m.length * (x1 - x0); };
    const float first = p.y + (h - (n - 1.0f) * gap) / 2;
    const auto row_y = [&](const std::size_t i) { return first + static_cast<float>(i) * gap; };
    const float last = row_y(m.tracks.size() - 1);
    // The stations at the ends.
    for (std::size_t i = 0; i < 2 && i < m.stations.size(); ++i) {
        const auto& station = m.stations[i];
        const bool right = i == 1;
        const ImVec2 a{right ? x1 + 8.0f : p.x + 8.0f, first - 22.0f};
        const ImVec2 c{right ? p.x + width - 8.0f : x0 - 8.0f, last + 22.0f};
        list->AddRectFilled(a, c, diagram::mix(window, IM_COL32(44, 50, 60, 255), 0.6f));
        list->AddRect(a, c, border);
        text_anchored(list, bold, {(a.x + c.x) / 2, first - 36.0f}, "mm", text, station.name);
        text_anchored(list, small, {(a.x + c.x) / 2, (first + last) / 2}, "mm", dim, station.sub);
        text_anchored(list, small, {right ? p.x + width - 12.0f : p.x + 12.0f, last + 30.0f}, right ? "rt" : "lt", dim, station.border);
    }
    for (std::size_t i = 0; i < m.tracks.size(); ++i) {
        const auto& track = m.tracks[i];
        const float y = row_y(i);
        const bool upper = m.tracks.size() > 1 && i < m.tracks.size() / 2; // its signals and notes above it, its sections' names below
        const float out = upper ? -1.0f : +1.0f;
        text_anchored(list, bold, {x0 - 4.0f, y}, "rm", text, track.name);
        float pos = 0.0f;
        for (std::size_t k = 0; k < track.blocks.size(); ++k) {
            const auto& block = track.blocks[k];
            const float m0 = track.dir > 0 ? pos : m.length - pos - block.length;
            const float m1 = m0 + block.length;
            const float xa = X(m0);
            const float xb = X(m1);
            list->AddLine({xa + 2.0f, y}, {xb - 2.0f, y}, block.selected ? chosen : diagram::colour("track"), block.selected ? 6.0f : 4.0f);
            const float edge = track.dir > 0 ? xa : xb; // where its trains enter it
            list->AddLine({edge, y - 8.0f}, {edge, y + 8.0f}, light, 2.0f);
            // Its name and length, on the side of the other track.
            const ImVec2 size = text_size(small, block.text);
            if (size.x <= xb - xa - 6.0f)
                text_anchored(list, small, {(xa + xb) / 2, y - out * 12.0f}, upper ? "mt" : "mb", block.selected ? text : dim, block.text);
            else
                text_anchored(list, small, {(xa + xb) / 2, y - out * 12.0f}, upper ? "mt" : "mb", block.selected ? text : dim, block.name);
            pos += block.length;
            // The signal at its end (none: the neighbour's entry signal stands there).
            if (!block.signal.empty()) {
                const float xs = track.dir > 0 ? xb - 1.0f : xa + 1.0f;
                list->AddLine({xs, y + out * 6.0f}, {xs, y + out * 20.0f}, IM_COL32(150, 156, 166, 255), 1.5f);
                const ImVec2 lamp{xs, y + out * 25.0f};
                list->AddCircleFilled(lamp, 5.0f, diagram::colour("lamp_off"), 14);
                list->AddCircle(lamp, 5.0f, IM_COL32(206, 210, 218, 255), 14, 1.0f);
                if (block.signal_selected) list->AddCircle(lamp, 9.0f, chosen, 20, 1.8f);
                Face name = bold;
                name.size = 13.0f;
                text_anchored(list, name, {track.dir > 0 ? xs + 11.0f : xs - 9.0f, lamp.y}, track.dir > 0 ? "lm" : "rm", text, block.signal);
            }
        }
        const float end = track.dir > 0 ? X(m.length) : X(0.0f);
        list->AddLine({end, y - 8.0f}, {end, y + 8.0f}, light, 2.0f);
        // The directions' notes past the signals: the track's own way at the left, the other way at the right.
        const float note_y = y + out * 52.0f;
        float left_end = x0 + 4.0f;
        if (!track.note.empty()) {
            text_anchored(list, plain, {x0 + 4.0f, note_y}, "lm", text, track.note);
            left_end += text_size(plain, track.note).x + 16.0f;
        }
        if (!track.other.text.empty()) {
            if (track.other.chip) {
                const Chip mark{track.other.text, track.other.tone == Tone::normal ? Tone::neutral : track.other.tone, {}};
                const float w = chip_width(mark);
                // Under the note where the two do not fit side by side.
                const bool beside = left_end + w <= x1;
                ImGui::SetCursorScreenPos({beside ? x1 - w : x0 + 4.0f, note_y - ImGui::GetFrameHeight() / 2 + (beside ? 0.0f : out * 22.0f)});
                chip(mark);
            } else {
                const ImU32 colour = track.other.dim ? dim : track.other.tone == Tone::normal ? text : tone_colour(track.other.tone);
                const float w = text_size(plain, track.other.text).x;
                const bool beside = left_end + w <= x1;
                text_anchored(list, plain, {beside ? x1 : x0 + 4.0f, note_y + (beside ? 0.0f : out * 20.0f)}, beside ? "rm" : "lm", colour, track.other.text);
            }
        }
    }
    list->PopClipRect();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({width, h});
}

} // namespace

void register_author_blocks() {
    register_block("editor_bar", editor_bar);
    register_block("lens_view", lens_view);
    register_block("aspect_matrix", aspect_matrix);
    register_block("author_diagram", author_diagram);
    register_block("author_legend", author_legend);
    register_block("stretch_line", stretch_line);
}

} // namespace openrts::dispatch
