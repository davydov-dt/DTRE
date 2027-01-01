// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Blocks of the route queue, the switches, the big station and the views
// (sheets 13-19, 46, 47, 49): the kinds this group's scenes need beyond the
// common ones (include/openrts/dispatch/blocks.hpp), registered by name for
// {kind: "…"} in a scene.
//
//   {kind: "fold_row", open: true, row: [items]}
//        a row behind the triangle of a card that opens (sheet 14)
//   {kind: "schedule", from: "12:41", to: "13:01", now: "12:42:30", now_text: "сейчас 12:42:30",
//    label_width: 300, lane_height: 30,
//    lanes: [{n: "2", route: "ЧII → Сосновка", train: {number, kind, dir}, set: "12:46", set_text: "задать 12:46",
//             event: "12:48", arrival: false, forecast: "12:56", text: "отпр. 12:48 по плану"}],
//    legend: ["когда автоматика задаст маршрут…", "отправление / прибытие…", "сейчас (время игры)"]}
//        when the automation sets its routes in the next minutes: a lane a
//        route, the diamond where it is set, the bar up to the event (a
//        triangle up: a departure, down: an arrival, in the colour of the
//        train's kind), dashes on to the forecast (sheet 15)
//   {kind: "symbols", items: [["line", "track", "путь"], ["blocksig", "4", "проходной"], ["tablo_on", "РЦ", "…"]]}
//        a legend's row of the signs the common legend has not: line (a
//        colour's name), dots, blocksig (its number), tablo / tablo_on (its
//        letters), walkway, halo (sheet 49)
//   {kind: "stretch_view", id: "stretch", height: -124, view: [{diagram: {…}}],
//    tablo: [{at: [x, y], text: "РЦ", lit: true}], walkways: [{x: 30, top: -5, bottom: 5, text: "переход"}], joints: true}
//        a stretch's tab: the diagram itself, and over it the joints of its
//        block sections, the boards «РЦ» / «КОД» under each track, the way
//        across the tracks (sheet 49)
//   {kind: "big_buttons", button_height: 60, buttons: [{label: "Поездной маршрут", sub: "F1", chosen: true, responsible: false}]}
//        the command buttons at the interface's scale of 150 % (sheet 47)
//   {kind: "scheme", id: "whole", station: "", mode: "whole" | "park" | "strip", view: [c0, r0, c1, r1],
//    frame: [c0, r0, c1, r1], found: "НМ9", keep: ["7П", …],
//    state: {routes: [names], shunt: [names], queued: [names], occupied: [sections],
//            trains: [{number, kind, dir, section, side: "above"}], signals: {"ЧМ12": "W"}, route_signals: [names]},
//    boxes: [{from: [c, r], to: [c, r], tone: "warn", blocks: […]}]}
//        a big station from its layout, the columns and the rows scaled apart
//        to fill the window: thin lines, a signal as one lamp, the labels by
//        the zoom (each where it touches no line, lamp or other label; the
//        rest hidden and counted: {hidden}, {signals}, {letters}, {tracks},
//        {tracks_all}, {trains} in the texts of its boxes). "park": a part of
//        it close up with the switches' numbers and the sections' names, the
//        sections not in `keep` dimmed; "strip": the overview with the frame
//        of what the view shows (sheet 46)

#include "blocks_internal.hpp"
#include "sheets.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using core::json5::Value;
using namespace detail;

namespace {

std::string text_of(const Value& o, const char* key) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    if (!v) return {};
    if (v->is_string()) return v->string;
    if (v->is_number()) {
        const auto whole = static_cast<long long>(v->number);
        return static_cast<double>(whole) == v->number ? std::to_string(whole) : std::to_string(v->number);
    }
    return {};
}
float real_of(const Value& o, const char* key, const float fallback = 0.0f) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_number() ? static_cast<float>(v->number) : fallback;
}
bool flag_of(const Value& o, const char* key, const bool fallback = false) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_boolean() ? v->boolean : fallback;
}
const std::vector<Value>& list_of(const Value& o, const char* key) {
    static const std::vector<Value> none;
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_array() ? v->items : none;
}

// A kind's model: made of the block's data the first time it is drawn, kept in the block.
template <class Model, class Read>
Model& model_of(Block& b, Read read) {
    if (!b.model) {
        auto model = std::make_shared<Model>();
        if (b.data) read(*b.data, *model);
        b.model = model;
    }
    return *static_cast<Model*>(b.model.get());
}

ImU32 window_colour() { return ImGui::GetColorU32(ImGuiCol_WindowBg); }
ImU32 dim_colour() { return ImGui::GetColorU32(ImGuiCol_TextDisabled); }
ImU32 plain_colour() { return ImGui::GetColorU32(ImGuiCol_Text); }

void text_middle(ImDrawList* list, const Face& f, const ImVec2 left_middle, const ImU32 colour, const std::string& s) {
    text_at(list, f, {left_middle.x, left_middle.y - text_size(f, s).y / 2}, colour, s);
}
void text_centre(ImDrawList* list, const Face& f, const ImVec2 centre, const ImU32 colour, const std::string& s) {
    const ImVec2 size = text_size(f, s);
    text_at(list, f, {centre.x - size.x / 2, centre.y - size.y / 2}, colour, s);
}
void text_right(ImDrawList* list, const Face& f, const ImVec2 right_middle, const ImU32 colour, const std::string& s) {
    const ImVec2 size = text_size(f, s);
    text_at(list, f, {right_middle.x - size.x, right_middle.y - size.y / 2}, colour, s);
}

// "12:46" or "12:42:30" in minutes of the day.
float minutes_of(const std::string& s) {
    int part[3] = {0, 0, 0};
    int n = 0;
    for (const char c : s) {
        if (c == ':') {
            if (++n > 2) break;
        } else if (c >= '0' && c <= '9') {
            part[n] = part[n] * 10 + (c - '0');
        }
    }
    return static_cast<float>(part[0] * 60 + part[1]) + static_cast<float>(part[2]) / 60.0f;
}
std::string clock_of(const int minutes) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d:%02d", (minutes / 60) % 24, minutes % 60);
    return buf;
}

// ---------------------------------------------------------------- fold_row

struct FoldRow {
    bool open = false;
    std::vector<Item> items;
};

void draw_fold_row(Block& b, Context& context) {
    auto& m = model_of<FoldRow>(b, [](const Value& v, FoldRow& out) {
        out.open = flag_of(v, "open");
        out.items = items_from(v.find("row"));
    });
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 c{p.x + 7.0f, p.y + h / 2};
    auto* list = ImGui::GetWindowDrawList();
    if (m.open) list->AddTriangleFilled({c.x - 5.0f, c.y - 3.0f}, {c.x + 5.0f, c.y - 3.0f}, {c.x, c.y + 4.0f}, plain_colour());
    else list->AddTriangleFilled({c.x - 3.0f, c.y - 5.0f}, {c.x + 4.0f, c.y}, {c.x - 3.0f, c.y + 5.0f}, plain_colour());
    ImGui::Dummy({14.0f, h});
    ImGui::SameLine(0.0f, 4.0f);
    draw_items(m.items, context);
}

// ---------------------------------------------------------------- schedule

struct Lane {
    std::string n, route, set_text, text, kind;
    diagram::TrainTag train;
    float set = 0.0f, event = 0.0f, forecast = -1.0f;
    bool arrival = false;
};
struct Schedule {
    float from = 0.0f, to = 1.0f, now = -1.0f;
    float label_width = 300.0f, lane_height = 30.0f;
    std::string now_text;
    std::vector<Lane> lanes;
    std::vector<std::string> legend;
};

void read_schedule(const Value& v, Schedule& out) {
    out.from = minutes_of(text_of(v, "from"));
    out.to = std::max(out.from + 1.0f, minutes_of(text_of(v, "to")));
    if (const auto now = text_of(v, "now"); !now.empty()) out.now = minutes_of(now);
    out.now_text = text_of(v, "now_text");
    out.label_width = real_of(v, "label_width", 300.0f);
    out.lane_height = real_of(v, "lane_height", 30.0f);
    for (const auto& l : list_of(v, "lanes")) {
        Lane lane;
        lane.n = text_of(l, "n");
        lane.route = text_of(l, "route");
        lane.set_text = text_of(l, "set_text");
        lane.text = text_of(l, "text");
        lane.set = minutes_of(text_of(l, "set"));
        lane.event = minutes_of(text_of(l, "event"));
        if (const auto f = text_of(l, "forecast"); !f.empty()) lane.forecast = minutes_of(f);
        lane.arrival = flag_of(l, "arrival");
        lane.train = item_from(l).train;
        if (const auto* t = l.find("train")) lane.kind = text_of(*t, "kind");
        out.lanes.push_back(std::move(lane));
    }
    for (const auto& s : list_of(v, "legend"))
        if (s.is_string()) out.legend.push_back(s.string);
}

void draw_schedule(Block& b, Context& context) {
    auto& m = model_of<Schedule>(b, read_schedule);
    auto* list = ImGui::GetWindowDrawList();
    const Face ui = face(context, "");
    const Face bold = face(context, "bold");
    const Face small = face(context, "small");
    const ImU32 window = window_colour();
    const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border);
    const ImU32 info = diagram::colour("info");
    const ImU32 now_colour = IM_COL32(255, 98, 66, 255);

    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float lanes_h = static_cast<float>(m.lanes.size()) * m.lane_height;
    const float legend_h = m.legend.empty() ? 0.0f : 26.0f;
    const float height = 18.0f + 6.0f + lanes_h + legend_h;
    const float ax0 = p.x + m.label_width, ax1 = p.x + width - 28.0f;
    const float axis_y = p.y + 18.0f;
    const float y1 = axis_y + 6.0f + lanes_h;
    const auto X = [&](const float t) { return ax0 + (t - m.from) / (m.to - m.from) * (ax1 - ax0); };
    const float xn = m.now >= 0.0f ? X(m.now) : -FLT_MAX;

    // The minutes: a line each, the even ones named (not under the «now» words).
    for (int minute = static_cast<int>(std::ceil(m.from)); static_cast<float>(minute) <= m.to; ++minute) {
        const float x = std::floor(X(static_cast<float>(minute)));
        list->AddLine({x, axis_y}, {x, y1}, diagram::mix(border, window, minute % 2 ? 0.3f : 0.0f));
        if (minute % 2 == 0 && std::abs(x - xn) > 150.0f) text_centre(list, small, {x, p.y + 7.0f}, dim_colour(), clock_of(minute));
    }
    list->AddLine({ax0, axis_y}, {ax1, axis_y}, border);

    for (std::size_t i = 0; i < m.lanes.size(); ++i) {
        const Lane& lane = m.lanes[i];
        const float ly = axis_y + 6.0f + static_cast<float>(i) * m.lane_height;
        const float cy = std::floor(ly + m.lane_height / 2);
        if (i % 2) list->AddRectFilled({p.x, ly}, {ax1, ly + m.lane_height}, ImGui::GetColorU32(ImGuiCol_TableRowBgAlt));
        text_middle(list, bold, {p.x + 4.0f, cy}, dim_colour(), lane.n);
        text_middle(list, bold, {p.x + 24.0f, cy}, plain_colour(), lane.route);
        const ImVec2 badge = diagram::train_badge_size(lane.train, 14.0f);
        diagram::draw_train_badge(list, {p.x + 24.0f + 160.0f, cy - badge.y / 2}, lane.train, nullptr, 14.0f, IM_COL32(12, 13, 16, 255), false,
                                  true);
        const float xs = std::floor(X(lane.set)), xe = std::floor(X(lane.event));
        list->AddRectFilled({xs, cy - 4.0f}, {xe, cy + 4.0f}, diagram::mix(info, window, 0.55f));
        list->AddQuadFilled({xs, cy - 8.0f}, {xs + 8.0f, cy}, {xs, cy + 8.0f}, {xs - 8.0f, cy}, info);
        text_right(list, ui, {xs - 12.0f, cy}, info, lane.set_text);
        const ImU32 kind = diagram::colour(lane.kind.empty() ? "other" : lane.kind);
        if (lane.arrival) list->AddTriangleFilled({xe - 7.0f, cy - 8.0f}, {xe + 7.0f, cy - 8.0f}, {xe, cy + 6.0f}, kind);
        else list->AddTriangleFilled({xe - 7.0f, cy + 7.0f}, {xe, cy - 7.0f}, {xe + 7.0f, cy + 7.0f}, kind);
        float tx = xe + 12.0f;
        if (lane.forecast >= 0.0f) {
            const float xf = std::floor(X(lane.forecast));
            dashes(list, {xe, cy}, {xf, cy}, kind, 2.0f, 4.0f, 3.0f);
            list->AddLine({xf, cy - 8.0f}, {xf, cy + 8.0f}, kind, 2.0f);
            tx = xf + 10.0f;
        }
        text_middle(list, ui, {tx, cy}, plain_colour(), lane.text);
    }

    if (m.now >= 0.0f) {
        list->AddLine({xn, axis_y - 2.0f}, {xn, y1}, now_colour, 2.0f);
        text_middle(list, bold, {xn + 5.0f, p.y + 7.0f}, now_colour, m.now_text);
    }

    // What the marks mean, in a line under the lanes.
    if (!m.legend.empty()) {
        const float cy = std::floor(y1 + 6.0f + 10.0f);
        float x = p.x + 8.0f;
        list->AddRectFilled({x + 7.0f, cy - 3.0f}, {x + 40.0f, cy + 3.0f}, diagram::mix(info, window, 0.55f));
        list->AddQuadFilled({x, cy - 7.0f}, {x + 7.0f, cy}, {x, cy + 7.0f}, {x - 7.0f, cy}, info);
        text_middle(list, ui, {x + 48.0f, cy}, plain_colour(), m.legend[0]);
        x += 48.0f + text_size(ui, m.legend[0]).x + 36.0f;
        if (m.legend.size() > 1) {
            const ImU32 kind = diagram::colour("freight");
            list->AddTriangleFilled({x - 7.0f, cy + 7.0f}, {x, cy - 7.0f}, {x + 7.0f, cy + 7.0f}, kind);
            list->AddTriangleFilled({x + 14.0f, cy - 7.0f}, {x + 28.0f, cy - 7.0f}, {x + 21.0f, cy + 6.0f}, kind);
            text_middle(list, ui, {x + 38.0f, cy}, plain_colour(), m.legend[1]);
            x += 38.0f + text_size(ui, m.legend[1]).x + 36.0f;
        }
        if (m.legend.size() > 2) {
            list->AddLine({x, cy - 9.0f}, {x, cy + 9.0f}, now_colour, 2.0f);
            text_middle(list, ui, {x + 10.0f, cy}, plain_colour(), m.legend[2]);
        }
    }
    ImGui::Dummy({width, height});
}

// ---------------------------------------------------------------- symbols

// A legend of this group's own signs, in a row.
struct Symbol {
    std::string symbol, arg, text;
};
struct Symbols {
    std::vector<Symbol> items;
};

const ImU32 light = IM_COL32(214, 218, 226, 255);

float symbol_width(const Symbol& s) {
    if (s.symbol == "tablo" || s.symbol == "tablo_on") return 42.0f;
    if (s.symbol == "blocksig") return 60.0f;
    return 34.0f;
}

// «РЦ», «КОД»: a board under a stretch's track, grey while all is well, red when lit.
void tablo_at(ImDrawList* list, const Face& f, const ImRect& box, const std::string& text, const bool lit) {
    if (lit) {
        list->AddRectFilled(box.Min, box.Max, diagram::colour("occupied"), 2.0f);
        list->AddRect(box.Min, box.Max, diagram::mix(diagram::colour("occupied"), IM_COL32_WHITE, 0.45f), 2.0f, 0, 1.5f);
    } else {
        list->AddRectFilled(box.Min, box.Max, IM_COL32(20, 22, 26, 255), 2.0f);
        list->AddRect(box.Min, box.Max, diagram::colour("neutral"), 2.0f, 0, 1.5f);
    }
    text_centre(list, f, box.GetCenter(), lit ? IM_COL32_WHITE : diagram::colour("neutral"), text);
}

// A way across the tracks at `x`: two lines from `top` to `bottom`.
void walkway_at(ImDrawList* list, const float x, const float top, const float bottom) {
    list->AddLine({x - 3.0f, top}, {x - 3.0f, bottom}, light, 2.0f);
    list->AddLine({x + 3.0f, top}, {x + 3.0f, bottom}, light, 2.0f);
}
// Its ends past the outer tracks: «)(».
void walkway_end(ImDrawList* list, const float x, const float y) {
    const ImVec2 left[] = {{x - 8.0f, y - 9.0f}, {x - 4.0f, y - 4.0f}, {x - 4.0f, y + 4.0f}, {x - 8.0f, y + 9.0f}};
    const ImVec2 right[] = {{x + 8.0f, y - 9.0f}, {x + 4.0f, y - 4.0f}, {x + 4.0f, y + 4.0f}, {x + 8.0f, y + 9.0f}};
    list->AddPolyline(left, 4, light, ImDrawFlags_None, 2.0f);
    list->AddPolyline(right, 4, light, ImDrawFlags_None, 2.0f);
}

void symbol_at(ImDrawList* list, const Symbol& s, const ImRect& r, Context& context) {
    const float cy = std::floor(r.GetCenter().y);
    const std::string& k = s.symbol;
    if (k == "line") {
        list->AddLine({r.Min.x, cy}, {r.Max.x, cy}, diagram::colour(s.arg), 4.0f);
    } else if (k == "dots") {
        dashes(list, {r.Min.x, cy}, {r.Max.x, cy}, diagram::colour(s.arg), 2.0f, 3.0f, 3.0f);
    } else if (k == "blocksig") { // a block signal on its mast with its number, the joint's dot under it
        const float y = cy + 5.0f;
        list->AddLine({r.Min.x, y}, {r.Max.x, y}, diagram::colour("track"), 3.0f);
        const float x = r.Min.x + 20.0f;
        list->AddCircleFilled({x, y}, 3.5f, light, 12);
        list->AddLine({x, y}, {x, y - 10.0f}, diagram::colour("mast"), 1.5f);
        list->AddLine({x, y - 10.0f}, {x + 5.0f, y - 10.0f}, diagram::colour("mast"), 1.5f);
        const char* lamps[] = {"lamp_off", "lamp_green", "lamp_off"};
        for (int i = 0; i < 3; ++i) list->AddCircleFilled({x + 10.0f + static_cast<float>(i) * 10.0f, y - 10.0f}, 4.0f, diagram::colour(lamps[i]), 12);
        const Face f = face(context, "small");
        text_right(list, f, {x - 4.0f, y - 10.0f}, plain_colour(), s.arg);
    } else if (k == "tablo" || k == "tablo_on") {
        tablo_at(list, face(context, "bold"), {{r.Min.x, cy - 10.0f}, {r.Max.x, cy + 10.0f}}, s.arg, k == "tablo_on");
    } else if (k == "walkway") {
        const float x = r.GetCenter().x;
        list->AddLine({r.Min.x + 2.0f, cy - 3.0f}, {r.Max.x - 2.0f, cy - 3.0f}, light, 2.0f);
        list->AddLine({r.Min.x + 2.0f, cy + 3.0f}, {r.Max.x - 2.0f, cy + 3.0f}, light, 2.0f);
        list->AddLine({r.Min.x + 2.0f, cy - 3.0f}, {r.Min.x - 2.0f, cy - 8.0f}, light, 2.0f);
        list->AddLine({r.Max.x - 2.0f, cy - 3.0f}, {r.Max.x + 2.0f, cy - 8.0f}, light, 2.0f);
        (void)x;
    } else if (k == "halo") { // what the search found
        const ImVec2 c = r.GetCenter();
        const ImU32 col = diagram::colour("selected");
        list->AddCircle(c, 5.0f, col, 16, 2.0f);
        for (int a = 0; a < 12; a += 2) {
            list->PathArcTo(c, 9.0f, static_cast<float>(a) / 12.0f * 6.2831853f, static_cast<float>(a + 1) / 12.0f * 6.2831853f, 6);
            list->PathStroke(col, ImDrawFlags_None, 1.6f);
        }
    }
}

void draw_symbols(Block& b, Context& context) {
    auto& m = model_of<Symbols>(b, [](const Value& v, Symbols& out) {
        for (const auto& i : list_of(v, "items")) {
            if (!i.is_array() || i.items.size() < 3) continue;
            out.items.push_back({i.items[0].string, i.items[1].string, i.items[2].string});
        }
    });
    if (m.items.empty()) return;
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float row_h = ImGui::GetTextLineHeight() + 6.0f;
    float total = 0.0f;
    std::vector<float> need(m.items.size());
    for (std::size_t i = 0; i < m.items.size(); ++i) {
        need[i] = symbol_width(m.items[i]) + 10.0f + ImGui::CalcTextSize(m.items[i].text.c_str()).x;
        total += need[i];
    }
    const float gap = std::max(12.0f, (width - total) / static_cast<float>(m.items.size()));
    float x = start.x, y = start.y;
    for (std::size_t i = 0; i < m.items.size(); ++i) {
        if (x > start.x && x + need[i] > start.x + width + 0.5f) {
            x = start.x;
            y += row_h;
        }
        const float sym = symbol_width(m.items[i]);
        symbol_at(list, m.items[i], {{x, y}, {x + sym, y + row_h}}, context);
        list->AddText({x + sym + 10.0f, y + 3.0f}, plain_colour(), m.items[i].text.c_str());
        x += need[i] + gap;
    }
    ImGui::Dummy({width, y + row_h - start.y});
}

// ---------------------------------------------------------------- stretch_view

struct Tablo {
    diagram::Point at;
    std::string text;
    bool lit = false;
};
struct Walkway {
    double x = 0.0, top = 0.0, bottom = 0.0; // grid units: the outer tracks' rows
    std::string text;
};
struct StretchView {
    std::vector<Block> view; // the diagram
    std::vector<Tablo> tablo;
    std::vector<Walkway> walkways;
    bool joints = true;
};

diagram::Point point_of(const Value* v) {
    if (!v || !v->is_array() || v->items.size() < 2) return {};
    return {v->items[0].number, v->items[1].number};
}

void draw_stretch_view(Block& b, Context& context) {
    auto& m = model_of<StretchView>(b, [](const Value& v, StretchView& out) {
        out.view = blocks_from(v.find("view"));
        out.joints = flag_of(v, "joints", true);
        for (const auto& t : list_of(v, "tablo")) out.tablo.push_back({point_of(t.find("at")), text_of(t, "text"), flag_of(t, "lit")});
        for (const auto& w : list_of(v, "walkways"))
            out.walkways.push_back({static_cast<double>(real_of(w, "x")), static_cast<double>(real_of(w, "top")),
                                    static_cast<double>(real_of(w, "bottom")), text_of(w, "text")});
    });
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 size{avail.x, b.height > 0.0f ? b.height : std::max(60.0f, avail.y + b.height)};
    if (m.view.empty() || !m.view.front().diagram) {
        ImGui::Dummy(size);
        return;
    }
    DiagramView& view = *m.view.front().diagram;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const diagram::Geometry g = draw_diagram(view, context, size, "##stretch");
    const diagram::Layout* layout = view.layout;
    if (!layout && context.layout) layout = context.layout(view.station);
    if (!layout) return;
    if (!b.id.empty()) {
        context.diagrams[b.id] = g;
        context.layouts[b.id] = layout;
    }
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(p, {p.x + size.x, p.y + size.y}, true);
    // A dot on the track at each joint, as the stretch's console draws them.
    if (m.joints)
        for (const auto& j : layout->joints) list->AddCircleFilled(g.to_screen(j), std::max(3.5f, g.line * 0.6f), light, 16);
    const Face bold = face(context, "bold");
    for (const auto& t : m.tablo) {
        const ImVec2 c = g.to_screen(t.at);
        tablo_at(list, bold, {{std::floor(c.x - 23.0f), std::floor(c.y - 12.0f)}, {std::floor(c.x + 23.0f), std::floor(c.y + 12.0f)}}, t.text, t.lit);
    }
    for (const auto& w : m.walkways) {
        const ImVec2 a = g.to_screen({w.x, w.top});
        const ImVec2 c = g.to_screen({w.x, w.bottom});
        const float x = std::floor(a.x);
        const float clear = g.line / 2 + 6.0f;
        walkway_at(list, x, a.y + clear, c.y - clear);
        walkway_end(list, x, a.y - clear - 14.0f);
        walkway_end(list, x, c.y + clear + 14.0f);
        if (!w.text.empty()) text_centre(list, bold, {x, c.y + clear + 14.0f + 9.0f + 6.0f + bold.size / 2}, plain_colour(), w.text);
    }
    list->PopClipRect();
}

// ---------------------------------------------------------------- big_buttons

// The command bar at a bigger interface scale: a label and its second line.
struct BigButton {
    std::string label, sub;
    bool chosen = false, responsible = false;
};
struct BigButtons {
    std::vector<BigButton> buttons;
    float height = 60.0f;
};

void draw_big_buttons(Block& b, Context& context) {
    auto& m = model_of<BigButtons>(b, [](const Value& v, BigButtons& out) {
        out.height = real_of(v, "button_height", 60.0f);
        for (const auto& i : list_of(v, "buttons"))
            out.buttons.push_back({text_of(i, "label"), text_of(i, "sub"), flag_of(i, "chosen"), flag_of(i, "responsible")});
    });
    auto* list = ImGui::GetWindowDrawList();
    const Face big = face(context, "heading");
    const Face sub{ImGui::GetFont(), 19.0f};
    const ImU32 window = window_colour();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float right = start.x + ImGui::GetContentRegionAvail().x;
    float x = start.x, y = start.y;
    for (const auto& button : m.buttons) {
        const float w = std::ceil(std::max(text_size(big, button.label).x, text_size(sub, button.sub).x) + 2.0f * 12.0f + 12.0f);
        if (x > start.x && x + w > right) {
            x = start.x;
            y += m.height + 9.0f;
        }
        const ImRect r{{x, y}, {x + w, y + m.height}};
        ImU32 fill = ImGui::GetColorU32(button.chosen ? ImGuiCol_ButtonActive : ImGuiCol_Button);
        if (button.responsible) fill = diagram::mix(diagram::colour("error"), window, button.chosen ? 0.2f : 0.68f);
        list->AddRectFilled(r.Min, r.Max, fill, 4.0f);
        if (button.chosen) list->AddRect(r.Min, r.Max, diagram::mix(plain_colour(), fill, 0.25f), 4.0f, 0, 1.5f);
        const float lines = big.size + sub.size + 2.0f;
        const float top = y + (m.height - lines) / 2;
        text_at(list, big, {x + (w - text_size(big, button.label).x) / 2, top}, plain_colour(), button.label);
        text_at(list, sub, {x + (w - text_size(sub, button.sub).x) / 2, top + big.size + 2.0f}, diagram::mix(plain_colour(), fill, 0.3f), button.sub);
        x += w + 9.0f;
    }
    ImGui::Dummy({right - start.x, y + m.height - start.y});
}

// ---------------------------------------------------------------- scheme

// A big station whole in one window: thin lines, a signal as one lamp, and
// the labels by the zoom. Each label is put where it touches no line, lamp or
// other label; the ones that find no place are hidden and counted.

struct SchemeTrain {
    diagram::TrainTag tag;
    bool above = false;
};
struct SchemeBox {
    diagram::Point from, to; // grid: its top left and bottom right corners
    Tone tone = Tone::normal;
    std::vector<Block> blocks;
    std::vector<std::string> texts; // the blocks' texts as written, with {hidden}, {signals}, …
};
struct SchemeLabel {
    ImRect box; // from the scheme's corner
    std::string text;
    int kind = 0; // 0 a track's number on its line, 1 beside it, 2 a signal's name, 3 a switch's number, 4 a section's name
    bool found = false;
};
struct SchemeBadge {
    ImRect box;
    std::size_t train = 0;
};
struct Scheme {
    std::string station, mode = "whole", found;
    float view[4] = {0.0f, 0.0f, 1.0f, 1.0f}; // c0, r0, c1, r1
    bool has_view = false;
    float frame[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool has_frame = false;
    std::vector<std::string> routes, shunt, queued;
    std::vector<std::string> occupied, keep, priority;
    bool has_keep = false;
    std::vector<SchemeTrain> trains;
    std::vector<std::pair<std::string, std::string>> aspects;
    std::vector<SchemeBox> boxes;
    // Found from the layout once.
    const diagram::Layout* layout = nullptr;
    std::vector<unsigned char> state;        // a track piece: 0 free, 1 a train route, 2 a shunting one, 3 occupied
    std::vector<unsigned char> inner;        // it is of the park shown (all are when no park is named)
    std::vector<unsigned char> trim;         // bit 0: cut at its a end, bit 1: at its b end (a switch not set that way)
    std::vector<unsigned char> signal_inner; // a signal of the park shown
    // Found for the size it was last drawn at.
    ImVec2 size{-1.0f, -1.0f};
    std::vector<SchemeLabel> labels;
    std::vector<SchemeBadge> badges;
    int signals = 0, letters = 0, hidden = 0, tracks = 0, hidden_tracks = 0;
};

bool has(const std::vector<std::string>& list, const std::string_view s) { return std::find(list.begin(), list.end(), s) != list.end(); }

std::vector<std::string> strings_of(const Value& o, const char* key) {
    std::vector<std::string> out;
    for (const auto& v : list_of(o, key))
        if (v.is_string()) out.push_back(v.string);
    return out;
}

void read_scheme(const Value& v, Scheme& out) {
    out.station = text_of(v, "station");
    if (const auto mode = text_of(v, "mode"); !mode.empty()) out.mode = mode;
    out.found = text_of(v, "found");
    if (const auto& view = list_of(v, "view"); view.size() >= 4) {
        for (std::size_t i = 0; i < 4; ++i) out.view[i] = static_cast<float>(view[i].number);
        out.has_view = true;
    }
    if (const auto& frame = list_of(v, "frame"); frame.size() >= 4) {
        for (std::size_t i = 0; i < 4; ++i) out.frame[i] = static_cast<float>(frame[i].number);
        out.has_frame = true;
    }
    out.keep = strings_of(v, "keep");
    out.has_keep = v.find("keep") != nullptr;
    if (const auto* st = v.find("state"); st && st->is_object()) {
        out.routes = strings_of(*st, "routes");
        out.shunt = strings_of(*st, "shunt");
        out.queued = strings_of(*st, "queued");
        out.occupied = strings_of(*st, "occupied");
        out.priority = strings_of(*st, "route_signals");
        for (const auto& t : list_of(*st, "trains")) {
            SchemeTrain train;
            train.tag.number = text_of(t, "number");
            train.tag.section = text_of(t, "section");
            train.tag.dir = static_cast<int>(real_of(t, "dir"));
            train.tag.kind = diagram::train_kind_from(text_of(t, "kind")).value_or(diagram::TrainKind::other);
            train.above = text_of(t, "side") == "above";
            if (flag_of(t, "occupy", true) && !has(out.occupied, train.tag.section)) out.occupied.push_back(train.tag.section);
            out.trains.push_back(std::move(train));
        }
        if (const auto* s = st->find("signals"); s && s->is_object())
            for (const auto& [name, aspect] : s->members)
                if (aspect.is_string()) out.aspects.emplace_back(name, aspect.string);
    }
    for (const auto& bx : list_of(v, "boxes")) {
        SchemeBox box;
        box.from = point_of(bx.find("from"));
        box.to = point_of(bx.find("to"));
        if (const auto* t = bx.find("tone"); t && t->is_string()) box.tone = tone_from(t->string);
        box.blocks = blocks_from(bx.find("blocks"));
        for (const auto& block : box.blocks) box.texts.push_back(block.text);
        out.boxes.push_back(std::move(box));
    }
}

bool same(const diagram::Point a, const diagram::Point b) { return std::abs(a.x - b.x) < 1e-6 && std::abs(a.y - b.y) < 1e-6; }

bool on_segment(const diagram::Point p, const diagram::Point a, const diagram::Point b) {
    const double cross = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
    if (std::abs(cross) > 1e-6) return false;
    const double dot = (p.x - a.x) * (b.x - a.x) + (p.y - a.y) * (b.y - a.y);
    const double len2 = (b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y);
    return dot >= -1e-6 && dot <= len2 + 1e-6;
}

bool on_path(const diagram::TrackPiece& t, const std::vector<diagram::Point>& path) {
    for (std::size_t i = 0; i + 1 < path.size(); ++i)
        if (on_segment(t.a, path[i], path[i + 1]) && on_segment(t.b, path[i], path[i + 1])) return true;
    return false;
}

// What does not depend on the window: the pieces' states, the park's pieces, the switches' cuts.
void prepare_scheme(Scheme& m, const diagram::Layout& layout) {
    const std::size_t n = layout.tracks.size();
    m.state.assign(n, 0);
    m.inner.assign(n, 1);
    m.trim.assign(n, 0);
    std::vector<std::pair<std::string, diagram::Branch>> set;
    const auto mark = [&](const std::vector<std::string>& names, const unsigned char kind) {
        for (const auto& name : names) {
            const auto* route = layout.find_route(name);
            if (!route) continue;
            for (std::size_t i = 0; i < n; ++i)
                if (!m.state[i] && on_path(layout.tracks[i], route->path)) m.state[i] = kind;
            for (const auto& s : route->switches) set.push_back(s);
        }
    };
    mark(m.routes, 1);
    mark(m.shunt, 2);
    for (std::size_t i = 0; i < n; ++i) {
        if (has(m.occupied, layout.tracks[i].section)) m.state[i] = 3;
        if (m.has_keep) m.inner[i] = has(m.keep, layout.tracks[i].section) ? 1 : 0;
    }
    for (const auto& sw : layout.switches) {
        bool minus = false;
        for (const auto& [number, branch] : set)
            if (number == sw.number) minus = branch == diagram::Branch::minus;
        const diagram::Point away = minus ? sw.plus : sw.minus; // the branch the switch does not lead to
        for (std::size_t i = 0; i < n; ++i) {
            const auto& t = layout.tracks[i];
            if (same(t.a, sw.at) && same(t.b, away)) m.trim[i] |= 1;
            if (same(t.b, sw.at) && same(t.a, away)) m.trim[i] |= 2;
        }
    }
    m.signal_inner.assign(layout.signals.size(), 1);
    if (m.has_keep)
        for (std::size_t k = 0; k < layout.signals.size(); ++k) {
            bool any = false;
            for (std::size_t i = 0; i < n && !any; ++i)
                any = m.inner[i] && (same(layout.tracks[i].a, layout.signals[k].at) || same(layout.tracks[i].b, layout.signals[k].at));
            m.signal_inner[k] = any ? 1 : 0;
        }
}

struct Grid {
    ImVec2 origin; // the screen's px of (c0, r1)
    float c0 = 0.0f, r0 = 0.0f, c1 = 1.0f, r1 = 1.0f, cx = 1.0f, cy = 1.0f;
    [[nodiscard]] ImVec2 at(const double col, const double row) const {
        return {origin.x + (static_cast<float>(col) - c0) * cx, origin.y + (r1 - static_cast<float>(row)) * cy};
    }
    [[nodiscard]] ImVec2 at(const diagram::Point p) const { return at(p.x, p.y); }
    [[nodiscard]] bool sees(const double col, const double row, const double margin) const {
        return col >= c0 - margin && col <= c1 + margin && row >= r0 - margin && row <= r1 + margin;
    }
};

bool segment_hits(const ImVec2 a, const ImVec2 b, const ImRect& r) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    float t0 = 0.0f, t1 = 1.0f;
    const float ps[4] = {-dx, dx, -dy, dy};
    const float qs[4] = {a.x - r.Min.x, r.Max.x - a.x, a.y - r.Min.y, r.Max.y - a.y};
    for (int i = 0; i < 4; ++i) {
        if (ps[i] == 0.0f) {
            if (qs[i] < 0.0f) return false;
            continue;
        }
        const float t = qs[i] / ps[i];
        if (ps[i] < 0.0f) t0 = std::max(t0, t);
        else t1 = std::min(t1, t);
        if (t0 > t1) return false;
    }
    return true;
}

bool rects_hit(const ImRect& a, const ImRect& b, const float m) {
    return a.Min.x < b.Max.x + m && b.Min.x < a.Max.x + m && a.Min.y < b.Max.y + m && b.Min.y < a.Max.y + m;
}

float point_rect_distance(const ImVec2 p, const ImRect& r) {
    const float dx = std::max({r.Min.x - p.x, 0.0f, p.x - r.Max.x});
    const float dy = std::max({r.Min.y - p.y, 0.0f, p.y - r.Max.y});
    return std::hypot(dx, dy);
}

// Labels that touch no line, lamp or other label: each takes the first free
// of its places in its turn; then a hidden one may move up to two placed ones
// to their other places.
struct Placer {
    struct Info {
        int key = 0;
        float w = 0.0f, h = 0.0f;
        std::vector<ImVec2> places; // left edge, middle height
        bool lines = true;
        int owner = -1; // a signal's name stays nearer its own lamp than any other
        float margin = 1.0f;
    };
    float width = 0.0f, height = 0.0f, line_margin = 2.0f;
    std::vector<std::pair<ImVec2, ImVec2>> lines;
    std::vector<ImRect> hard;
    std::vector<ImVec2> lamps;
    std::vector<Info> info;
    std::vector<std::pair<int, ImRect>> labels;

    [[nodiscard]] const ImRect* placed(const int key) const {
        for (const auto& [k, box] : labels)
            if (k == key) return &box;
        return nullptr;
    }
    [[nodiscard]] const Info* info_of(const int key) const {
        for (const auto& i : info)
            if (i.key == key) return &i;
        return nullptr;
    }
    void remove(const int key) {
        std::erase_if(labels, [&](const auto& l) { return l.first == key; });
    }
    [[nodiscard]] bool free_static(const ImRect& box, const bool with_lines, const float margin) const {
        if (box.Min.x < 2.0f || box.Max.x > width - 2.0f || box.Min.y < 2.0f || box.Max.y > height - 2.0f) return false;
        if (with_lines) {
            const ImRect wide{{box.Min.x - line_margin, box.Min.y - line_margin}, {box.Max.x + line_margin, box.Max.y + line_margin}};
            for (const auto& [a, b] : lines)
                if (segment_hits(a, b, wide)) return false;
        }
        for (const auto& o : hard)
            if (rects_hit(box, o, margin)) return false;
        return true;
    }
    [[nodiscard]] std::vector<int> hits(const ImRect& box) const {
        std::vector<int> out;
        for (const auto& [k, o] : labels)
            if (rects_hit(box, o, 1.6f)) out.push_back(k);
        return out;
    }
    [[nodiscard]] bool own(const Info& i, const ImRect& box) const {
        if (i.owner < 0) return true;
        const float d0 = point_rect_distance(lamps[static_cast<std::size_t>(i.owner)], box);
        for (std::size_t k = 0; k < lamps.size(); ++k)
            if (static_cast<int>(k) != i.owner && point_rect_distance(lamps[k], box) < d0 - 3.0f) return false;
        return true;
    }
    [[nodiscard]] bool free(const Info& i, const ImRect& box) const { return own(i, box) && free_static(box, i.lines, i.margin) && hits(box).empty(); }
    static ImRect box_of(const Info& i, const ImVec2 place) { return {{place.x, place.y - i.h / 2}, {place.x + i.w, place.y + i.h / 2}}; }

    bool place(Info what) {
        info.push_back(what);
        for (const auto& at : what.places) {
            const ImRect box = box_of(what, at);
            if (free(what, box)) {
                labels.emplace_back(what.key, box);
                return true;
            }
        }
        return false;
    }
    bool repair(const int key) {
        const Info* what = info_of(key);
        if (!what) return false;
        for (const auto& at : what->places) {
            const ImRect box = box_of(*what, at);
            if (!own(*what, box) || !free_static(box, what->lines, what->margin)) continue;
            const std::vector<int> hit = hits(box);
            if (hit.empty() || hit.size() > 2) continue;
            bool known = true;
            for (const int k : hit) known = known && info_of(k) != nullptr;
            if (!known) continue;
            const auto saved = labels;
            for (const int k : hit) remove(k);
            labels.emplace_back(key, box);
            bool ok = true;
            for (const int other : hit) {
                const Info& o = *info_of(other);
                bool moved = false;
                for (const auto& place_o : o.places) {
                    const ImRect ob = box_of(o, place_o);
                    if (!free(o, ob)) continue;
                    labels.emplace_back(other, ob);
                    moved = true;
                    break;
                }
                if (!moved) {
                    ok = false;
                    break;
                }
            }
            if (ok) return true;
            labels = saved;
        }
        return false;
    }
};

struct Glyph {
    std::size_t signal = 0;
    ImVec2 base;      // on the track, from the scheme's corner
    float d = 1.0f;   // the way its trains run
    float side = 1.0f; // +1 below the track
    float sy = 0.0f;  // the lamp's row
    float lamp_x = 0.0f;
    bool dim = false;
};

// A piece of a section's row: the merged run of its level pieces at `row` that holds `x` (else the longest).
bool level_run(const diagram::Layout& layout, const std::string& section, const double row, const double x, double& from, double& to) {
    std::vector<std::pair<double, double>> runs;
    for (const auto& t : layout.tracks)
        if (t.section == section && std::abs(t.a.y - row) < 1e-6 && std::abs(t.b.y - row) < 1e-6) runs.emplace_back(std::min(t.a.x, t.b.x), std::max(t.a.x, t.b.x));
    if (runs.empty()) return false;
    std::sort(runs.begin(), runs.end());
    std::vector<std::pair<double, double>> merged;
    for (const auto& r : runs) {
        if (!merged.empty() && r.first <= merged.back().second + 1e-6) merged.back().second = std::max(merged.back().second, r.second);
        else merged.push_back(r);
    }
    const std::pair<double, double>* best = nullptr;
    for (const auto& r : merged) {
        if (x >= r.first - 1e-6 && x <= r.second + 1e-6) {
            best = &r;
            break;
        }
        if (!best || r.second - r.first > best->second - best->first) best = &r;
    }
    from = best->first;
    to = best->second;
    return true;
}

// The longest level run of a section (a train's badge where the section has no number).
bool longest_run(const diagram::Layout& layout, const std::string& section, double& row, double& from, double& to) {
    bool found = false;
    for (const auto& t : layout.tracks) {
        if (t.section != section || std::abs(t.a.y - t.b.y) > 1e-6) continue;
        double a = 0.0, b = 0.0;
        if (!level_run(layout, section, t.a.y, t.a.x, a, b)) continue;
        if (!found || b - a > to - from) {
            row = t.a.y;
            from = a;
            to = b;
            found = true;
        }
    }
    return found;
}

struct SchemeFaces {
    Face signal, track, number, section, badge;
};

void place_labels(Scheme& m, const diagram::Layout& layout, const Grid& g, const ImVec2 corner, const ImVec2 size, const std::vector<Glyph>& glyphs,
                  const std::vector<ImRect>& reserved, const SchemeFaces& faces, const float line_width, const float lamp_r, const float lamp_off) {
    const bool big = m.mode == "park";
    m.labels.clear();
    m.badges.clear();
    Placer placer;
    placer.width = size.x;
    placer.height = size.y;
    placer.line_margin = line_width / 2 + 1.0f;
    const auto rel = [&](const ImVec2 p) { return ImVec2{p.x - corner.x, p.y - corner.y}; };
    for (const auto& t : layout.tracks) {
        if (std::max(t.a.x, t.b.x) < g.c0 - 2 || std::min(t.a.x, t.b.x) > g.c1 + 2 || std::max(t.a.y, t.b.y) < g.r0 - 2 || std::min(t.a.y, t.b.y) > g.r1 + 2)
            continue;
        placer.lines.emplace_back(rel(g.at(t.a)), rel(g.at(t.b)));
    }
    for (const auto& r : reserved) placer.hard.push_back(r);
    // What was given a place, by its key: the boxes are taken at the end (a repair may move a label).
    struct Entry {
        int key = 0;
        std::string text;
        int kind = 0;
        bool found = false;
    };
    std::vector<Entry> entries;
    const auto tight = [](const Face& f, const std::string& s) { return ImVec2{text_size(f, s).x, f.size * 0.78f}; };

    // The lamps, and the one the search found with its ring.
    int found_glyph = -1;
    for (std::size_t k = 0; k < glyphs.size(); ++k) {
        const Glyph& gl = glyphs[k];
        const ImVec2 lamp{gl.lamp_x, gl.sy};
        placer.lamps.push_back(lamp);
        placer.hard.push_back({{std::min(gl.base.x, lamp.x - lamp_r) - 1.0f, std::min(gl.base.y, lamp.y - lamp_r) - 0.5f},
                               {std::max(gl.base.x, lamp.x + lamp_r) + 1.0f, std::max(gl.base.y, lamp.y + lamp_r) + 0.5f}});
        if (!m.found.empty() && found_glyph < 0 && layout.signals[gl.signal].name == m.found) found_glyph = static_cast<int>(k);
    }
    const float halo_r = big ? 17.0f : 11.0f;
    if (found_glyph >= 0) {
        const ImVec2 c = placer.lamps[static_cast<std::size_t>(found_glyph)];
        placer.hard.push_back({{c.x - halo_r - 3.0f, c.y - halo_r - 3.0f}, {c.x + halo_r + 3.0f, c.y + halo_r + 3.0f}});
    }

    // The trains' badges and the tracks' numbers: a number on its line (the line broken under it), the badge beside it.
    const float badge_h = big ? diagram::train_badge_size({}, 15.0f).y : 14.0f;
    const auto badge_w = [&](const diagram::TrainTag& tag) { return big ? diagram::train_badge_size(tag, 15.0f).x : text_size(faces.badge, tag.number).x + 17.0f; };
    std::vector<unsigned char> train_done(m.trains.size(), 0);
    for (std::size_t k = 0; k < m.trains.size(); ++k) { // above its piece: the approach past the entry
        const auto& train = m.trains[k];
        if (!train.above) continue;
        train_done[k] = 1;
        double row = 0.0, from = 0.0, to = 0.0;
        if (!longest_run(layout, train.tag.section, row, from, to) || !g.sees((from + to) / 2, row, 3.5)) continue;
        const float w = badge_w(train.tag);
        const ImVec2 a = rel(g.at((from + to) / 2, row));
        const float x = std::clamp(a.x - w / 2, 3.0f, size.x - 3.0f - w);
        const float y = a.y - g.cy * 0.95f;
        const ImRect box{{x, y - badge_h / 2}, {x + w, y + badge_h / 2}};
        m.badges.push_back({box, k});
        placer.hard.push_back(box);
    }
    int key = 100000;
    m.tracks = 0;
    m.hidden_tracks = 0;
    const auto train_on = [&](const std::string& section) -> int {
        for (std::size_t k = 0; k < m.trains.size(); ++k)
            if (!train_done[k] && m.trains[k].tag.section == section) return static_cast<int>(k);
        return -1;
    };
    struct Numbered {
        std::string text, section;
        double row = 0.0, from = 0.0, to = 0.0;
    };
    std::vector<Numbered> numbered;
    for (const auto& label : layout.track_labels) {
        Numbered nm{label.text, label.section, label.at.y, 0.0, 0.0};
        if (level_run(layout, label.section, label.at.y, label.at.x, nm.from, nm.to)) numbered.push_back(std::move(nm));
    }
    for (std::size_t k = 0; k < m.trains.size(); ++k) { // a train on a piece with no number
        const auto& section = m.trains[k].tag.section;
        if (train_done[k] || std::any_of(numbered.begin(), numbered.end(), [&](const Numbered& nm) { return nm.section == section; })) continue;
        Numbered nm{"", section, 0.0, 0.0, 0.0};
        if (longest_run(layout, section, nm.row, nm.from, nm.to)) numbered.push_back(std::move(nm));
    }
    for (const auto& nm : numbered) {
        ++key;
        if (!g.sees((nm.from + nm.to) / 2, nm.row, 0.0)) continue;
        if (m.has_keep && !has(m.keep, nm.section)) continue;
        const ImVec2 a = rel(g.at(nm.from, nm.row)), b = rel(g.at(nm.to, nm.row));
        const float span = b.x - a.x;
        const int train = train_on(nm.section);
        std::vector<ImRect> label_places, badge_places;
        ImVec2 ts{0.0f, 0.0f};
        if (!nm.text.empty()) {
            ts = tight(faces.track, nm.text);
            const float hb = ts.y / 2 + 0.3f;
            static const float plain_at[] = {0.5f, 0.42f, 0.58f, 0.34f, 0.66f, 0.26f, 0.74f, 0.18f, 0.82f, 0.1f, 0.9f};
            static const float beside_train[] = {0.2f, 0.28f, 0.12f, 0.36f, 0.06f, 0.82f, 0.9f, 0.74f, 0.44f};
            const float* fr = train >= 0 ? beside_train : plain_at;
            const std::size_t count = train >= 0 ? std::size(beside_train) : std::size(plain_at);
            for (std::size_t i = 0; i < count; ++i) {
                const float x = a.x + span * fr[i];
                const ImRect bx{{x - ts.x / 2 - 3.0f, a.y - hb}, {x + ts.x / 2 + 3.0f, a.y + hb}};
                if (bx.Min.x >= a.x + 2.0f && bx.Max.x <= b.x - 2.0f) label_places.push_back(bx);
            }
        }
        if (train >= 0) {
            const float w = badge_w(m.trains[static_cast<std::size_t>(train)].tag);
            static const float badge_at[] = {0.62f, 0.55f, 0.7f, 0.48f, 0.78f, 0.4f, 0.86f, 0.32f, 0.5f};
            for (const float f : badge_at) {
                const float x = a.x + span * f;
                ImRect bx{{x - w / 2, a.y - badge_h / 2}, {x + w / 2, a.y + badge_h / 2}};
                if (bx.Max.x > size.x - 2.0f) bx = {{size.x - 2.0f - w, bx.Min.y}, {size.x - 2.0f, bx.Max.y}};
                badge_places.push_back(bx);
            }
        }
        const auto clear = [&](const ImRect& bx) { return placer.free_static(bx, false, 0.3f) && placer.hits(bx).empty(); };
        const ImRect* chosen_label = nullptr;
        const ImRect* chosen_badge = nullptr;
        if (!label_places.empty() && !badge_places.empty()) {
            for (const auto& lb : label_places) {
                if (!clear(lb)) continue;
                for (const auto& bb : badge_places)
                    if (!rects_hit(bb, lb, 3.0f) && clear(bb)) {
                        chosen_label = &lb;
                        chosen_badge = &bb;
                        break;
                    }
                if (chosen_label) break;
            }
        } else if (!label_places.empty()) {
            for (const auto& lb : label_places)
                if (clear(lb)) {
                    chosen_label = &lb;
                    break;
                }
        }
        if (train >= 0 && !chosen_badge && !badge_places.empty()) {
            chosen_badge = &badge_places.front();
            for (const auto& bb : badge_places)
                if (clear(bb)) {
                    chosen_badge = &bb;
                    break;
                }
            chosen_label = nullptr;
            for (const auto& lb : label_places)
                if (clear(lb) && !rects_hit(*chosen_badge, lb, 0.3f)) {
                    chosen_label = &lb;
                    break;
                }
        }
        if (chosen_badge) {
            m.badges.push_back({*chosen_badge, static_cast<std::size_t>(train)});
            placer.hard.push_back(*chosen_badge);
            train_done[static_cast<std::size_t>(train)] = 1;
        }
        if (nm.text.empty()) continue;
        if (chosen_label) {
            placer.labels.emplace_back(key, *chosen_label);
            Placer::Info info;
            info.key = key;
            info.w = chosen_label->GetWidth();
            info.h = chosen_label->GetHeight();
            info.lines = false;
            info.margin = 0.3f;
            for (const auto& lb : label_places) info.places.push_back({lb.Min.x, lb.GetCenter().y});
            placer.info.push_back(std::move(info));
            entries.push_back({key, nm.text, 0, false});
            ++m.tracks;
            continue;
        }
        // Beside the line, in the band above or below it.
        Placer::Info info;
        info.key = key;
        info.w = ts.x;
        info.h = ts.y;
        const float xm = (a.x + b.x) / 2;
        static const float shifts[] = {0.0f, -0.6f, 0.6f, -1.2f, 1.2f, -1.8f, 1.8f, -2.4f, 2.4f, -3.0f, 3.0f};
        for (const float vy : {-1.0f, 1.0f})
            for (const float dx : shifts) info.places.push_back({xm - ts.x / 2 + dx * g.cx, a.y + vy * g.cy / 2});
        if (placer.place(std::move(info))) {
            entries.push_back({key, nm.text, 1, false});
            ++m.tracks;
        } else {
            ++m.hidden_tracks;
        }
    }

    // The signals' names, each next to its own lamp.
    std::vector<std::size_t> order(glyphs.size());
    for (std::size_t k = 0; k < order.size(); ++k) order[k] = k;
    const auto rank = [&](const std::size_t k) {
        const auto& s = layout.signals[glyphs[k].signal];
        return std::tuple<bool, bool, bool, bool, float>{s.name != m.found, glyphs[k].dim, !has(m.priority, s.name), s.kind == diagram::SignalKind::shunt,
                                                         glyphs[k].base.x};
    };
    std::sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) { return rank(a) < rank(b); });
    std::vector<int> hidden;
    m.signals = 0;
    for (const std::size_t k : order) {
        const Glyph& gl = glyphs[k];
        if (gl.dim) continue;
        ++m.signals;
        const std::string& name = layout.signals[gl.signal].name;
        const ImVec2 ts = tight(faces.signal, name);
        Placer::Info info;
        info.key = static_cast<int>(k);
        info.w = ts.x;
        info.h = ts.y;
        info.owner = static_cast<int>(k);
        if (static_cast<int>(k) == found_glyph) {
            const ImVec2 c = placer.lamps[k];
            const float r = halo_r;
            info.places = {{c.x - r - 6.0f - ts.x, c.y},          {c.x + r + 6.0f, c.y},
                           {c.x - ts.x / 2, c.y - r - 4.0f - ts.y / 2}, {c.x - ts.x / 2, c.y + r + 4.0f + ts.y / 2},
                           {c.x - r - 2.0f - ts.x, c.y - r + 2.0f},    {c.x + r + 2.0f, c.y - r + 2.0f},
                           {c.x - r - 2.0f - ts.x, c.y + r - 2.0f},    {c.x + r + 2.0f, c.y + r - 2.0f}};
        }
        const float band = g.cy / 2;
        for (const float vy : {gl.side, -gl.side}) {
            const float yc = !big ? gl.base.y + vy * band : vy == gl.side ? gl.sy : gl.base.y - gl.side * lamp_off;
            for (const float slide : {0.0f, 0.5f, 1.0f, 1.5f}) {
                const float sl = slide * (big ? 0.5f : 1.0f) * g.cx;
                info.places.push_back({gl.base.x - gl.d * (3.0f + sl) - (gl.d > 0.0f ? ts.x : 0.0f), yc});
                info.places.push_back({gl.lamp_x + gl.d * (lamp_r + 3.0f + sl) - (gl.d < 0.0f ? ts.x : 0.0f), yc});
            }
            info.places.push_back({gl.base.x - ts.x / 2, yc});
        }
        if (!placer.place(std::move(info))) hidden.push_back(static_cast<int>(k));
    }
    std::erase_if(hidden, [&](const int k) { return placer.repair(k); });
    m.hidden = static_cast<int>(hidden.size());
    m.letters = 0;
    for (std::size_t k = 0; k < glyphs.size(); ++k)
        if (placer.placed(static_cast<int>(k))) {
            entries.push_back({static_cast<int>(k), layout.signals[glyphs[k].signal].name, 2, static_cast<int>(k) == found_glyph});
            ++m.letters;
        }

    // A park close up: the switches' numbers and the sections' names too.
    if (big) {
        int sk = 200000;
        for (const auto& sw : layout.switches) {
            ++sk;
            if (!g.sees(sw.at.x, sw.at.y, 0.0)) continue;
            if (m.has_keep) {
                bool any = false;
                for (std::size_t i = 0; i < layout.tracks.size() && !any; ++i)
                    any = m.inner[i] && (same(layout.tracks[i].a, sw.at) || same(layout.tracks[i].b, sw.at));
                if (!any) continue;
            }
            const ImVec2 c = rel(g.at(sw.at));
            const ImVec2 ts = tight(faces.number, sw.text());
            const bool up = sw.plus.y > sw.at.y || sw.minus.y > sw.at.y;
            const float first = up ? 1.0f : -1.0f;
            const float band = g.cy / 2;
            Placer::Info info;
            info.key = sk;
            info.w = ts.x;
            info.h = ts.y;
            for (const float vy : {first, -first})
                for (const float dx : {0.0f, -0.35f, 0.35f, -0.7f, 0.7f, -1.0f, 1.0f}) info.places.push_back({c.x - ts.x / 2 + dx * g.cx, c.y + vy * band});
            for (const float vy : {first, -first})
                for (const float dx : {-1.0f, 1.0f}) info.places.push_back({c.x + dx * (ts.x / 2 + 8.0f) - ts.x / 2, c.y + vy * band * 0.62f});
            for (const float vy : {first, -first})
                for (const float dx : {0.0f, -0.5f, 0.5f, -1.0f, 1.0f}) info.places.push_back({c.x - ts.x / 2 + dx * g.cx, c.y + vy * band * 1.5f});
            if (placer.place(std::move(info)) || placer.repair(sk)) entries.push_back({sk, sw.text(), 3, false});
        }
        int ck = 300000;
        for (const auto& label : layout.section_labels) {
            ++ck;
            if (m.has_keep && !has(m.keep, label.section)) continue;
            const std::string& name = label.text.empty() ? label.section : label.text;
            const ImVec2 ts = tight(faces.section, name);
            const float band = g.cy / 2;
            Placer::Info info;
            info.key = ck;
            info.w = ts.x;
            info.h = ts.y;
            if (g.sees(label.at.x, label.at.y + 0.5, 0.0)) {
                const ImVec2 c = rel(g.at(label.at.x, label.at.y + 0.5));
                for (const float dy : {1.0f, -1.0f, 2.0f, -2.0f})
                    for (const float dx : {0.0f, -0.5f, 0.5f, -1.0f, 1.0f, -1.5f, 1.5f}) info.places.push_back({c.x - ts.x / 2 + dx * g.cx, c.y + dy * band});
            }
            for (const auto& t : layout.tracks) { // else anywhere along the section's own pieces in view
                if (t.section != label.section) continue;
                for (const double at : {0.5, 0.25, 0.75}) {
                    const double col = t.a.x + (t.b.x - t.a.x) * at, row = t.a.y + (t.b.y - t.a.y) * at;
                    if (!g.sees(col, row, 0.0)) continue;
                    const ImVec2 c = rel(g.at(col, row));
                    info.places.push_back({c.x - ts.x / 2, c.y + band});
                    info.places.push_back({c.x - ts.x / 2, c.y - band});
                }
            }
            if (info.places.empty()) continue;
            if (placer.place(std::move(info)) || placer.repair(ck)) entries.push_back({ck, name, 4, false});
        }
    }
    for (const auto& e : entries)
        if (const ImRect* box = placer.placed(e.key)) m.labels.push_back({*box, e.text, e.kind, e.found});
}

std::string filled(std::string s, const Scheme& m) {
    const std::pair<const char*, int> values[] = {{"{hidden}", m.hidden},           {"{signals}", m.signals},
                                                  {"{letters}", m.letters},         {"{tracks}", m.tracks},
                                                  {"{tracks_all}", m.tracks + m.hidden_tracks}, {"{trains}", static_cast<int>(m.badges.size())}};
    for (const auto& [key, value] : values) {
        const std::string_view k = key;
        for (auto at = s.find(k); at != std::string::npos; at = s.find(k, at)) s.replace(at, k.size(), std::to_string(value));
    }
    return s;
}

void draw_scheme(Block& b, Context& context) {
    auto& m = model_of<Scheme>(b, read_scheme);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 size{std::floor(avail.x), std::floor(b.height > 0.0f ? b.height : std::max(30.0f, avail.y + b.height))};
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const diagram::Layout* found_layout = context.layout ? context.layout(m.station) : nullptr;
    if (!found_layout || found_layout->tracks.empty() || size.x < 40.0f) {
        ImGui::Dummy(size);
        return;
    }
    const diagram::Layout& layout = *found_layout;
    if (m.layout != &layout) {
        prepare_scheme(m, layout);
        m.layout = &layout;
        m.size = {-1.0f, -1.0f};
    }
    const bool strip = m.mode == "strip", big = m.mode == "park";
    const ImVec2 pad = strip ? ImVec2{6.0f, 4.0f} : big ? ImVec2{0.0f, 0.0f} : ImVec2{14.0f, 12.0f};
    Grid g;
    g.c0 = m.has_view ? m.view[0] : static_cast<float>(layout.view[0]);
    g.r0 = m.has_view ? m.view[1] : static_cast<float>(layout.view[1]);
    g.c1 = m.has_view ? m.view[2] : static_cast<float>(layout.view[2]);
    g.r1 = m.has_view ? m.view[3] : static_cast<float>(layout.view[3]);
    g.cx = (size.x - 2 * pad.x) / std::max(1.0f, g.c1 - g.c0);
    g.cy = (size.y - 2 * pad.y) / std::max(1.0f, g.r1 - g.r0);
    g.origin = {p.x + pad.x, p.y + pad.y};
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 bg = window_colour();
    const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border);
    const ImU32 selected = diagram::colour("selected");
    list->PushClipRect(p, {p.x + size.x, p.y + size.y}, true);
    const auto colour_of = [&](const unsigned char state) {
        return diagram::colour(state == 3 ? "occupied" : state == 1 ? "route" : state == 2 ? "shunt_route" : "track");
    };

    if (strip) { // the overview: the whole station small, the frame of what the view shows
        list->AddRectFilled(p, {p.x + size.x, p.y + size.y}, IM_COL32(10, 10, 12, 255));
        list->AddRect(p, {p.x + size.x, p.y + size.y}, border);
        for (const bool busy : {false, true})
            for (std::size_t i = 0; i < layout.tracks.size(); ++i) {
                if ((m.state[i] != 0) != busy) continue;
                list->AddLine(g.at(layout.tracks[i].a), g.at(layout.tracks[i].b), busy ? colour_of(m.state[i]) : IM_COL32(92, 98, 108, 255), busy ? 1.4f : 1.0f);
            }
        if (m.has_frame) {
            const ImVec2 a = g.at(m.frame[0], m.frame[3]), c = g.at(m.frame[2], m.frame[1]);
            const ImRect fb{{a.x, std::max(p.y + 1.0f, a.y)}, {c.x, std::min(p.y + size.y - 1.0f, c.y)}};
            list->AddRectFilled(fb.Min, fb.Max, (selected & 0x00FFFFFF) | (36u << 24));
            list->AddRect(fb.Min, fb.Max, selected, 0.0f, 0, 2.0f);
        }
        list->PopClipRect();
        ImGui::Dummy(size);
        return;
    }

    const float lw = big ? 5.0f : 2.6f;
    const float cut = big ? g.cx * 0.3f : std::max(4.0f, g.cx * 0.34f);
    // The tracks: the other parks' dimmed first, then free, routes, occupied.
    for (const bool own : {false, true})
        for (const int pass : {0, 1, 3}) {
            for (std::size_t i = 0; i < layout.tracks.size(); ++i) {
                const auto& t = layout.tracks[i];
                if ((m.inner[i] != 0) != own) continue;
                const unsigned char state = m.state[i];
                if (pass == 0 ? state != 0 : pass == 1 ? (state != 1 && state != 2) : state != 3) continue;
                if (std::max(t.a.x, t.b.x) < g.c0 - 2 || std::min(t.a.x, t.b.x) > g.c1 + 2 || std::max(t.a.y, t.b.y) < g.r0 - 2 ||
                    std::min(t.a.y, t.b.y) > g.r1 + 2)
                    continue;
                ImVec2 a = g.at(t.a), c = g.at(t.b);
                const float len = std::hypot(c.x - a.x, c.y - a.y);
                if (m.trim[i]) {
                    if (len <= cut) continue;
                    const ImVec2 u{(c.x - a.x) / len, (c.y - a.y) / len};
                    if (m.trim[i] & 1) a = {a.x + u.x * cut, a.y + u.y * cut};
                    if (m.trim[i] & 2) c = {c.x - u.x * cut, c.y - u.y * cut};
                }
                ImU32 col = colour_of(state);
                if (!own) col = diagram::mix(col, bg, 0.62f);
                list->AddLine(a, c, col, lw);
                if (big) { // round the joints of thick lines
                    if (!(m.trim[i] & 1)) list->AddCircleFilled(a, lw / 2, col, 8);
                    if (!(m.trim[i] & 2)) list->AddCircleFilled(c, lw / 2, col, 8);
                }
            }
        }
    // The routes in the queue: dots beside their way.
    for (const auto& name : m.queued) {
        const auto* route = layout.find_route(name);
        if (!route) continue;
        for (std::size_t i = 0; i + 1 < route->path.size(); ++i) {
            const ImVec2 a = g.at(route->path[i]), c = g.at(route->path[i + 1]);
            const float len = std::hypot(c.x - a.x, c.y - a.y);
            if (len < 1e-3f) continue;
            ImVec2 nrm{(c.y - a.y) / len, -(c.x - a.x) / len};
            if (nrm.y < 0.0f || (std::abs(nrm.y) < 1e-6f && nrm.x < 0.0f)) nrm = {-nrm.x, -nrm.y};
            const float off = std::max(4.2f, lw * 1.4f);
            dashes(list, {a.x + nrm.x * off, a.y + nrm.y * off}, {c.x + nrm.x * off, c.y + nrm.y * off}, diagram::colour("queued"), big ? 2.0f : 1.6f,
                   big ? 4.0f : 3.0f, big ? 4.0f : 3.0f);
        }
    }
    for (const auto& buffer : layout.buffers) {
        if (!g.sees(buffer.x, buffer.y, 0.3)) continue;
        const ImVec2 c = g.at(buffer);
        const float k = lw * (big ? 1.6f : 1.9f);
        list->AddLine({c.x, c.y - k}, {c.x, c.y + k}, diagram::colour("track"), lw * 0.8f);
    }

    // The signals: a mast, an arm and one lamp.
    const float lamp_r = big ? 5.0f : 3.3f;
    const float lamp_off = lw / 2 + (big ? 7.0f : 4.3f);
    const float arm = big ? 4.5f : 2.6f;
    std::vector<Glyph> glyphs;
    for (std::size_t k = 0; k < layout.signals.size(); ++k) {
        const auto& s = layout.signals[k];
        if (!g.sees(s.at.x, s.at.y, 0.1)) continue;
        const ImVec2 base = g.at(s.at);
        Glyph gl;
        gl.signal = k;
        gl.d = s.dir > 0 ? 1.0f : -1.0f;
        gl.side = gl.d;
        gl.dim = m.has_keep && !m.signal_inner[k];
        const float sy = base.y + gl.side * lamp_off;
        const float lamp_x = base.x + gl.d * (arm + lamp_r);
        std::string_view aspect;
        for (const auto& [name, value] : m.aspects)
            if (name == s.name) aspect = value;
        ImU32 lamp = diagram::colour(aspect == "W"   ? "lamp_white"
                                     : aspect == "Y" ? "lamp_yellow"
                                     : aspect == "G" ? "lamp_green"
                                     : aspect == "R" ? "lamp_red"
                                     : s.kind == diagram::SignalKind::shunt ? "lamp_blue"
                                                                            : "lamp_red");
        ImU32 mast = diagram::colour("mast");
        ImU32 rim = IM_COL32(206, 210, 218, 255);
        if (gl.dim) {
            lamp = diagram::mix(lamp, bg, 0.6f);
            mast = diagram::mix(mast, bg, 0.6f);
            rim = diagram::mix(rim, bg, 0.6f);
        }
        const float wl = big ? 1.6f : 1.3f;
        list->AddLine({base.x, base.y + gl.side * (lw / 2 + 0.6f)}, {base.x, sy}, mast, wl);
        list->AddLine({base.x, sy}, {base.x + gl.d * arm, sy}, mast, wl);
        list->AddCircleFilled({lamp_x, sy}, lamp_r, lamp, 16);
        list->AddCircle({lamp_x, sy}, lamp_r, rim, 16, big ? 1.0f : 0.8f);
        gl.base = {base.x - p.x, base.y - p.y};
        gl.sy = sy - p.y;
        gl.lamp_x = lamp_x - p.x;
        glyphs.push_back(gl);
    }

    // What stands at fixed places: the neighbours' names and the boxes; the labels keep clear of them.
    SchemeFaces faces;
    faces.signal = face(context, "sans");
    faces.track = big ? Face{face(context, "heading").font, 20.0f} : face(context, "sans_bold");
    faces.number = face(context, "sans_bold");
    faces.section = face(context, "sans");
    faces.badge = face(context, "mono");
    std::vector<ImRect> reserved;
    struct EndText {
        ImVec2 at;
        std::string text;
        Face f;
        ImU32 colour;
    };
    std::vector<EndText> ends;
    if (!big)
        for (const auto& e : layout.stretch_ends) {
            const ImVec2 at = g.at(e.at);
            float y = at.y;
            for (const bool name : {true, false}) {
                const std::string& s = name ? e.name : e.info;
                if (s.empty()) continue;
                const Face f = face(context, name ? "sans_bold" : "sans");
                const ImVec2 ts = text_size(f, s);
                const ImVec2 corner{e.right ? at.x - ts.x : at.x, y - ts.y / 2};
                ends.push_back({corner, s, f, name ? IM_COL32(226, 232, 240, 255) : IM_COL32(140, 148, 160, 255)});
                reserved.push_back({{corner.x - p.x, corner.y - p.y}, {corner.x - p.x + ts.x, corner.y - p.y + ts.y}});
                y += g.cy * 1.1f;
            }
        }
    for (const auto& box : m.boxes) {
        const ImVec2 a = g.at(box.from), c = g.at(box.to);
        reserved.push_back({{a.x - p.x - 4.0f, a.y - p.y}, {c.x - p.x, c.y - p.y}});
    }
    if (m.size.x != size.x || m.size.y != size.y) {
        place_labels(m, layout, g, p, size, glyphs, reserved, faces, lw, lamp_r, lamp_off);
        m.size = size;
    }

    for (const auto& e : ends) text_at(list, e.f, e.at, e.colour, e.text);
    for (const auto& label : m.labels) {
        const ImRect box{{label.box.Min.x + p.x, label.box.Min.y + p.y}, {label.box.Max.x + p.x, label.box.Max.y + p.y}};
        const Face& f = label.kind <= 1 ? faces.track : label.kind == 2 ? faces.signal : label.kind == 3 ? faces.number : faces.section;
        ImU32 col = IM_COL32(226, 230, 238, 255);
        if (label.kind == 2) col = label.found ? selected : big ? IM_COL32(214, 220, 230, 255) : IM_COL32(200, 208, 220, 255);
        else if (label.kind == 3) col = diagram::colour("switch_number");
        else if (label.kind == 4) col = diagram::colour("section_label");
        if (label.kind == 0) list->AddRectFilled(box.Min, box.Max, bg);
        const ImVec2 ts = text_size(f, label.text);
        text_at(list, f, {box.GetCenter().x - ts.x / 2, box.GetCenter().y - ts.y / 2}, col, label.text);
    }
    for (const auto& badge : m.badges) {
        const auto& tag = m.trains[badge.train].tag;
        const ImVec2 at{badge.box.Min.x + p.x, badge.box.Min.y + p.y};
        if (big) {
            diagram::draw_train_badge(list, at, tag, nullptr, 15.0f, IM_COL32(12, 13, 16, 255), false, true);
            continue;
        }
        const char* kinds[] = {"pass", "freight", "suburb", "shunt", "other"};
        const ImU32 col = diagram::colour(kinds[std::min<std::size_t>(static_cast<std::size_t>(tag.kind), 4)]);
        const ImVec2 to{badge.box.Max.x + p.x, badge.box.Max.y + p.y};
        list->AddRectFilled(at, to, IM_COL32(12, 13, 16, 255), 2.0f);
        list->AddRect(at, to, col, 2.0f, 0, 1.4f);
        const float cy = (at.y + to.y) / 2;
        text_middle(list, faces.badge, {at.x + (tag.dir < 0 ? 14.0f : 4.0f), cy}, col, tag.number);
        if (tag.dir) {
            const float d = tag.dir > 0 ? 1.0f : -1.0f;
            const float ax = tag.dir > 0 ? to.x - 7.0f : at.x + 7.0f;
            list->AddTriangleFilled({ax - 3.0f * d, cy - 3.75f}, {ax + 3.0f * d, cy}, {ax - 3.0f * d, cy + 3.75f}, col);
        }
    }
    // What the search found: a ring around its lamp (it flashes).
    if (!m.found.empty() && (context.still || std::fmod(context.time, 1.0) < 0.65))
        for (const auto& gl : glyphs) {
            if (layout.signals[gl.signal].name != m.found) continue;
            const ImVec2 c{gl.lamp_x + p.x, gl.sy + p.y};
            const float r = big ? 17.0f : 11.0f;
            list->AddCircle(c, r * 0.62f, selected, 24, 2.0f);
            for (int a = 0; a < 16; a += 2) {
                list->PathArcTo(c, r, static_cast<float>(a) / 16.0f * 6.2831853f, static_cast<float>(a + 1) / 16.0f * 6.2831853f, 6);
                list->PathStroke(selected, ImDrawFlags_None, 1.6f);
            }
            break;
        }
    list->PopClipRect();

    // The boxes on the scheme's empty places: its legend, what the zoom hides.
    for (std::size_t i = 0; i < m.boxes.size(); ++i) {
        auto& box = m.boxes[i];
        const ImVec2 a = g.at(box.from), c = g.at(box.to);
        for (std::size_t k = 0; k < box.blocks.size(); ++k) box.blocks[k].text = filled(box.texts[k], m);
        const bool plain = box.tone == Tone::normal;
        const ImU32 col = plain ? border : tone_colour(box.tone);
        ImGui::SetCursorScreenPos({std::floor(a.x - 4.0f), std::floor(a.y)});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, plain ? diagram::mix(bg, IM_COL32(40, 44, 52, 255), 0.5f) : diagram::mix(col, bg, 0.86f));
        ImGui::PushStyleColor(ImGuiCol_Border, plain ? border : diagram::mix(col, bg, 0.35f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8.0f, 5.0f});
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::BeginChild("##box", {std::floor(c.x - a.x + 4.0f), std::floor(c.y - a.y)}, ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
            draw_blocks(box.blocks, context);
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(size);
}

} // namespace

void register_queue_blocks() {
    register_block("scheme", draw_scheme);
    register_block("fold_row", draw_fold_row);
    register_block("schedule", draw_schedule);
    register_block("symbols", draw_symbols);
    register_block("stretch_view", draw_stretch_view);
    register_block("big_buttons", draw_big_buttons);
}

} // namespace openrts::dispatch
