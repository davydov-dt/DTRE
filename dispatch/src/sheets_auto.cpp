// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Blocks of auto working, diagnostics and the server's profile (sheets 30-37, 48): the kinds this group's
// scenes need beyond the common ones (include/openrts/dispatch/blocks.hpp),
// registered by name for {kind: "…"} in a scene.
//
//   {kind: "time_axis", from: 42, to: 57, ticks: 1, major: 3, inset: 26,
//    labels: [{at: 42, text: "12:42", tone}],          under the bar
//    bands: [{from: 0, to: 2, tone: "ok"}],            parts of the bar filled
//    flags: [{at: 42.13, text: "сейчас 12:42:08", tone: "error", side: "above" | "below"}],
//                                                      a line across the bar with its words
//    notes: [{at: 2, text: "2 с: неизвестна", tone}],  words above the bar, no line
//    marks: [{at: 46, n: 1, tone: "info"}]}            numbered circles on the bar
//        a stretch of time: what the automation does in the next minutes (sheet 33),
//        how long a section has no data (sheet 35)
//   {kind: "phase_bar", label: "Тик … по фазам:", total: "всего 0,30 мс", note: "…",
//    parts: [{text: "занятость 0,05 мс", short: "0,05", weight: 0.05, tone: "info"}]}
//        a tick's phases, each as wide as it cost (sheet 36)
//   {kind: "stacked_bars", height, series: ["info", "callout", …],
//    bars: [{label: "08:00–09:00", values: [40, 0, 3, 30, 0], selected, note: "…"}]}
//        counts by hour stacked by kind, the sum over each bar (sheet 37)
//   {kind: "rounds", total: "итог", cell: 44, lead: 60,
//    rows: [{name: "НII", rounds: "ЖКЖКЖКЖК", result: "К"}]}
//        the aspects two signals took round by round when they did not settle (sheet 35)

#include "blocks_internal.hpp"
#include "sheets.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using core::json5::Value;
using namespace detail;

namespace {

std::string text_of(const Value& o, const char* key) {
    const auto* v = o.find(key);
    if (!v) return {};
    if (v->is_string()) return v->string;
    if (v->is_number()) {
        const auto whole = static_cast<long long>(v->number);
        return static_cast<double>(whole) == v->number ? std::to_string(whole) : std::to_string(v->number);
    }
    return {};
}
float real_of(const Value& o, const char* key, const float fallback = 0.0f) {
    const auto* v = o.find(key);
    return v && v->is_number() ? static_cast<float>(v->number) : fallback;
}
bool flag_of(const Value& o, const char* key) {
    const auto* v = o.find(key);
    return v && v->is_boolean() && v->boolean;
}
const std::vector<Value>& list_of(const Value& o, const char* key) {
    static const std::vector<Value> none;
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_array() ? v->items : none;
}
Tone tone_of(const Value& o, const Tone fallback) {
    const auto* v = o.find("tone");
    return v && v->is_string() ? tone_from(v->string) : fallback;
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

// A UTF-8 string's letters.
std::vector<std::string> letters_of(const std::string_view s) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        out.emplace_back(s.substr(i, n));
        i += n;
    }
    return out;
}

void centred(ImDrawList* list, const Face& f, const ImVec2 centre, const ImU32 colour, const std::string& s) {
    const ImVec2 size = text_size(f, s);
    text_at(list, f, {centre.x - size.x / 2, centre.y - size.y / 2}, colour, s);
}

// ---------------------------------------------------------------- time_axis

struct AxisText {
    float at = 0.0f;
    std::string text;
    Tone tone = Tone::disabled;
    bool above = false;
};
struct AxisBand {
    float from = 0.0f;
    float to = 0.0f;
    Tone tone = Tone::ok;
};
struct AxisMark {
    float at = 0.0f;
    int number = 0;
    Tone tone = Tone::info;
};
struct TimeAxis {
    float from = 0.0f;
    float to = 1.0f;
    float ticks = 0.0f;
    int major = 0;
    float inset = 26.0f;
    std::vector<AxisText> labels;
    std::vector<AxisText> flags;
    std::vector<AxisText> notes;
    std::vector<AxisBand> bands;
    std::vector<AxisMark> marks;
};

void read_axis(const Value& o, TimeAxis& axis) {
    axis.from = real_of(o, "from", 0.0f);
    axis.to = real_of(o, "to", axis.from + 1.0f);
    if (axis.to <= axis.from) axis.to = axis.from + 1.0f;
    axis.ticks = real_of(o, "ticks", 0.0f);
    axis.major = static_cast<int>(real_of(o, "major", 0.0f));
    axis.inset = real_of(o, "inset", 26.0f);
    const auto texts = [&](const char* key, std::vector<AxisText>& to, const Tone tone) {
        for (const auto& v : list_of(o, key)) {
            if (!v.is_object()) continue;
            to.push_back({real_of(v, "at"), text_of(v, "text"), tone_of(v, tone), text_of(v, "side") == "above"});
        }
    };
    texts("labels", axis.labels, Tone::disabled);
    texts("flags", axis.flags, Tone::normal);
    texts("notes", axis.notes, Tone::disabled);
    for (const auto& v : list_of(o, "bands"))
        if (v.is_object()) axis.bands.push_back({real_of(v, "from"), real_of(v, "to"), tone_of(v, Tone::ok)});
    for (const auto& v : list_of(o, "marks"))
        if (v.is_object()) axis.marks.push_back({real_of(v, "at"), static_cast<int>(real_of(v, "n")), tone_of(v, Tone::info)});
}

void time_axis_block(Block& b, Context& context) {
    const TimeAxis& axis = model_of<TimeAxis>(b, read_axis);
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const Face small = face(context, "small");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = std::max(120.0f, ImGui::GetContentRegionAvail().x);
    const float x0 = p.x + axis.inset;
    const float x1 = p.x + width - axis.inset;
    const auto x_of = [&](const float t) { return x0 + (t - axis.from) / (axis.to - axis.from) * (x1 - x0); };
    bool above = !axis.notes.empty();
    bool below = !axis.labels.empty();
    for (const auto& f : axis.flags) (f.above ? above : below) = true;
    const float half = axis.bands.empty() ? 3.0f : 6.0f; // the bar's half height
    const float cy = p.y + (above ? small.size + 8.0f : 12.0f) + half;
    const float text_y = cy + half + 8.0f; // the words under the bar

    list->AddRectFilled({x0, cy - half}, {x1, cy + half}, diagram::mix(ImGui::GetColorU32(ImGuiCol_Border), window, 0.3f));
    for (const auto& band : axis.bands)
        list->AddRectFilled({x_of(band.from), cy - half}, {x_of(band.to), cy + half}, diagram::mix(tone_colour(band.tone), window, 0.4f));
    if (!axis.bands.empty()) list->AddRect({x0, cy - half}, {x1, cy + half}, diagram::mix(ImGui::GetColorU32(ImGuiCol_Text), window, 0.6f));
    if (axis.ticks > 0.0f) {
        int n = 0;
        for (float t = axis.from; t <= axis.to + axis.ticks * 0.01f; t += axis.ticks, ++n) {
            const float reach = axis.major > 0 && n % axis.major == 0 ? 7.0f : 4.0f;
            const float x = std::floor(x_of(t)) + 0.5f;
            list->AddLine({x, cy - reach}, {x, cy + reach}, dim);
        }
    }
    // Words stay inside the block: centred on their place where there is room, else pulled in from the edge.
    const auto place = [&](const float x, const float w, const bool centre) {
        const float left = centre ? x - w / 2 : x;
        return std::clamp(left, p.x, std::max(p.x, p.x + width - w));
    };
    for (const auto& l : axis.labels) {
        const float w = text_size(small, l.text).x;
        text_at(list, small, {place(x_of(l.at), w, true), text_y}, text_colour(l.tone, false), l.text);
    }
    for (const auto& n : axis.notes) {
        const float w = text_size(small, n.text).x;
        text_at(list, small, {place(x_of(n.at), w, false), cy - half - small.size - 5.0f}, text_colour(n.tone, false), n.text);
    }
    const Face plain = face(context, "");
    for (const auto& f : axis.flags) {
        const ImU32 col = tone_colour(f.tone);
        const float x = std::floor(x_of(f.at));
        if (f.above) {
            list->AddLine({x, cy - half - small.size - 5.0f}, {x, cy + half + 5.0f}, col, 2.0f);
            const float w = text_size(small, f.text).x;
            text_at(list, small, {place(x + 5.0f, w, false), cy - half - small.size - 6.0f}, col, f.text);
        } else {
            list->AddLine({x, cy - half - 6.0f}, {x, text_y - 2.0f}, col, 2.0f);
            const float w = text_size(plain, f.text).x;
            // The one at the far end ends at its line, the others start at theirs.
            const float left = x + w > p.x + width ? x - w : x;
            text_at(list, plain, {std::max(p.x, left), text_y}, col, f.text);
        }
    }
    for (const auto& m : axis.marks) number_mark(list, std::floor(x_of(m.at)), cy, m.number, 10.0f, tone_colour(m.tone));
    const float bottom = below ? text_y + std::max(small.size, plain.size) + 4.0f : cy + half + 10.0f;
    ImGui::Dummy({width, bottom - p.y});
}

// ---------------------------------------------------------------- phase_bar

struct Phase {
    std::string text;
    std::string brief; // shown when the text does not fit
    float weight = 1.0f;
    Tone tone = Tone::neutral;
};
struct PhaseBar {
    std::string label;
    std::string total;
    std::string note;
    std::vector<Phase> parts;
};

void read_phases(const Value& o, PhaseBar& bar) {
    bar.label = text_of(o, "label");
    bar.total = text_of(o, "total");
    bar.note = text_of(o, "note");
    for (const auto& v : list_of(o, "parts"))
        if (v.is_object()) bar.parts.push_back({text_of(v, "text"), text_of(v, "short"), std::max(0.0f, real_of(v, "weight", 1.0f)), tone_of(v, Tone::neutral)});
}

void phase_bar_block(Block& b, Context& context) {
    const PhaseBar& bar = model_of<PhaseBar>(b, read_phases);
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const Face small = face(context, "small");
    const Face plain = face(context, "");
    const Face bold = face(context, "bold");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = std::max(200.0f, ImGui::GetContentRegionAvail().x);
    const float h = 22.0f;
    const float label_w = bar.label.empty() ? 0.0f : text_size(plain, bar.label).x + 14.0f;
    const float total_w = bar.total.empty() ? 0.0f : text_size(bold, bar.total).x + 14.0f;
    const float x0 = p.x + label_w;
    const float x1 = p.x + width - total_w;
    if (!bar.label.empty()) text_at(list, plain, {p.x, p.y + (h - plain.size) / 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled), bar.label);
    if (!bar.total.empty())
        text_at(list, bold, {p.x + width - text_size(bold, bar.total).x, p.y + (h - bold.size) / 2}, ImGui::GetColorU32(ImGuiCol_Text), bar.total);
    float sum = 0.0f;
    for (const auto& part : bar.parts) sum += part.weight;
    float x = x0;
    for (const auto& part : bar.parts) {
        const float w = sum > 0.0f ? (x1 - x0) * part.weight / sum : 0.0f;
        const ImU32 col = tone_colour(part.tone);
        const ImVec2 a{std::floor(x) + 1.0f, p.y};
        const ImVec2 c{std::floor(x + w) - 1.0f, p.y + h};
        if (c.x > a.x) {
            list->AddRectFilled(a, c, diagram::mix(col, window, 0.55f), 2.0f);
            list->AddRect(a, c, col, 2.0f);
            const std::string& shown = text_size(small, part.text).x <= c.x - a.x - 10.0f ? part.text : part.brief;
            list->PushClipRect(a, c, true);
            centred(list, small, {(a.x + c.x) / 2, p.y + h / 2}, IM_COL32(236, 238, 242, 255), shown);
            list->PopClipRect();
        }
        x += w;
    }
    float bottom = h;
    if (!bar.note.empty()) {
        text_at(list, small, {x0, p.y + h + 4.0f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), bar.note, std::max(60.0f, x1 - x0));
        bottom += 4.0f + text_size(small, bar.note, std::max(60.0f, x1 - x0)).y;
    }
    ImGui::Dummy({width, bottom});
}

// ---------------------------------------------------------------- stacked_bars

struct StackedBar {
    std::string label;
    std::vector<float> values;
    bool selected = false;
    std::string note;
};
struct StackedBars {
    std::vector<Tone> series; // bottom to top
    std::vector<StackedBar> bars;
};

void read_bars(const Value& o, StackedBars& chart) {
    for (const auto& v : list_of(o, "series")) chart.series.push_back(v.is_string() ? tone_from(v.string) : Tone::neutral);
    for (const auto& v : list_of(o, "bars")) {
        if (!v.is_object()) continue;
        StackedBar bar;
        bar.label = text_of(v, "label");
        for (const auto& n : list_of(v, "values")) bar.values.push_back(n.is_number() ? std::max(0.0f, static_cast<float>(n.number)) : 0.0f);
        bar.selected = flag_of(v, "selected");
        bar.note = text_of(v, "note");
        chart.bars.push_back(std::move(bar));
    }
}

void stacked_bars_block(Block& b, Context& context) {
    const StackedBars& chart = model_of<StackedBars>(b, read_bars);
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const Face small = face(context, "small");
    const Face plain = face(context, "");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = std::max(200.0f, ImGui::GetContentRegionAvail().x);
    float height = 180.0f;
    if (b.height > 0.0f) height = b.height;
    else if (b.height < 0.0f) height = std::max(90.0f, ImGui::GetContentRegionAvail().y + b.height);
    if (chart.bars.empty()) {
        ImGui::Dummy({width, height});
        return;
    }
    float most = 1.0f;
    for (const auto& bar : chart.bars) {
        float sum = 0.0f;
        for (const float v : bar.values) sum += v;
        most = std::max(most, sum);
    }
    // Under the bars their names; over them the sums, and over a chosen one its note.
    const float base = p.y + height - plain.size - 8.0f;
    const float top = p.y + small.size + plain.size + 14.0f;
    const float scale = std::max(0.0f, base - top) / most;
    const float left = p.x + 40.0f;
    const float slot = (width - 60.0f) / static_cast<float>(chart.bars.size());
    list->AddLine({p.x + 30.0f, base}, {p.x + width - 10.0f, base}, ImGui::GetColorU32(ImGuiCol_Border));
    for (std::size_t i = 0; i < chart.bars.size(); ++i) {
        const auto& bar = chart.bars[i];
        const float bx0 = std::floor(left + static_cast<float>(i) * slot + slot * 0.18f);
        const float bx1 = std::floor(left + static_cast<float>(i + 1) * slot - slot * 0.18f);
        float y = base;
        float sum = 0.0f;
        for (std::size_t k = 0; k < bar.values.size(); ++k) {
            const float hk = bar.values[k] * scale;
            const Tone tone = k < chart.series.size() ? chart.series[k] : Tone::neutral;
            if (hk > 0.0f) list->AddRectFilled({bx0, y - hk}, {bx1, y}, diagram::mix(tone_colour(tone), window, 0.35f));
            y -= hk;
            sum += bar.values[k];
        }
        const float cx = (bx0 + bx1) / 2;
        const auto whole = static_cast<long long>(std::llround(sum));
        const std::string total = std::to_string(whole);
        const ImVec2 ts = text_size(small, total);
        text_at(list, small, {cx - ts.x / 2, y - ts.y - 4.0f}, ImGui::GetColorU32(ImGuiCol_Text), total);
        const ImVec2 ls = text_size(plain, bar.label);
        text_at(list, plain, {cx - ls.x / 2, base + 4.0f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), bar.label);
        if (bar.selected) {
            const ImU32 col = diagram::colour("selected");
            list->AddRect({bx0 - 4.0f, y - ts.y - 8.0f}, {bx1 + 4.0f, base + 2.0f}, col, 3.0f, 0, 2.0f);
            if (!bar.note.empty()) {
                const ImVec2 ns = text_size(plain, bar.note);
                const float nx = std::clamp(cx - ns.x / 2, p.x, std::max(p.x, p.x + width - ns.x));
                text_at(list, plain, {nx, y - ts.y - 12.0f - ns.y}, col, bar.note);
            }
        }
    }
    ImGui::Dummy({width, height});
}

// ---------------------------------------------------------------- rounds

struct RoundsRow {
    std::string name;
    std::vector<std::string> rounds;
    std::string result;
};
struct Rounds {
    std::string total;
    float cell = 44.0f;
    float lead = 60.0f;
    std::vector<RoundsRow> rows;
};

void read_rounds(const Value& o, Rounds& rounds) {
    rounds.total = text_of(o, "total");
    rounds.cell = std::max(20.0f, real_of(o, "cell", 44.0f));
    rounds.lead = std::max(20.0f, real_of(o, "lead", 60.0f));
    for (const auto& v : list_of(o, "rows"))
        if (v.is_object()) rounds.rows.push_back({text_of(v, "name"), letters_of(text_of(v, "rounds")), text_of(v, "result")});
}

// A lens's letter as its aspect's tone: Ж yellow, К red, З green.
Tone aspect_tone(const std::string_view letter) {
    if (letter == "Ж") return Tone::warn;
    if (letter == "К") return Tone::error;
    if (letter == "З") return Tone::ok;
    return Tone::neutral;
}

void rounds_block(Block& b, Context& context) {
    const Rounds& rounds = model_of<Rounds>(b, read_rounds);
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const Face small = face(context, "small");
    const Face bold = face(context, "bold");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    std::size_t count = 0;
    for (const auto& row : rounds.rows) count = std::max(count, row.rounds.size());
    const float grid = p.x + rounds.lead;
    const float result_x = grid + static_cast<float>(count) * rounds.cell + 10.0f;
    const float result_w = 48.0f;
    for (std::size_t k = 0; k < count; ++k)
        centred(list, small, {grid + (static_cast<float>(k) + 0.5f) * rounds.cell, p.y + 8.0f}, dim, std::to_string(k + 1));
    if (!rounds.total.empty()) centred(list, small, {result_x + result_w / 2, p.y + 8.0f}, dim, rounds.total);
    float y = p.y + 18.0f;
    for (const auto& row : rounds.rows) {
        text_at(list, bold, {p.x, y + (20.0f - bold.size) / 2}, ImGui::GetColorU32(ImGuiCol_Text), row.name);
        for (std::size_t k = 0; k < row.rounds.size(); ++k) {
            const ImU32 col = tone_colour(aspect_tone(row.rounds[k]));
            const ImVec2 a{grid + static_cast<float>(k) * rounds.cell + 3.0f, y};
            const ImVec2 c{grid + static_cast<float>(k + 1) * rounds.cell - 3.0f, y + 20.0f};
            list->AddRectFilled(a, c, diagram::mix(col, window, 0.7f), 2.0f);
            list->AddRect(a, c, col, 2.0f);
            centred(list, small, {(a.x + c.x) / 2, y + 10.0f}, IM_COL32(240, 240, 240, 255), row.rounds[k]);
        }
        if (!row.result.empty()) {
            const ImU32 col = tone_colour(aspect_tone(row.result));
            list->AddRectFilled({result_x, y}, {result_x + result_w, y + 20.0f}, diagram::mix(col, window, 0.5f), 2.0f);
            list->AddRect({result_x, y}, {result_x + result_w, y + 20.0f}, col, 2.0f);
            centred(list, bold, {result_x + result_w / 2, y + 10.0f}, IM_COL32_WHITE, row.result);
        }
        y += 24.0f;
    }
    ImGui::Dummy({result_x + result_w - p.x, y - p.y});
}

} // namespace

void register_auto_blocks() {
    register_block("time_axis", time_axis_block);
    register_block("phase_bar", phase_bar_block);
    register_block("stacked_bars", stacked_bars_block);
    register_block("rounds", rounds_block);
}

} // namespace openrts::dispatch
