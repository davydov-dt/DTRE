// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "game_menu.hpp"
#include <openrts/core/file_time.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <system_error>
#include <utility>

#include "viewer_state.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <cfloat>
#include <cmath>
#include <functional>

#include <imgui.h>

#include <openrts/audio/audio_engine.hpp>

#include "discord_status.hpp"
#include "graphics_quality.hpp"
#include "key_layout.hpp"
#include "menu_style.hpp"
#include "sound_mixer.hpp"
#include "tape_handin.hpp"
#include "ui_fonts.hpp"
#include "ui_text.hpp"
#include "viewer_scene.hpp"
#include "thunder_view.hpp"
#include "weather_cycle.hpp"
#endif

namespace openrts::viewer {

namespace {

std::optional<bool> menu_pauses_value;

} // namespace

bool menu_pauses() {
    if (!menu_pauses_value) menu_pauses_value = remembered("menu_pauses").value_or("1") != "0";
    return *menu_pauses_value;
}

void set_menu_pauses(const bool on) {
    menu_pauses_value = on;
    remember("menu_pauses", on ? "1" : "0");
}

std::optional<GameMenuPage> parse_game_menu_page(const std::string_view name) {
    constexpr std::pair<std::string_view, GameMenuPage> pages[] = {
        {"main", GameMenuPage::main},         {"saves", GameMenuPage::saves},   {"graphics", GameMenuPage::graphics},
        {"screen", GameMenuPage::screen},     {"sound", GameMenuPage::sound},   {"game", GameMenuPage::game},
        {"brakes", GameMenuPage::brakes},     {"controls", GameMenuPage::controls}, {"exit", GameMenuPage::exit}, {"environment", GameMenuPage::environment},
    };
    for (const auto& [key, page] : pages) {
        if (key == name) return page;
    }
    return std::nullopt;
}

std::optional<GameMenuPage>& capture_game_menu() {
    static std::optional<GameMenuPage> page;
    return page;
}

void open_game_menu(GameMenuState& state) {
    state.open = true;
    state.page = GameMenuPage::main;
}

void game_menu_escape(GameMenuState& state) {
    if (state.page == GameMenuPage::main) {
        state.open = false;
    } else {
        state.page = GameMenuPage::main;
    }
}

#ifdef OPENRTS_HAS_IMGUI

namespace {

constexpr ImVec4 rgb(const int r, const int g, const int b) {
    return {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, 1.0f};
}

// Use the DTRE home screen's dark cards, hairline borders and white accents.
constexpr ImVec4 selected = rgb(46, 49, 56), selected_hovered = rgb(57, 60, 67), selected_active = rgb(63, 66, 73);
constexpr ImVec4 plain = rgb(30, 32, 38), plain_hovered = rgb(41, 43, 49), plain_active = rgb(50, 52, 58);
constexpr ImVec4 dim = rgb(158, 164, 176), bright = rgb(245, 247, 250), warn = rgb(255, 112, 100), amber = rgb(232, 172, 92);
constexpr ImVec4 accent = rgb(245, 247, 250), track_bg = rgb(53, 56, 63);
constexpr ImVec4 menu_bg = rgb(10, 12, 16), row_bg = rgb(23, 24, 28), row_focus = rgb(39, 42, 48);
constexpr ImVec4 tile_bg = rgb(23, 24, 28), tile_hovered = rgb(30, 32, 38), chosen_bg = rgb(43, 45, 50);
constexpr ImVec4 card_border{1.0f, 1.0f, 1.0f, 0.12f};
constexpr ImVec4 clear{0.0f, 0.0f, 0.0f, 0.0f};

[[nodiscard]] ImU32 colour(const ImVec4& c) { return ImGui::GetColorU32(c); }

void push_buttons(const ImVec4& base, const ImVec4& hovered, const ImVec4& active) {
    ImGui::PushStyleColor(ImGuiCol_Button, base);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
}

void dim_text(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, dim);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

ImFont* large_or_default() { return ui::button_font() ? ui::button_font() : large_font() ? large_font() : ImGui::GetFont(); }

float font_size(ImFont* font) { return font == ImGui::GetFont() ? ImGui::GetFontSize() : font->FontSize; }

void large_text(const char* text, const ImVec4& tint = bright) {
    ImFont* font = ui::heading_font() ? ui::heading_font() : large_font();
    if (font) ImGui::PushFont(font);
    ImGui::TextColored(tint, "%s", text);
    if (font) ImGui::PopFont();
}

// The middle of a font's capitals below its line's top. The fonts' boxes
// differ (Segoe UI's capitals sit lower in theirs than Consolas's), so text
// of two fonts on one row is put by its capitals' middle, not by its box.
float caps_middle(ImFont* font, const float size) {
    const ImFontGlyph* glyph = font->FindGlyph(static_cast<ImWchar>(u'Н'));
    if (glyph == nullptr || glyph->Y1 <= glyph->Y0) return size * 0.5f;
    return (glyph->Y0 + glyph->Y1) * 0.5f * size / font->FontSize;
}

// `text` with its capitals' middle at `at.y`.
void text_on_middle(ImDrawList* list, ImFont* font, const ImVec2 at, const ImU32 tint, const char* text, const float wrap = 0.0f) {
    const float size = font_size(font);
    list->AddText(font, size, {std::round(at.x), std::round(at.y - caps_middle(font, size))}, tint, text, nullptr, wrap);
}

// Text in `font` right after a framed widget on its line, its capitals on
// the middle of the widget's text.
void text_beside_frame(ImFont* font, const char* text, const ImVec4& tint) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float middle = at.y + ImGui::GetStyle().FramePadding.y + caps_middle(ImGui::GetFont(), ImGui::GetFontSize());
    text_on_middle(ImGui::GetWindowDrawList(), font, {at.x, middle}, colour(tint), text);
    ImGui::Dummy({font->CalcTextSizeA(font_size(font), FLT_MAX, 0.0f, text).x, ImGui::GetFrameHeight()});
}

// Choices side by side, the selected one highlighted: the one clicked, else -1.
int choices(const char* id, const std::vector<std::string>& labels, const int chosen) {
    int clicked = -1;
    ImGui::PushID(id);
    for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 2.0f);
        if (i == chosen) {
            push_buttons(selected, selected_hovered, selected_active);
        } else {
            push_buttons(plain, plain_hovered, plain_active);
        }
        ImGui::PushID(i);
        if (ImGui::Button(labels[static_cast<std::size_t>(i)].c_str())) clicked = i;
        ImGui::PopID();
        ImGui::PopStyleColor(3);
    }
    ImGui::PopID();
    return clicked;
}

enum class Item { normal, primary, quiet, danger };

// A wide button: its text large at the left, a hint dim at the right.
bool menu_item(const char* text, const char* hint, const float width, const Item kind = Item::normal, const float height = 46.0f) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(text, {width, height});
    const bool hovered = ImGui::IsItemHovered();
    ImVec4 back = kind == Item::quiet ? rgb(24, 28, 34) : tile_bg;
    if (kind == Item::primary) back = hovered ? selected_hovered : selected;
    else if (hovered) back = tile_hovered;
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + width, at.y + height}, colour(back), 12.0f);
    list->AddRect(at, {at.x + width, at.y + height}, colour(card_border), 12.0f);
    ImFont* font = height >= 40.0f ? large_or_default() : ImGui::GetFont();
    const ImVec4 tint = kind == Item::danger ? warn : kind == Item::quiet ? rgb(200, 205, 212) : bright;
    const float middle = at.y + height * 0.5f;
    text_on_middle(list, font, {at.x + 16.0f, middle}, colour(tint), text);
    if (hint && *hint) {
        const float hint_width = ImGui::CalcTextSize(hint).x;
        text_on_middle(list, ImGui::GetFont(), {at.x + width - 16.0f - hint_width, middle}, colour(kind == Item::primary ? bright : dim),
                       hint);
    }
    return clicked;
}

// "< Back" and the page's title.
bool back_header(const char* title) {
    push_buttons(plain, plain_hovered, plain_active);
    const std::string back = std::string("< ") + tr("Back");
    const bool clicked = ImGui::Button(back.c_str());
    ImGui::PopStyleColor(3);
    ImGui::SameLine(0.0f, 18.0f);
    text_beside_frame(large_or_default(), title, bright);
    ImGui::Spacing();
    return clicked;
}

// A setting's level between two arrows, its name in the middle (a click
// on it: the next level, round).
bool arrows(int& level, const std::vector<std::string>& names) {
    const int count = static_cast<int>(names.size());
    level = std::clamp(level, 0, (std::max)(0, count - 1));
    bool touched = false;
    const float h = ImGui::GetFrameHeight();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Button, clear);
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    ImGui::BeginDisabled(level <= 0);
    if (ImGui::ArrowButton("##less", ImGuiDir_Left)) {
        --level;
        touched = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 0.0f);
    const float middle = (std::max)(width - 2.0f * h, 1.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##name", {middle, h}) && count > 1) {
        level = (level + 1) % count;
        touched = true;
    }
    if (count > 0) {
        const char* text = names[static_cast<std::size_t>(level)].c_str();
        const ImVec2 size = ImGui::CalcTextSize(text);
        ImGui::GetWindowDrawList()->AddText({std::floor(at.x + (middle - size.x) * 0.5f), std::floor(at.y + (h - size.y) * 0.5f)},
                                            colour(ImGui::IsItemHovered() ? rgb(255, 255, 255) : bright), text);
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::BeginDisabled(level >= count - 1);
    if (ImGui::ArrowButton("##more", ImGuiDir_Right)) {
        ++level;
        touched = true;
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor(2);
    return touched;
}

float snapped(const float value, const float from, const float to, const float step) {
    const float steps = std::round((value - from) / step);
    return std::clamp(from + steps * step, from, to);
}

// A value between arrows: a bar to drag, its knob and the number.
bool slider(float& value, const float from, const float to, const float step, const char* text) {
    bool touched = false;
    const float h = ImGui::GetFrameHeight();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Button, clear);
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    ImGui::BeginDisabled(value <= from);
    if (ImGui::ArrowButton("##less", ImGuiDir_Left)) {
        value = snapped(value - step, from, to, step);
        touched = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 0.0f);
    const float middle = (std::max)(width - 2.0f * h, 1.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##bar", {middle, h});
    constexpr float number = 74.0f;
    const float x0 = at.x + 10.0f;
    const float bar = (std::max)(middle - number - 20.0f, 10.0f);
    if (ImGui::IsItemActive()) {
        const float part = std::clamp((ImGui::GetIO().MousePos.x - x0) / bar, 0.0f, 1.0f);
        const float wanted = snapped(from + part * (to - from), from, to, step);
        if (wanted != value) {
            value = wanted;
            touched = true;
        }
    }
    auto* list = ImGui::GetWindowDrawList();
    const float y = std::floor(at.y + h * 0.5f);
    const float part = to > from ? std::clamp((value - from) / (to - from), 0.0f, 1.0f) : 0.0f;
    list->AddRectFilled({x0, y - 3.0f}, {x0 + bar, y + 3.0f}, colour(track_bg), 3.0f);
    if (part > 0.0f) list->AddRectFilled({x0, y - 3.0f}, {x0 + bar * part, y + 3.0f}, colour(accent), 3.0f);
    list->AddCircleFilled({x0 + bar * part, y}, 6.5f, colour(bright));
    const ImVec2 size = ImGui::CalcTextSize(text);
    list->AddText({std::floor(at.x + middle - 4.0f - size.x), std::floor(at.y + (h - size.y) * 0.5f)}, colour(bright), text);
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::BeginDisabled(value >= to);
    if (ImGui::ArrowButton("##more", ImGuiDir_Right)) {
        value = snapped(value + step, from, to, step);
        touched = true;
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor(2);
    return touched;
}

// A row of a settings page: its levels between arrows, or (none) a value
// on a bar. `about`: a sentence a level, or one for all.
struct Row {
    std::string label;
    std::vector<std::string> levels;
    int level = 0;
    float value = 0.0f, from = 0.0f, to = 100.0f, step = 5.0f;
    std::string format = "%.0f %%";
    std::vector<std::string> about;
    std::string note;  // amber under the about (a restart, the renderer)
    std::string group; // a heading over the row
    bool greyed = false; // works not now (its label dim), still set
    bool locked = false; // cannot be changed here
    std::function<void(const Row&)> apply;
    std::function<std::string(const Row&)> text; // the value's own text (a time as 14:30), else `format`
};

std::string value_text(const Row& row) {
    if (row.text) return row.text(row);
    if (!row.levels.empty()) return row.levels[static_cast<std::size_t>(std::clamp(row.level, 0, static_cast<int>(row.levels.size()) - 1))];
    char text[64];
    std::snprintf(text, sizeof text, row.format.c_str(), row.value);
    return text;
}

Row on_off(std::string label, const bool on, std::vector<std::string> about, std::function<void(const Row&)> apply) {
    Row row;
    row.label = std::move(label);
    row.levels = {tr("Off"), tr("On")};
    row.level = on ? 1 : 0;
    row.about = std::move(about);
    row.apply = std::move(apply);
    return row;
}

Row value_row(std::string label, const float value, const float from, const float to, const float step, std::string format, std::string about,
              std::function<void(const Row&)> apply) {
    Row row;
    row.label = std::move(label);
    row.value = value;
    row.from = from;
    row.to = to;
    row.step = step;
    row.format = std::move(format);
    row.about = {std::move(about)};
    row.apply = std::move(apply);
    return row;
}

// What the row shown does, in a box under the rows.
void about_box(const Row& row, const float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, tile_bg);
    ImGui::PushStyleColor(ImGuiCol_Border, card_border);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14.0f, 10.0f});
    ImGui::BeginChild("##about", {0.0f, height}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImFont* bold = ui::bold_text_font() ? ui::bold_text_font() : bold_font();
    if (bold) ImGui::PushFont(bold);
    ImGui::TextWrapped("%s: %s", row.label.c_str(), value_text(row).c_str());
    if (bold) ImGui::PopFont();
    if (!row.about.empty()) {
        const std::size_t which = row.about.size() > 1 ? static_cast<std::size_t>(std::clamp(row.level, 0, static_cast<int>(row.about.size()) - 1)) : 0;
        dim_text(row.about[which]);
    }
    if (!row.note.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, amber);
        ImGui::TextWrapped("%s", row.note.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

constexpr float about_height = 96.0f;
constexpr float bottom_height = 36.0f;

// The rows in a scrolling child `height` tall; `after` drawn under them in
// it. The row the box shows: the one under the mouse, else the last touched.
int draw_rows(std::vector<Row>& rows, int& focus, const float height, const std::function<void()>& after = {}) {
    if (rows.empty()) return -1;
    focus = std::clamp(focus, 0, static_cast<int>(rows.size()) - 1);
    int hovered = -1;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, clear);
    ImGui::BeginChild("##rows", {0.0f, (std::max)(height, 60.0f)});
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {10.0f, 4.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, {0.0f, 0.5f});
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, menu_bg);
    ImGui::PushStyleColor(ImGuiCol_Header, clear);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, clear);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, clear);
    const float value_width = (std::min)(330.0f, std::floor(ImGui::GetContentRegionAvail().x * 0.45f));
    if (ImGui::BeginTable("##rows_table", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthFixed, value_width);
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            auto& r = rows[static_cast<std::size_t>(i)];
            if (!r.group.empty()) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Dummy({0.0f, 6.0f});
                ImGui::TextColored(bright, "%s", r.group.c_str());
            }
            ImGui::TableNextRow();
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, colour(i == focus ? row_focus : row_bg));
            ImGui::TableSetColumnIndex(0);
            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_Text, r.greyed || r.locked ? dim : bright);
            if (ImGui::Selectable(r.label.c_str(), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                                  {0.0f, ImGui::GetFrameHeight()}))
                focus = i;
            ImGui::PopStyleColor();
            const ImVec2 row_min = ImGui::GetItemRectMin(), row_max = ImGui::GetItemRectMax();
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginDisabled(r.locked);
            bool touched = false;
            if (r.levels.empty()) {
                const std::string text = value_text(r);
                touched = slider(r.value, r.from, r.to, r.step, text.c_str());
            } else {
                touched = arrows(r.level, r.levels);
            }
            ImGui::EndDisabled();
            if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                ImGui::IsMouseHoveringRect(row_min, {(std::max)(row_max.x, ImGui::GetItemRectMax().x), row_max.y}))
                hovered = i;
            if (touched) {
                focus = i;
                if (r.apply) r.apply(r);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
    if (after) after();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    return hovered >= 0 ? hovered : focus;
}

// The tiles' outline pictures (the players asked for big pictures on the
// tiles, 2026-12-15), drawn with lines: no image files.
enum class Icon { play, save, track, gear, keys, power, sun, train };

void draw_icon(ImDrawList* list, const Icon icon, const ImVec2 c, const float r, const ImU32 col) {
    constexpr float pi = 3.14159265f;
    constexpr float t = 2.5f;
    switch (icon) {
    case Icon::play:
        list->AddTriangle({c.x - r * 0.55f, c.y - r * 0.75f}, {c.x - r * 0.55f, c.y + r * 0.75f}, {c.x + r * 0.8f, c.y}, col, t);
        break;
    case Icon::save: {
        const ImVec2 a{c.x - r * 0.8f, c.y - r * 0.8f}, b{c.x + r * 0.8f, c.y + r * 0.8f};
        list->AddRect(a, b, col, r * 0.15f, 0, t);
        list->AddRect({c.x - r * 0.45f, a.y}, {c.x + r * 0.4f, a.y + r * 0.55f}, col, 0.0f, 0, t);
        list->AddRect({c.x - r * 0.5f, c.y + r * 0.15f}, {c.x + r * 0.5f, b.y}, col, 0.0f, 0, t);
        break;
    }
    case Icon::track: {
        // A main track, a siding joining it by a switch, a signal.
        const float main = c.y + r * 0.45f, siding = c.y - r * 0.3f;
        list->AddLine({c.x - r, main}, {c.x + r, main}, col, t);
        list->AddLine({c.x - r, siding}, {c.x - r * 0.15f, siding}, col, t);
        list->AddLine({c.x - r * 0.15f, siding}, {c.x + r * 0.45f, main}, col, t);
        list->AddLine({c.x + r * 0.75f, main - r * 0.2f}, {c.x + r * 0.75f, c.y - r * 0.45f}, col, t);
        list->AddCircleFilled({c.x + r * 0.75f, c.y - r * 0.62f}, r * 0.2f, col);
        break;
    }
    case Icon::sun:
        list->AddCircle(c, r * 0.4f, col, 0, t);
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * pi / 4.0f;
            list->AddLine({c.x + std::cos(a) * r * 0.62f, c.y + std::sin(a) * r * 0.62f}, {c.x + std::cos(a) * r * 0.95f, c.y + std::sin(a) * r * 0.95f},
                          col, t);
        }
        break;
    case Icon::train: {
        // A locomotive from the side: its body, the cab's window, the wheels, the rail.
        const float top = c.y - r * 0.6f, bottom = c.y + r * 0.3f;
        list->AddRect({c.x - r, top}, {c.x + r, bottom}, col, r * 0.12f, 0, t);
        list->AddRect({c.x + r * 0.35f, top + r * 0.2f}, {c.x + r * 0.75f, top + r * 0.55f}, col, 0.0f, 0, t);
        for (const float x : {-0.55f, 0.55f}) list->AddCircle({c.x + r * x, bottom + r * 0.27f}, r * 0.22f, col, 0, t);
        list->AddLine({c.x - r * 1.1f, bottom + r * 0.55f}, {c.x + r * 1.1f, bottom + r * 0.55f}, col, t);
        break;
    }
    case Icon::gear:
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * pi / 4.0f;
            list->AddLine({c.x + std::cos(a) * r * 0.6f, c.y + std::sin(a) * r * 0.6f}, {c.x + std::cos(a) * r * 0.95f, c.y + std::sin(a) * r * 0.95f},
                          col, r * 0.3f);
        }
        list->AddCircle(c, r * 0.62f, col, 32, t);
        list->AddCircle(c, r * 0.25f, col, 24, t);
        break;
    case Icon::keys: {
        const ImVec2 a{c.x - r, c.y - r * 0.62f}, b{c.x + r, c.y + r * 0.62f};
        list->AddRect(a, b, col, r * 0.15f, 0, t);
        for (int row = 0; row < 2; ++row) {
            for (int k = 0; k < 5; ++k) {
                const ImVec2 key{a.x + r * 0.24f + static_cast<float>(k) * r * 0.33f, a.y + r * 0.24f + static_cast<float>(row) * r * 0.33f};
                list->AddRectFilled(key, {key.x + r * 0.2f, key.y + r * 0.2f}, col, 1.0f);
            }
        }
        list->AddLine({c.x - r * 0.5f, b.y - r * 0.3f}, {c.x + r * 0.5f, b.y - r * 0.3f}, col, t);
        break;
    }
    case Icon::power:
        list->PathArcTo(c, r * 0.75f, -pi * 0.5f + 0.65f, pi * 1.5f - 0.65f, 32);
        list->PathStroke(col, 0, t);
        list->AddLine({c.x, c.y - r * 0.95f}, {c.x, c.y - r * 0.1f}, col, t);
        break;
    }
}

bool tile(const char* title, const char* what, const char* hint, const ImVec2 size, const bool primary, const Icon icon,
          const bool greyed = false) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(title, size) && !greyed;
    const bool hovered = ImGui::IsItemHovered() && !greyed;
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + size.x, at.y + size.y}, colour(primary ? (hovered ? selected_hovered : selected) : hovered ? tile_hovered : tile_bg),
                        22.0f);
    list->AddRect(at, {at.x + size.x, at.y + size.y}, colour(card_border), 22.0f);
    ImFont* font = large_or_default();
    const float size_large = font_size(font);
    const ImVec4 title_tint = greyed ? dim : bright;
    const ImVec4 what_tint = primary ? bright : dim;
    draw_icon(list, icon, {at.x + 42.0f, at.y + 42.0f}, 22.0f, colour(greyed ? dim : bright));
    const float title_y = at.y + 80.0f;
    list->AddText(font, size_large, {at.x + 18.0f, title_y}, colour(title_tint), title);
    list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {at.x + 18.0f, title_y + 8.0f + size_large}, colour(what_tint), what, nullptr,
                  size.x - 36.0f);
    if (hint && *hint) {
        const ImVec2 hint_size = ImGui::CalcTextSize(hint);
        list->AddText({at.x + size.x - 18.0f - hint_size.x, at.y + size.y - 14.0f - hint_size.y}, colour(what_tint), hint);
    }
    return clicked;
}

// Big tabs of a window's sections: the one clicked, else -1.
int section_tabs(const std::vector<std::string>& names, const int chosen) {
    int clicked = -1;
    ImFont* font = large_or_default();
    const float size = font_size(font);
    auto* list = ImGui::GetWindowDrawList();
    for (int i = 0; i < static_cast<int>(names.size()); ++i) {
        const char* name = names[static_cast<std::size_t>(i)].c_str();
        const ImVec2 text = font->CalcTextSizeA(size, FLT_MAX, 0.0f, name);
        const ImVec2 box{std::floor(text.x + 36.0f), 42.0f};
        // Onto the next line where the window ends (a narrow window).
        if (i > 0) {
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::GetCursorPosX() + box.x > ImGui::GetWindowContentRegionMax().x) ImGui::NewLine();
        }
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##section", box)) clicked = i;
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = i == chosen;
        list->AddRectFilled(at, {at.x + box.x, at.y + box.y}, colour(on ? chosen_bg : hovered ? tile_hovered : tile_bg), 10.0f);
        if (on) list->AddRect(at, {at.x + box.x, at.y + box.y}, colour(card_border), 10.0f);
        text_on_middle(list, font, {at.x + 18.0f, at.y + box.y * 0.5f}, colour(on ? bright : rgb(200, 205, 212)), name);
    }
    return clicked;
}

// Keys as keycaps: "Home / End" is [Home] / [End].
void keycaps(const std::string& text) {
    std::string_view rest(text);
    auto* list = ImGui::GetWindowDrawList();
    const float h = ImGui::GetFrameHeight();
    bool first = true;
    while (!rest.empty()) {
        const auto cut = rest.find(" / ");
        const std::string key(rest.substr(0, cut));
        rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 3);
        if (!first) {
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(dim, "/");
            ImGui::SameLine(0.0f, 6.0f);
        }
        first = false;
        const ImVec2 size = ImGui::CalcTextSize(key.c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 box{std::floor(size.x + 18.0f), h};
        ImGui::Dummy(box);
        list->AddRectFilled(at, {at.x + box.x, at.y + box.y}, colour(chosen_bg), 8.0f);
        list->AddRect(at, {at.x + box.x, at.y + box.y}, colour(card_border), 8.0f);
        list->AddText({at.x + 9.0f, std::floor(at.y + (h - size.y) * 0.5f)}, colour(bright), key.c_str());
    }
}

// One button in the middle of the window's bottom.
bool bottom_button(const char* text) {
    constexpr float width = 170.0f;
    const float y = ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y - bottom_height;
    ImGui::SetCursorPosY((std::max)(ImGui::GetCursorPosY(), y));
    ImGui::SetCursorPosX(std::floor((ImGui::GetWindowWidth() - width) * 0.5f));
    push_buttons(selected, selected_hovered, selected_active);
    const bool clicked = ImGui::Button(text, {width, bottom_height});
    ImGui::PopStyleColor(3);
    return clicked;
}

// The height left above the about box and the bottom button.
float rows_height() {
    const auto& style = ImGui::GetStyle();
    return ImGui::GetContentRegionAvail().y - about_height - bottom_height - 3.0f * style.ItemSpacing.y;
}

std::string local_time_text(const std::time_t when, const bool with_day) {
    std::tm at{};
    std::tm today{};
    const std::time_t now = std::time(nullptr);
#ifdef _WIN32
    localtime_s(&at, &when);
    localtime_s(&today, &now);
#else
    localtime_r(&when, &at);
    localtime_r(&now, &today);
#endif
    if (!with_day) {
        char text[16];
        std::snprintf(text, sizeof text, "%02d:%02d", at.tm_hour, at.tm_min);
        return text;
    }
    std::tm yesterday = today;
    yesterday.tm_mday -= 1;
    const std::time_t yesterday_time = std::mktime(&yesterday);
    std::tm day_before{};
#ifdef _WIN32
    localtime_s(&day_before, &yesterday_time);
#else
    localtime_r(&yesterday_time, &day_before);
#endif
    const auto same_day = [&](const std::tm& a) { return a.tm_year == at.tm_year && a.tm_yday == at.tm_yday; };
    if (same_day(today)) return trf("today, %02d:%02d", at.tm_hour, at.tm_min);
    if (same_day(day_before)) return trf("yesterday, %02d:%02d", at.tm_hour, at.tm_min);
    char text[32];
    std::snprintf(text, sizeof text, "%02d.%02d.%04d, %02d:%02d", at.tm_mday, at.tm_mon + 1, at.tm_year + 1900, at.tm_hour, at.tm_min);
    return text;
}

// A file name written in UTF-8.
std::filesystem::path utf8_name(const std::string& name) {
    return std::filesystem::path(std::u8string(name.begin(), name.end()));
}

std::string file_time_text(const std::filesystem::path& file) {
    std::error_code error;
    const auto written = std::filesystem::last_write_time(file, error);
    if (error) return {};
    const auto system = core::file_time_to_system(written);
    return local_time_text(std::chrono::system_clock::to_time_t(system), true);
}

// --- the pages ---------------------------------------------------------------

constexpr auto window_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;

void draw_main(GameMenuState& state, const ViewerScene& scene, const GameMenuFrame& frame, GameMenuResult& result) {
    large_text(frame.pauses ? tr("Pause") : tr("Menu"));
    if (const auto presence = scene.presence()) {
        std::string where = presence->details;
        if (!presence->state.empty()) where += (where.empty() ? "" : " · ") + presence->state;
        if (!where.empty()) dim_text(where);
    }
    ImGui::Spacing();
    ImGui::Spacing();
    // Four in a row (2026-12-18: the environment and the train got tiles of
    // their own; the train's was a button under them).
    constexpr float gap = 14.0f;
    const float w = std::floor((ImGui::GetContentRegionAvail().x - 3.0f * gap) / 4.0f);
    const ImVec2 size{w, 188.0f};
    const bool can_save = !scene.saves_folder().empty() || scene.networked();
    if (tile(tr("Continue"), tr("back to the game"), "Esc", size, true, Icon::play)) state.open = false;
    ImGui::SameLine(0.0f, gap);
    if (tile(tr("Saves"), scene.networked() ? tr("save your train") : tr("save the game or load another"), tr("F2: quick"), size, false, Icon::save,
             !can_save)) {
        state.page = GameMenuPage::saves;
        state.saves_read = false;
    }
    ImGui::SameLine(0.0f, gap);
    if (tile(tr("Track map"), tr("switches, signals, trains on the line"), "Ctrl+Alt+F7", size, false, Icon::track, !scene.has_track_control())) {
        result.track_control = true;
        state.open = false;
    }
    ImGui::SameLine(0.0f, gap);
    if (tile(tr("Environment"), tr("time of day, weather, season"), "", size, false, Icon::sun)) state.page = GameMenuPage::environment;
    ImGui::Dummy({0.0f, gap - ImGui::GetStyle().ItemSpacing.y});
    if (tile(tr("Settings"), tr("graphics, screen, sound, game, brakes"), "", size, false, Icon::gear)) state.page = GameMenuPage::graphics;
    ImGui::SameLine(0.0f, gap);
    if (tile(tr("Controls"), tr("every key of the cab and the camera"), "", size, false, Icon::keys)) state.page = GameMenuPage::controls;
    ImGui::SameLine(0.0f, gap);
    // The driven train's own window (the САВПЭ timetable maker, the tail's
    // check, the brakes' state, ...): the old panel's Train tab, which the
    // tiles hid (testers 2026-12-17).
    if (tile(tr("Train"), tr("the timetable, the tail's check, the brakes"), "", size, false, Icon::train, !scene.has_train_panel())) {
        result.train_panel = true;
        state.open = false;
    }
    ImGui::SameLine(0.0f, gap);
    if (tile(tr("Exit"), tr("to the main menu or out of the game"), "", size, false, Icon::power)) state.page = GameMenuPage::exit;
    ImGui::Spacing();
    if (!frame.status.empty()) dim_text(frame.status);
    ImGui::Spacing();
    push_buttons(clear, plain_hovered, plain_active);
    ImGui::PushStyleColor(ImGuiCol_Text, dim);
    if (ImGui::Button(tr("The full panel (Shift+Esc)"))) {
        result.panel = true;
        state.open = false;
    }
    ImGui::PopStyleColor(4);
}

void read_saves(GameMenuState& state, const ViewerScene& scene) {
    state.saves.clear();
    const auto folder = scene.saves_folder();
    if (!folder.empty()) {
        for (const auto& name : scene.saved_games()) {
            auto file = folder / utf8_name(name + ".save");
            state.saves.push_back({name, file_time_text(file)});
        }
    }
    if (state.save_name[0] == '\0' && !folder.empty()) {
        // The route and the time: a name ready to save under.
        const auto route = folder.filename().u8string();
        std::tm at{};
        const std::time_t now = std::time(nullptr);
#ifdef _WIN32
        localtime_s(&at, &now);
#else
        localtime_r(&now, &at);
#endif
        char text[96];
        std::snprintf(text, sizeof text, "%s, %02d.%02d.%04d %02d.%02d", reinterpret_cast<const char*>(route.c_str()), at.tm_mday, at.tm_mon + 1,
                      at.tm_year + 1900, at.tm_hour, at.tm_min);
        std::snprintf(state.save_name.data(), state.save_name.size(), "%s", text);
    }
    state.saves_read = true;
}

void draw_saves(GameMenuState& state, const ViewerScene& scene, const GameMenuFrame& frame, GameMenuResult& result) {
    if (back_header(tr("Saves"))) state.page = GameMenuPage::main;
    if (!state.saves_read) read_saves(state, scene);
    const auto folder = scene.saves_folder();
    const float pad = 16.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, tile_bg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad, pad});
    if (scene.networked()) {
        ImGui::BeginChild("##save_now", {0.0f, 0.0f}, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
        large_text(tr("Save your train"));
        push_buttons(selected, selected_hovered, selected_active);
        if (ImGui::Button(tr("Save"), {160.0f, 0.0f})) result.save = tr("quick save");
        ImGui::PopStyleColor(3);
        dim_text(tr("A network game keeps your train only: on the server and here; when you join again it is offered back."));
        ImGui::EndChild();
    } else if (!folder.empty()) {
        ImGui::BeginChild("##save_now", {0.0f, 0.0f}, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
        large_text(tr("Save now"));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 170.0f);
        ImGui::InputTextWithHint("##save_name", tr("The save's name"), state.save_name.data(), state.save_name.size());
        ImGui::SameLine();
        push_buttons(selected, selected_hovered, selected_active);
        ImGui::BeginDisabled(state.save_name[0] == '\0');
        if (ImGui::Button(tr("Save"), {160.0f, 0.0f})) result.save = state.save_name.data();
        ImGui::EndDisabled();
        ImGui::PopStyleColor(3);
        dim_text(tr("F2 in the game: a quick save, without the menu."));
        ImGui::EndChild();
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (!frame.status.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(amber, "%s", frame.status.c_str());
    }
    if (folder.empty()) return;
    ImGui::Spacing();
    large_text(tr("Load a game"));
    if (state.saves.empty()) {
        dim_text(tr("No saves of this route yet."));
        return;
    }
    // The list scrolls; a card each.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, clear);
    ImGui::BeginChild("##saves_list", {0.0f, 0.0f});
    const float width = ImGui::GetContentRegionAvail().x;
    ImFont* font = large_or_default();
    const float size = font_size(font);
    int i = 0;
    for (const auto& save : state.saves) {
        constexpr float height = 58.0f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID(i++);
        auto* list = ImGui::GetWindowDrawList();
        list->AddRectFilled(at, {at.x + width, at.y + height}, colour(tile_bg), 6.0f);
        list->PushClipRect(at, {at.x + width - 150.0f, at.y + height}, true);
        list->AddText(font, size, {at.x + 16.0f, at.y + 7.0f}, colour(bright), save.name.c_str());
        list->AddText({at.x + 16.0f, at.y + 9.0f + size}, colour(dim), save.when.c_str());
        list->PopClipRect();
        ImGui::SetCursorScreenPos({at.x + width - 140.0f, at.y + (height - 34.0f) * 0.5f});
        push_buttons(plain, plain_hovered, plain_active);
        if (ImGui::Button(tr("Load##save"), {124.0f, 34.0f})) {
            result.load = folder / utf8_name(save.name + ".save");
            state.open = false;
        }
        ImGui::PopStyleColor(3);
        ImGui::SetCursorScreenPos({at.x, at.y + height + 6.0f});
        ImGui::Dummy({0.0f, 0.0f});
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

std::vector<Row> graphics_rows(GameMenuFrame& frame, GameMenuResult& result) {
    std::vector<Row> rows;
    auto& g = frame.graphics;
    for (int i = 0; i < quality_row_count; ++i) {
        const auto which = static_cast<QualityRow>(i);
        Row row;
        row.label = tr(quality_row_label(which));
        for (int level = 0; level < quality_level_count(which); ++level) {
            row.levels.emplace_back(tr(quality_level_name(which, level)));
            row.about.emplace_back(tr(quality_level_about(which, level)));
        }
        row.level = quality_level(g, which);
        if (quality_row_new_renderer(which) && !g.experimental) {
            row.greyed = true;
            row.note = tr("Works with openRTS's renderer only.");
        }
        if (which == QualityRow::renderer && !frame.renderer_choice) {
            row.locked = true;
            row.note = tr("Not on OpenGL: choose Vulkan or DirectX 12 (Screen, Graphics API) and restart.");
        }
        if (which == QualityRow::textures) row.note = tr("For the textures loaded from now on.");
        if (which == QualityRow::draw_distance && row.level >= 3) row.note = tr("Beyond 1900 m: from the route's next load.");
        row.apply = [&frame, &result, which](const Row& r) {
            set_quality_level(frame.graphics, which, r.level);
            result.graphics = true;
        };
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<Row> screen_rows(GameMenuFrame& frame, GameMenuResult& result) {
    std::vector<Row> rows;
    auto& s = frame.screen;
    const auto changed = [&result] { result.screen = true; };
    if (!s.window_mode_fixed) {
        Row row;
        row.label = tr("Window mode");
        for (int i = 0; i < window_mode_count; ++i) row.levels.emplace_back(window_mode_name(static_cast<WindowMode>(i)));
        row.about = {tr("An ordinary window: move it and change its size. Alt+Enter: a window / the full screen."),
                     tr("A window without a frame over the whole screen: Alt+Tab is quicker. Alt+Enter: a window / the full screen."),
                     tr("The monitor in the game's own mode. Alt+Enter: a window / the full screen.")};
        row.level = static_cast<int>(s.window_mode);
        row.apply = [&s, changed](const Row& r) {
            s.window_mode = static_cast<WindowMode>(r.level);
            changed();
        };
        rows.push_back(std::move(row));
    }
    {
        Row row = on_off(tr("Vertical sync"), s.vsync,
                         {tr("Frames do not wait for the monitor: quicker, but the picture may tear."),
                          tr("A frame waits for the monitor: no tearing, at most the monitor's rate.")},
                         [&s, changed](const Row& r) {
                             s.vsync = r.level == 1;
                             changed();
                         });
        if (!s.vsync_optional) {
            row.locked = true;
            row.note = tr("Here the video card always waits for the monitor.");
        }
        rows.push_back(std::move(row));
    }
    {
        Row row;
        row.label = tr("Frame limit");
        std::vector<int> limits = {0, 30, 60, 120, 144, 165, 240};
        if (std::find(limits.begin(), limits.end(), s.fps_limit) == limits.end()) {
            limits.push_back(s.fps_limit);
            std::sort(limits.begin() + 1, limits.end());
        }
        for (const int limit : limits) row.levels.push_back(limit == 0 ? std::string(tr("no limit")) : trf("%d frames/s", limit));
        row.level = static_cast<int>(std::find(limits.begin(), limits.end(), s.fps_limit) - limits.begin());
        row.about = {tr("At most so many frames a second: the video card runs cooler. In the background at most 30.")};
        row.apply = [&s, changed, limits](const Row& r) {
            s.fps_limit = limits[static_cast<std::size_t>(r.level)];
            changed();
        };
        rows.push_back(std::move(row));
    }
    {
        Row row;
        row.label = tr("Anti-aliasing (MSAA)");
        row.levels = {tr("Off"), "2x", "4x", "8x"};
        constexpr std::uint32_t counts[] = {1, 2, 4, 8};
        row.level = s.msaa >= 8 ? 3 : s.msaa >= 4 ? 2 : s.msaa >= 2 ? 1 : 0;
        row.about = {tr("Steps on the edges; RTS's glass and thin wires lose their transparency."),
                     tr("Smoother edges. Where the video card has no 2x: 4x."), tr("As in RTS: it draws with 4x."),
                     tr("The smoothest. Where the video card has no 8x: 4x.")};
        if (s.msaa != s.msaa_now) row.note = trf("From the next start (now %ux).", s.msaa_now);
        row.apply = [&s, changed, counts](const Row& r) {
            s.msaa = counts[r.level];
            changed();
        };
        rows.push_back(std::move(row));
    }
    const int smoothing = s.dlss != 0 ? 2 : s.taa ? 1 : 0;
    {
        Row row;
        row.label = tr("Smoothing over it");
        row.levels = {tr("Nothing over it"), "TAA", "NVIDIA DLSS"};
        row.level = smoothing;
        row.about = {tr("MSAA alone."), tr("Wires and leaves do not flicker, the picture softer. Any video card."),
                     tr("No flicker, and sharp. Needs an NVIDIA RTX.")};
        if (!s.temporal_possible) {
            row.locked = true;
            row.note = tr("Works with openRTS's renderer and HDR.");
        } else if (s.dlss != 0 && !s.dlss_error.empty()) {
            row.note = trf("DLSS is not available: %s", s.dlss_error.c_str());
        }
        row.apply = [&s, changed](const Row& r) {
            s.taa = r.level >= 1;
            s.dlss = r.level == 2 ? (std::max)(s.dlss, 1) : 0;
            changed();
        };
        rows.push_back(std::move(row));
    }
    {
        Row row;
        row.label = tr("Render resolution");
        if (smoothing == 2) {
            row.levels = {"100 % (DLAA)", "67 %", "58 %", "50 %", "33 %"};
            row.level = s.dlss - 1;
            row.about = {tr("The frame in the window's full size."),
                         tr("Draws 67 %, fills up to the window: quicker; smooths it itself. Needs an NVIDIA RTX."),
                         tr("Draws 58 %, fills up: quicker still. Needs an NVIDIA RTX."), tr("Draws 50 %: for 4K. Needs an NVIDIA RTX."),
                         tr("Draws 33 %: for 8K or a very weak video card. Needs an NVIDIA RTX.")};
            row.apply = [&s, changed](const Row& r) {
                s.dlss = r.level + 1;
                changed();
            };
        } else if (smoothing == 1) {
            row.levels = {"100 %", "TAAU 77 %", "TAAU 67 %", "TAAU 58 %", "TAAU 50 %"};
            row.level = s.taa_scale;
            row.about = {tr("The frame in the window's full size."), tr("Draws 77 %, fills up to the window. Any video card, softer."),
                         tr("Draws 67 %, fills up. Any video card, softer."), tr("Draws 58 %, fills up. Any video card."),
                         tr("Draws 50 %, fills up. Any video card, much softer.")};
            row.apply = [&s, changed](const Row& r) {
                s.taa_scale = r.level;
                changed();
            };
        } else {
            row.levels = {"100 %"};
            row.about = {tr("Smaller with TAA or DLSS (Smoothing over it).")};
            row.locked = true;
        }
        if (!s.temporal_possible) row.locked = true;
        rows.push_back(std::move(row));
    }
    rows.push_back(value_row(tr("Field of view"), s.fov, 15.0f, 100.0f, 1.0f, "%.0f°",
                             tr("The vertical angle of view. In the game Num+ / Num-, back as it started Num*."), [&s, changed](const Row& r) {
                                 s.fov = r.value;
                                 changed();
                             }));
    {
        Row row;
        row.label = tr("Graphics API");
        row.levels = {tr("Automatic"), "Vulkan", "DirectX 12", "OpenGL"};
        row.level = std::clamp(s.backend, 0, 3);
        row.about = {tr("DirectX 12, else Vulkan, else OpenGL."), tr("Vulkan."), tr("If the game does not start or the screen stays black."),
                     tr("For old video cards; openRTS's renderer may not work there.")};
        row.note = trf("From the next start; now %s.", s.backend_now.c_str());
        row.apply = [&s, changed](const Row& r) {
            s.backend = r.level;
            changed();
        };
        rows.push_back(std::move(row));
    }
    return rows;
}

// A mixer channel's short name (the label is its contents).
const char* channel_name(const audio::SoundCategory category) {
    switch (category) {
    case audio::SoundCategory::own_train: return tr("Own train");
    case audio::SoundCategory::other_trains: return tr("Other trains");
    case audio::SoundCategory::weather: return tr("Weather");
    case audio::SoundCategory::surroundings: return tr("Surroundings");
    case audio::SoundCategory::voice_general: return tr("On the radio");
    case audio::SoundCategory::voice_dispatcher: return tr("The dispatcher");
    case audio::SoundCategory::voice_nearby: return tr("Nearby");
    default: break;
    }
    return "";
}

std::vector<Row> sound_rows(GameMenuFrame& frame) {
    std::vector<Row> rows;
    audio::AudioEngine* sound = frame.sound;
    if (!sound) return rows;
    rows.push_back(value_row(tr("Overall volume"), std::round(sound->volume() * 100.0f), 0.0f, 100.0f, 5.0f, "%.0f %%",
                             tr("The volume of all the game's sound."), [sound](const Row& r) {
                                 sound->set_volume(r.value / 100.0f);
                                 remember("volume", std::to_string(r.value / 100.0f));
                             }));
    {
        Row row;
        row.label = tr("In the background");
        row.levels = {tr("plays as in front"), tr("quieter"), tr("silent")};
        row.level = static_cast<int>(background_sound());
        row.about = {tr("Minimised or behind another window: the sound as ever."), tr("Minimised or behind another window: the sound quieter."),
                     tr("Minimised or behind another window: no sound.")};
        row.apply = [](const Row& r) {
            set_background_sound(static_cast<BackgroundSound>(r.level));
            remember("background_sound", background_sound_key(background_sound()));
        };
        rows.push_back(std::move(row));
    }
    bool kinds = false, voices = false;
    for (const auto& channel : mixer_channels()) {
        Row row = value_row(channel_name(channel.category), std::round(mixer_volume(channel.category) * 100.0f), 0.0f,
                            static_cast<float>(channel.max_percent), channel.voice ? 10.0f : 5.0f, "%.0f %%", tr(channel.label),
                            [sound, category = channel.category](const Row& r) { set_mixer_volume(category, r.value / 100.0f, sound); });
        if (channel.voice) row.about.front() += std::string(" ") + tr("Up to 400 %: a quiet microphone made louder.");
        if (!channel.voice && !kinds) {
            row.group = tr("Volume by kind");
            kinds = true;
        }
        if (channel.voice && !voices) {
            row.group = tr("Voice chat");
            voices = true;
        }
        rows.push_back(std::move(row));
    }
    rows.push_back(value_row(tr("The rest while someone talks"), std::round(voice_ducking() * 100.0f), 0.0f, 100.0f, 5.0f, "%.0f %%",
                             tr("While someone talks, the trains, the weather and the world are quieter: down to this. 100 %: not quieter."),
                             [](const Row& r) { set_voice_ducking(r.value / 100.0f); }));
    // openRTS's own sounds (not in RTS).
    const SoundExtras extras = sound_extras();
    const auto extra = [&rows, &extras](const char* label, bool SoundExtras::*field, const char* about) {
        rows.push_back(on_off(label, extras.*field, {about}, [field](const Row& r) {
            SoundExtras now = sound_extras();
            now.*field = r.level == 1;
            set_sound_extras(now);
        }));
    };
    const std::size_t first = rows.size();
    extra(tr("Rain and snow on the body"), &SoundExtras::rain_inside, tr("Rain and snow on the body, heard inside the train"));
    extra(tr("Doppler effect"), &SoundExtras::doppler, tr("Doppler effect: a passing train's sound higher coming, lower going"));
    extra(tr("Echo"), &SoundExtras::echo, tr("Echo in tunnels, cuttings and under platform roofs"));
    extra(tr("Brake shoes squealing"), &SoundExtras::brake_squeal, tr("Brake shoes squealing as the train slows to a stop"));
    extra(tr("Pantograph arcs"), &SoundExtras::pantograph_arcs, tr("Pantograph arcs crackling and buzzing (the sparks stay seen without it)"));
    extra(tr("Track retarders"), &SoundExtras::track_retarders, tr("Track retarders squealing on the wheels and letting go (a mod's sounds)"));
    extra(tr("Couplers' jerks"), &SoundExtras::coupler_jerks,
          tr("Couplers jerking as the train is pulled out (openRTS's couplers, a mod's sounds)"));
    rows[first].group = tr("openRTS's own sounds");
    return rows;
}

std::vector<Row> game_rows() {
    std::vector<Row> rows;
    {
        Row row;
        row.label = tr("Key layout");
        row.levels = {tr("RTS (Num0 / Num1)"), tr("openRTS (no numeric keypad)")};
        row.level = key_layout() == KeyLayout::openrts ? 1 : 0;
        row.about = {tr("As in RTS: the window Num0, lean out Num1, the car menu Num3."),
                     tr("For keyboards without a numeric keypad: the window -, lean out =, the car menu E.")};
        row.apply = [](const Row& r) {
            set_key_layout(r.level == 1 ? KeyLayout::openrts : KeyLayout::rts);
            remember("key_layout", r.level == 1 ? "openrts" : "rts");
        };
        rows.push_back(std::move(row));
    }
    rows.push_back(on_off(tr("Key hints at the bottom"), key_hints(),
                          {tr("No hints."), tr("At the screen's bottom what can be pressed near: a door, a window, the chair.")}, [](const Row& r) {
                              set_key_hints(r.level == 1);
                              remember("key_hints", r.level == 1 ? "1" : "0");
                          }));
    rows.push_back(value_row(tr("Mouse sensitivity"), std::round(mouse_sensitivity() * 100.0f), min_mouse_sensitivity * 100.0f,
                             max_mouse_sensitivity * 100.0f, 10.0f, "%.0f %%", tr("How fast the view turns with the mouse."), [](const Row& r) {
                                 set_mouse_sensitivity(r.value / 100.0f);
                                 remember("mouse_sensitivity", std::to_string(mouse_sensitivity()));
                             }));
    rows.push_back(value_row(tr("Mouse smoothing"), std::round(mouse_smoothing()), 0.0f, max_mouse_smoothing, 2.0f, tr("%.0f ms"),
                             tr("0: the view turns at once with the mouse; more: smoother, a little behind."), [](const Row& r) {
                                 set_mouse_smoothing(r.value);
                                 remember("mouse_smoothing_ms", std::to_string(mouse_smoothing()));
                             }));
    rows.push_back(on_off(tr("Mouse lock (Caps Lock)"), mouse_lock(),
                          {tr("The cursor is free; look round with the right button held."),
                           tr("The view always follows the mouse, the cursor hidden; the dot in the middle works the cab's controls. In the menu the "
                              "cursor is free.")},
                          [](const Row& r) {
                              set_mouse_lock(r.level == 1);
                              remember("mouse_lock", r.level == 1 ? "1" : "0");
                          }));
    rows.push_back(value_row(tr("Head motion"), std::round(head_motion() * 100.0f), 0.0f, max_head_motion * 100.0f, 5.0f, "%.0f %%",
                             tr("The head nods as the train speeds up, brakes and runs over joints, leans in curves. 0: as in RTS."),
                             [](const Row& r) {
                                 set_head_motion(r.value / 100.0f);
                                 remember("head_motion", std::to_string(head_motion()));
                             }));
    rows.push_back(value_row(tr("Head lean in curves"), std::round(head_curve_lean() * 100.0f), 0.0f, max_head_curve_lean * 100.0f, 5.0f,
                             "%.0f %%",
                             tr("How much the head leans in curves and on switches: 0 not at all, 100 the whole sideways push, as on a track "
                                "without cant. The nods with speeding up, braking and joints stay as they are."),
                             [](const Row& r) {
                                 set_head_curve_lean(r.value / 100.0f);
                                 remember("head_curve_lean", std::to_string(head_curve_lean()));
                             }));
    {
        Row row;
        row.label = tr("Body motion");
        row.levels = {"openRTS", tr("As in RTS")};
        row.level = body_motion_model() == simulation::BodyMotionModel::rts ? 1 : 0;
        row.about = {tr("Each body on its own springs: the track's errors, joints and switches, hunting, curves."),
                     tr("One swing that grows with the speed: sideways, up and down.")};
        row.apply = [](const Row& r) {
            set_body_motion_model(r.level == 1 ? simulation::BodyMotionModel::rts : simulation::BodyMotionModel::openrts);
            remember("body_motion", r.level == 1 ? "rts" : "openrts");
        };
        rows.push_back(std::move(row));
    }
    {
        Row row;
        row.label = tr("Rail joints");
        row.levels = {"openRTS", tr("As in RTS")};
        row.level = rail_joint_layout() == simulation::RailJointLayout::rts ? 1 : 0;
        row.about = {tr("25 m rails; on stretches of 1 km or more welded strings of about 800 m with 3 or 4 joints 12.5 m apart between them."),
                     tr("A joint every 50 m; on stretches over 2 km four joints 12.5 m apart every 600 m.")};
        row.apply = [](const Row& r) {
            set_rail_joint_layout(r.level == 1 ? simulation::RailJointLayout::rts : simulation::RailJointLayout::openrts);
            remember("rail_joints", r.level == 1 ? "rts" : "openrts");
        };
        rows.push_back(std::move(row));
    }
    rows.push_back(on_off(tr("Pause while the menu is open"), menu_pauses(),
                          {tr("The world runs on with the menu open."),
                           tr("In single player the world stands while the menu is open. A network game never stops.")},
                          [](const Row& r) { set_menu_pauses(r.level == 1); }));
    rows.push_back(on_off(tr("A tape in a network game"), network_tape(),
                          {trf("The speed recorder's tape is started by the key: %s.", tape_key_name()),
                           tr("The speed recorder's tape is kept by itself while you drive; at the trip's end you may send it for decoding.")},
                          [](const Row& r) { set_network_tape(r.level == 1); }));
    rows.push_back(on_off(tr("The game in the Discord profile"), discord_presence_enabled(),
                          {tr("Discord knows nothing of the game."),
                           tr("Others see \"Playing openRTS\": which locomotive, which route and for how long.")},
                          [](const Row& r) { set_discord_presence_enabled(r.level == 1); }));
    return rows;
}

std::vector<Row> brake_rows(GameMenuState& state, GameMenuResult& result) {
    std::vector<Row> rows;
    auto& b = state.brakes;
    const auto changed = [&state, &result] {
        remember_brake_settings(state.brakes);
        result.brakes = state.brakes;
    };
    {
        Row row;
        row.label = tr("Set of settings");
        row.levels = {tr("openRTS (recommended)"), tr("As in RTS"), tr("Own")};
        row.level = static_cast<int>(brake_preset_of(b));
        row.about = {tr("openRTS's brakes: the air, the valves and the gauges as the real ones."),
                     tr("All as in RTS: its air model and the files' couplings."), tr("What was changed below or in all the brake settings.")};
        row.apply = [&b, changed](const Row& r) {
            b = brake_preset(static_cast<BrakePreset>(r.level), b);
            changed();
        };
        rows.push_back(std::move(row));
    }
    {
        Row row;
        row.label = tr("Coupler model");
        row.levels = {tr("openRTS (СА-3, Ш-1-ТМ)"), tr("Standard (RTS)")};
        row.level = b.own_couplers == 1 ? 0 : 1;
        row.about = {tr("The СА-3 automatic coupler with the Ш-1-ТМ draft gear."), tr("The files' couplings, as in RTS.")};
        row.apply = [&b, changed](const Row& r) {
            b.own_couplers = r.level == 0 ? 1 : 0;
            changed();
        };
        rows.push_back(std::move(row));
    }
    {
        Row row;
        row.label = tr("Passenger cars' draft gear");
        row.levels = {tr("As in the files"), tr("Р-2П (experimental)"), tr("Р-5П (experimental)")};
        row.level = std::clamp(b.passenger_gear, 0, 2);
        row.about = {tr("Passenger cars and multiple units as in RTS."), tr("The Р-2П draft gear, experimental for now."),
                     tr("The Р-5П draft gear, experimental for now.")};
        if (b.own_couplers != 1) {
            row.greyed = true;
            row.note = tr("With openRTS's couplers only.");
        }
        row.apply = [&b, changed](const Row& r) {
            b.passenger_gear = r.level;
            changed();
        };
        rows.push_back(std::move(row));
    }
    rows.push_back(on_off(tr("openRTS's air"), b.realistic,
                          {tr("RTS's air model; the settings that need openRTS's air do not work."),
                           tr("openRTS's air: the brake pipe, the valves, the distributors.")},
                          [&b, changed](const Row& r) {
                              b.realistic = r.level == 1;
                              changed();
                          }));
    {
        Row row;
        row.label = tr("Trains with DLLs");
        row.levels = {tr("openRTS's valve"), tr("The DLL's valve"), tr("RTS's air")};
        row.level = b.dll_air == 2 ? 0 : b.dll_air == 1 ? 1 : 2;
        row.about = {tr("openRTS's driver's brake valve for trains with DLLs too."), tr("The valve as the train's DLL works it."),
                     tr("Trains with DLLs: RTS's air.")};
        if (!b.realistic) {
            row.greyed = true;
            row.note = tr("With openRTS's air only.");
        }
        row.apply = [&b, changed](const Row& r) {
            b.dll_air = r.level == 0 ? 2 : r.level == 1 ? 1 : 0;
            changed();
        };
        rows.push_back(std::move(row));
    }
    return rows;
}

void draw_settings(GameMenuState& state, GameMenuFrame& frame, GameMenuResult& result) {
    if (back_header(tr("Settings"))) {
        state.page = GameMenuPage::main;
        return;
    }
    const std::vector<std::string> names = {tr("Game"), tr("Graphics"), tr("Sound"), tr("Screen"), tr("Brakes")};
    constexpr GameMenuPage pages[] = {GameMenuPage::game, GameMenuPage::graphics, GameMenuPage::sound, GameMenuPage::screen, GameMenuPage::brakes};
    const int section = static_cast<int>(std::find(std::begin(pages), std::end(pages), state.page) - std::begin(pages));
    // The main menu's left-hand navigation card and scrollable right-hand
    // card; at narrow resolutions retain the accessible horizontal tabs.
    const bool sidebar = ImGui::GetContentRegionAvail().x >= 760.0f;
    if (sidebar) {
        if (ImGui::BeginChild("##settings_sidebar", {210.0f, 0.0f}, menu::panel_flags)) {
            ImFont* font = large_or_default();
            for (int i = 0; i < static_cast<int>(names.size()); ++i) {
                ImGui::PushID(i);
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const ImVec2 box{ImGui::GetContentRegionAvail().x, 38.0f};
                const bool clicked = ImGui::InvisibleButton("##setting_section", box);
                const bool hovered = ImGui::IsItemHovered();
                const bool on = state.page == pages[i];
                auto* draw = ImGui::GetWindowDrawList();
                if (on || hovered)
                    draw->AddRectFilled(at, {at.x + box.x, at.y + box.y}, colour(on ? chosen_bg : tile_hovered), 10.0f);
                const auto& name = names[static_cast<std::size_t>(i)];
                text_on_middle(draw, font, {at.x + 12.0f, at.y + box.y * 0.5f}, colour(on || hovered ? bright : dim), name.c_str());
                if (clicked) state.page = pages[i];
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::SameLine(0.0f, 20.0f);
    } else {
        if (const int c = section_tabs(names, section); c >= 0) state.page = pages[c];
        ImGui::Spacing();
    }
    const bool content_visible = ImGui::BeginChild("##settings_content", {0.0f, 0.0f}, menu::panel_flags);
    if (!content_visible) {
        ImGui::EndChild();
        return;
    }
    if (sidebar) {
        const auto active = std::find(std::begin(pages), std::end(pages), state.page) - std::begin(pages);
        if (active >= 0 && static_cast<std::size_t>(active) < names.size())
            large_text(names[static_cast<std::size_t>(active)].c_str());
        ImGui::Spacing();
    }
    int& focus = state.focus[static_cast<std::size_t>(state.page)];
    std::vector<Row> rows;
    std::function<void()> after;
    switch (state.page) {
    case GameMenuPage::graphics: {
        // The presets over the rows.
        std::vector<std::string> presets;
        for (int i = 0; i < graphics_preset_count; ++i) presets.emplace_back(tr(graphics_preset_name(static_cast<GraphicsPreset>(i))));
        presets.emplace_back(tr("Custom"));
        const auto preset = matching_graphics_preset(frame.graphics);
        if (const int c = choices("##presets", presets, preset ? static_cast<int>(*preset) : graphics_preset_count);
            c >= 0 && c < graphics_preset_count) {
            apply_graphics_preset(frame.graphics, static_cast<GraphicsPreset>(c));
            result.graphics = true;
        }
        ImGui::Spacing();
        rows = graphics_rows(frame, result);
        break;
    }
    case GameMenuPage::screen: rows = screen_rows(frame, result); break;
    case GameMenuPage::sound:
        rows = sound_rows(frame);
        if (rows.empty()) dim_text(tr("The game runs without sound: turn it on in the start menu and start again."));
        break;
    case GameMenuPage::game: rows = game_rows(); break;
    default:
        if (!state.brakes_read) {
            state.brakes = load_brake_settings();
            state.brakes_read = true;
        }
        rows = brake_rows(state, result);
        after = [&state, &result] {
            ImGui::Spacing();
            push_buttons(plain, plain_hovered, plain_active);
            if (ImGui::Button(state.brakes_all ? tr("Hide all the brake settings") : tr("All the brake settings, in detail"), {-FLT_MIN, 0.0f}))
                state.brakes_all = !state.brakes_all;
            ImGui::PopStyleColor(3);
            if (state.brakes_all) {
                ImGui::Spacing();
                if (draw_brake_settings(state.brakes, nullptr, 240.0f)) result.brakes = state.brakes;
            }
        };
        break;
    }
    if (!rows.empty()) {
        const int shown = draw_rows(rows, focus, rows_height(), after);
        ImGui::Spacing();
        if (shown >= 0) about_box(rows[static_cast<std::size_t>(shown)], about_height);
    }
    if (bottom_button(tr("Done"))) state.page = GameMenuPage::main;
    ImGui::EndChild();
}

// The time of day, its pace, the season and the weather; the dynamic
// weather and the lightning (the full panel's "Time and weather", in the
// menu's rows; changing the weather at once and the test strike stay there).
void draw_environment(GameMenuState& state, GameMenuFrame& frame, GameMenuResult& result) {
    if (back_header(tr("Environment"))) state.page = GameMenuPage::main;
    auto& e = frame.environment;
    if (e.networked) {
        dim_text(tr("In a network game the server sets the time, its speed, the season and the weather."));
        ImGui::Spacing();
    }
    auto& s = weather_cycle().settings;
    int& focus = state.focus[static_cast<std::size_t>(state.page)];
    std::vector<Row> rows;
    {
        Row row = value_row(tr("Time of day"), static_cast<float>(e.time_of_day / 3600.0), 0.0f, 24.0f, 0.25f, "", tr("The sun, the sky and the light follow it."),
                            [&e, &result](const Row& r) {
                                e.time_of_day = std::fmod(static_cast<double>(r.value) * 3600.0, 86400.0);
                                result.environment = true;
                            });
        row.text = [](const Row& r) {
            const int minutes = static_cast<int>(std::lround(r.value * 60.0f)) % 1440;
            char text[16];
            std::snprintf(text, sizeof text, "%02d:%02d", minutes / 60, minutes % 60);
            return std::string(text);
        };
        row.group = tr("Time");
        row.locked = e.networked;
        if (e.fixed_light) row.note = tr("This route has no environment: its light stays as it is.");
        rows.push_back(std::move(row));
    }
    {
        static constexpr float speeds[] = {0.0f, 1.0f, 60.0f, 600.0f, 3600.0f};
        Row row;
        row.label = tr("How fast the time of day goes");
        row.levels = {tr("stands"), "x1", "x60", "x600", "x3600"};
        row.level = 1;
        for (int i = 0; i < 5; ++i) {
            if (e.speed == speeds[i]) row.level = i;
        }
        row.about = {tr("x1 as in life; x60: a game minute every second. Only the time of day goes faster: the trains run at their own pace.")};
        row.locked = e.networked;
        row.apply = [&e, &result](const Row& r) {
            e.speed = speeds[std::clamp(r.level, 0, 4)];
            result.environment = true;
        };
        rows.push_back(std::move(row));
    }
    {
        Row row;
        row.label = tr("Season");
        row.levels = {tr("Spring"), tr("Summer"), tr("Autumn"), tr("Winter")};
        row.level = e.season;
        row.about = {tr("The ground, the trees and the dynamic weather's climate follow it, where the route has them.")};
        row.group = tr("Weather");
        row.locked = e.networked;
        row.apply = [&e, &result](const Row& r) {
            e.season = std::clamp(r.level, 0, 3);
            result.environment = true;
        };
        rows.push_back(std::move(row));
    }
    {
        Row row;
        row.label = tr("Weather");
        row.levels = {tr("Clear"), tr("Snow"), tr("Rain"), tr("Thunderstorm")};
        row.level = e.weather;
        row.about = {tr("The weather as in RTS: clear, snow, rain; a thunderstorm is rain with lightning.")};
        row.greyed = s.dynamic;
        if (s.dynamic) row.note = tr("The dynamic weather began from it and changes it by itself.");
        row.locked = e.networked;
        row.apply = [&e, &result](const Row& r) {
            e.weather = std::clamp(r.level, 0, 3);
            result.environment = true;
        };
        rows.push_back(std::move(row));
    }
    {
        Row row = on_off(tr("Dynamic weather (openRTS)"), s.dynamic,
                         {tr("Off: the weather chosen stays, as in RTS."),
                          tr("Clouds, rain or snow and thunderstorms change by themselves. In a network game the server's weather stands.")},
                         [&s](const Row& r) {
                             s.dynamic = r.level == 1;
                             remember("weather_dynamic", s.dynamic ? "1" : "0");
                         });
        row.locked = e.networked;
        rows.push_back(std::move(row));
    }
    if (s.dynamic) {
        Row row = on_off(tr("The climate by the season"), s.by_season,
                         {tr("The climate below: the usual cloud cover, the rains and the thunderstorms."),
                          tr("Winter overcast with snow; spring and autumn rainy; summer clearer, with thunderstorms.")},
                         [&s](const Row& r) {
                             s.by_season = r.level == 1;
                             remember("weather_by_season", s.by_season ? "1" : "0");
                         });
        row.locked = e.networked;
        rows.push_back(std::move(row));
        const auto percent = [&](const char* label, float& value, const char* about, const char* key) {
            Row r = value_row(label, std::round(value * 100.0f), 0.0f, 100.0f, 5.0f, "%.0f %%", about, [&value, key](const Row& x) {
                value = x.value / 100.0f;
                remember(key, std::to_string(value));
            });
            r.locked = e.networked;
            rows.push_back(std::move(r));
        };
        if (!s.by_season) {
            percent(tr("Usual cloud cover"), s.climate.cloudiness, tr("How much of the sky the clouds usually cover."), "weather_cloudiness");
            percent(tr("Spells with rain or snow"), s.climate.wet, tr("How often a weather brings rain or snow."), "weather_wet");
            percent(tr("Thunderstorms among the rains"), s.climate.storms, tr("How many of the rains are thunderstorms."), "weather_storms");
        }
        Row spell = value_row(tr("A weather lasts, game minutes"), std::round(s.spell_minutes), 10.0f, 240.0f, 5.0f, tr("%.0f min"),
                              tr("How long one weather lasts before the next begins to come."), [&s](const Row& r) {
                                  s.spell_minutes = r.value;
                                  remember("weather_spell", std::to_string(s.spell_minutes));
                              });
        spell.locked = e.networked;
        rows.push_back(std::move(spell));
        Row change = value_row(tr("Turns into the next over, game minutes"), std::round(s.change_minutes), 1.0f, 60.0f, 1.0f, tr("%.0f min"),
                               tr("How long one weather turns into the next (at most half a weather's time)."), [&s](const Row& r) {
                                   s.change_minutes = r.value;
                                   remember("weather_change", std::to_string(s.change_minutes));
                               });
        change.locked = e.networked;
        rows.push_back(std::move(change));
    }
    if (e.weather == 3 || s.dynamic) {
        Row strikes = value_row(tr("Lightning strikes a minute"), renderer::lightning_rate(), 0.0f, 30.0f, 1.0f, "%.0f",
                                tr("On average, near the train: some minutes more, some fewer."), [](const Row& r) {
                                    renderer::lightning_rate() = r.value;
                                    remember("lightning_rate", std::to_string(r.value));
                                });
        strikes.group = tr("Thunderstorm");
        rows.push_back(std::move(strikes));
        rows.push_back(value_row(tr("Lightning brightness"), renderer::lightning_brightness(), 0.0f, 3.0f, 0.1f, "%.1f",
                                 tr("Their light on the clouds, the ground and the channel; 1 as made."), [](const Row& r) {
                                     renderer::lightning_brightness() = r.value;
                                     remember("lightning_brightness", std::to_string(r.value));
                                 }));
        rows.push_back(value_row(tr("Thunder volume"), thunder_volume(), 0.0f, 2.0f, 0.1f, "%.1f", tr("The thunder's loudness; 1 as made."),
                                 [](const Row& r) {
                                     thunder_volume() = r.value;
                                     remember("thunder_volume", std::to_string(r.value));
                                 }));
    }
    // The hint under the box takes its lines from the rows, so "Done" keeps
    // its place at the bottom as on the other pages (it was pushed to the
    // window's edge, 2026-12-18).
    const char* more = tr("More (changing the weather at once, a test lightning strike): the full panel, Shift+Esc, the General tab.");
    const float more_height = ImGui::CalcTextSize(more, nullptr, false, ImGui::GetContentRegionAvail().x).y + ImGui::GetStyle().ItemSpacing.y;
    const int shown = draw_rows(rows, focus, rows_height() - more_height);
    ImGui::Spacing();
    if (shown >= 0) about_box(rows[static_cast<std::size_t>(shown)], about_height);
    dim_text(more);
    if (bottom_button(tr("Done"))) state.page = GameMenuPage::main;
}

struct Key {
    std::string what;
    std::string keys;
    Key(const char* label, std::string keys_) : keys(std::move(keys_)) {
        const std::string_view text(label);
        what = std::string(text.substr(0, text.find("##")));
    }
};

void draw_controls(GameMenuState& state, GameMenuResult& result) {
    if (back_header(tr("Controls"))) state.page = GameMenuPage::main;
    if (ImGui::Button(tr("Desks and joysticks"))) {
        result.desks = true;
        state.open = false;
    }
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(dim, "%s", tr("Key layout"));
    ImGui::SameLine(0.0f, 14.0f);
    if (const int c = choices("##layout", {tr("RTS (Num0 / Num1)"), tr("openRTS (no numeric keypad)")}, key_layout() == KeyLayout::openrts ? 1 : 0);
        c >= 0) {
        set_key_layout(c == 1 ? KeyLayout::openrts : KeyLayout::rts);
        remember("key_layout", c == 1 ? "openrts" : "rts");
    }
    ImGui::Spacing();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##find", tr("Find: an action or a key"), state.find.data(), state.find.size());
    ImGui::Spacing();
    const bool searching = state.find[0] != '\0';
    if (!searching) {
        if (const int c = section_tabs({tr("Driving"), tr("On foot"), tr("Camera"), tr("Windows and maps"), tr("Game")}, state.keys_section); c >= 0)
            state.keys_section = c;
        ImGui::Spacing();
    }
    const bool openrts_keys = key_layout() == KeyLayout::openrts;
    // The keys as the game has them (controls_help.cpp's list, shorter).
    const std::vector<Key> sections[] = {
        {
            {tr("Throttle"), "Home / End"},
            {tr("Reverser"), "Page Up / Page Down"},
            {tr("Driver's brake valve (395)"), "] / ["},
            {tr("Independent brake valve"), ". / ,"},
            {tr("EP brake on / off##key"), "K"},
            {tr("Horn (hold)"), "Space"},
            {tr("Whistle on / off##key"), "B"},
            {tr("Sand (hold)"), "X"},
            {tr("Pantographs down / up##key"), "P"},
            {tr("Left / right doors (standing)"), "Y / U"},
            {tr("Captions of the cab's controls"), "Alt"},
            {tr("Open the window##key"), window_key_name()},
            {tr("Lean out of the window"), head_out_key_name()},
        },
        {
            {tr("Walk / run / slower"), tr("Arrows / Shift / End")},
            {tr("Walk on W A S D while standing (seated: the cab's keys)"), "W A S D"},
            {tr("A door, a window, the chair, a switch at hand"), openrts_keys ? "Enter / E" : "Enter"},
            {tr("Climb in, go out, go through, a ladder"), openrts_keys ? "Ctrl+Enter / Shift+E" : "Ctrl+Enter"},
            {tr("The car menu at a coupling or a bogie"), car_menu_key_name()},
            {tr("Unload a pickup (the car menu)"), openrts_keys ? "Alt+`" : "Ctrl+Num3"},
            {tr("Flashlight"), flashlight_key_name()},
            {tr("Through the world's objects / collide again"), walk_collision_key_name()},
        },
        {
            {tr("Look round"), tr("RMB + mouse")},
            {tr("Mouse lock##key"), tr("Side button / Caps Lock")},
            {tr("Zoom (smooth)"), tr("Ctrl+wheel")},
            {tr("Zoom while held (let go: back)"), "Wheel (hold)"},
            {tr("Field of view narrower / wider"), "Num+ / Num-"},
            {tr("Field of view as it started"), "Num* / Ctrl+0"},
            {tr("Free camera / back into the cab"), "Ctrl+F"},
            {tr("Move the free camera"), "W A S D"},
            {tr("Free camera down / up"), "Q / E"},
            {tr("The camera follows the train##key"), "V"},
            {tr("View from the first / the last car"), "F3"},
        },
        {
            {tr("Track map (Track control)"), "Ctrl+Alt+F7"},
            {tr("Track control: teleport to the cursor"), "Ctrl+T"},
            {tr("Object bounds and loading zones"), "Ctrl+Num*"},
            {tr("The train's cars"), "F5"},
            {tr("Speed limits and the kilometre"), "Ctrl+F5"},
            {tr("A card: the time, the speed, the signal"), "F4"},
            {tr("The track's profile"), "Ctrl+F4"},
            {tr("Stations ahead, the timetable"), "F6"},
            {tr("Names of platforms and tracks / of signals"), "F7 / Ctrl+F7"},
            {tr("The scenario's window"), "F11"},
            {tr("The scenario's menu"), "F8"},
            {tr("The speed recorder's tape"), "Ctrl+F9"},
            {tr("Chat (a network game)"), "Tab"},
        },
        {
            {tr("Menu"), "Esc"},
            {tr("The openRTS panel and the DLL cab window"), "Shift+Esc"},
            {tr("Pause"), "Pause"},
            {tr("Photo mode (the world stands, the HUD hides)"), "F1"},
            {tr("Screenshot (photo mode)"), "Ctrl+S"},
            {tr("Quick save"), "F2"},
            {tr("Console: the game's messages, warnings and errors"), "Ctrl+F2"},
            {tr("Registration cassette: insert / extract"), "Ctrl+R"},
            {tr("Full screen / a window"), "Alt+Enter"},
            {tr("Renderer: RTS / openRTS"), "F10"},
            {tr("Save the view for a bug report"), "Ctrl+F6"},
            {tr("Settings for developers"), "F12"},
            {tr("Talk on the radio (hold)"), "Side button (forward) / Backspace / Right Ctrl"},
            {tr("Talk aloud (hold)"), "Right Ctrl"},
            {tr("Radio call"), "Delete / Insert"},
        },
    };
    std::vector<const Key*> shown;
    if (searching) {
        const std::string wanted = search_form(state.find.data());
        for (const auto& keys : sections) {
            for (const auto& key : keys) {
                if (search_form(key.what).find(wanted) != std::string::npos || search_form(key.keys).find(wanted) != std::string::npos)
                    shown.push_back(&key);
            }
        }
    } else {
        for (const auto& key : sections[std::clamp(state.keys_section, 0, 4)]) shown.push_back(&key);
    }
    const float note_height = ImGui::GetTextLineHeightWithSpacing() * 2.0f + ImGui::GetStyle().ItemSpacing.y;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, clear);
    ImGui::BeginChild("##keys_list", {0.0f, (std::max)(ImGui::GetContentRegionAvail().y - note_height, 60.0f)});
    if (shown.empty()) dim_text(tr("No such action or key."));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {10.0f, 4.0f});
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, menu_bg);
    if (!shown.empty() && ImGui::BeginTable("##keys", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##keys", ImGuiTableColumnFlags_WidthFixed, (std::min)(330.0f, std::floor(ImGui::GetContentRegionAvail().x * 0.45f)));
        for (const Key* key : shown) {
            ImGui::TableNextRow();
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, colour(row_bg));
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(key->what.c_str());
            ImGui::TableSetColumnIndex(1);
            keycaps(key->keys);
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    dim_text(tr("The cab's own keys are the train's (its DLL): see the train's description. Keys cannot be reassigned yet."));
}

void draw_exit(GameMenuState& state, const ViewerScene& scene, const GameMenuFrame& frame, GameMenuResult& result) {
    large_text(tr("Exit"));
    const bool can_save = !scene.saves_folder().empty() || scene.networked();
    if (can_save) {
        dim_text(state.last_saved.empty() ? std::string(tr("Not saved in this game yet: without a save all of it is lost."))
                                          : trf("Last saved at %s: what came after it is lost without a save.", state.last_saved.c_str()));
    }
    if (!frame.status.empty()) ImGui::TextColored(amber, "%s", frame.status.c_str());
    ImGui::Spacing();
    ImGui::Spacing();
    const float w = ImGui::GetContentRegionAvail().x;
    if (const auto tape = scene.tape_row()) {
        if (menu_item(tape->label.c_str(), tape->note.c_str(), w)) {
            result.tape = true;
            if (tape->window) state.open = false;
        }
        ImGui::Spacing();
    }
    if (can_save && menu_item(tr("Save and exit to the main menu"), "", w, Item::primary)) result.exit = GameMenuResult::Exit::save_and_menu;
    if (menu_item(tr("Exit to the main menu"), can_save ? tr("without saving") : "", w)) result.exit = GameMenuResult::Exit::to_menu;
    if (menu_item(tr("Quit the game"), tr("to the desktop"), w, Item::danger)) result.exit = GameMenuResult::Exit::quit;
    ImGui::Spacing();
    if (menu_item(tr("Cancel"), "Esc", w, Item::quiet, 38.0f)) state.page = GameMenuPage::main;
}

} // namespace

GameMenuResult draw_game_menu(GameMenuState& state, const ViewerScene& scene, GameMenuFrame& frame) {
    GameMenuResult result;
    constexpr const char* id = "###game_menu";
    const bool shown = ImGui::IsPopupOpen(id);
    if (!state.open && !shown) return result;
    if (state.page != GameMenuPage::saves) state.saves_read = false;
    if (state.page != GameMenuPage::brakes) state.brakes_read = false;
    const menu::MenuStyle style;
    const auto& io = ImGui::GetIO();
    const ImVec2 room{(std::max)(io.DisplaySize.x - 40.0f, 320.0f), (std::max)(io.DisplaySize.y - 40.0f, 240.0f)};
    const bool fitted = state.page == GameMenuPage::exit;
    ImVec2 size{1180.0f, 820.0f};
    if (state.page == GameMenuPage::main) size = {1180.0f, 560.0f};
    if (state.page == GameMenuPage::saves) size = {820.0f, 640.0f};
    if (fitted) size = {560.0f, 0.0f};
    size = {(std::min)(size.x, room.x), (std::min)(size.y, room.y)};
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    if (fitted) {
        ImGui::SetNextWindowSizeConstraints({size.x, 0.0f}, {size.x, room.y});
    } else {
        ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 22.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 22.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {26.0f, 22.0f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, menu_bg);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, menu_bg);
    if (state.open && !shown) ImGui::OpenPopup(id);
    const auto flags = window_flags | (fitted ? ImGuiWindowFlags_AlwaysAutoResize : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const bool began = ImGui::BeginPopupModal(id, nullptr, flags);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(5);
    if (!began) return result;
    auto* body = ui::body_font();
    if (body) ImGui::PushFont(body);
    if (state.open) {
        switch (state.page) {
        case GameMenuPage::main: draw_main(state, scene, frame, result); break;
        case GameMenuPage::saves: draw_saves(state, scene, frame, result); break;
        case GameMenuPage::controls: draw_controls(state, result); break;
        case GameMenuPage::exit: draw_exit(state, scene, frame, result); break;
        case GameMenuPage::environment: draw_environment(state, frame, result); break;
        default: draw_settings(state, frame, result); break;
        }
    }
    if (!state.open) ImGui::CloseCurrentPopup();
    if (body) ImGui::PopFont();
    ImGui::EndPopup();
    return result;
}

#else

GameMenuResult draw_game_menu(GameMenuState&, const ViewerScene&, GameMenuFrame&) {
    return {};
}

#endif

} // namespace openrts::viewer
