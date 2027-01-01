// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "sheet_table.hpp"

#include <openrts/dispatch/console.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace openrts::dispatch {

namespace {

struct Measures {
    std::vector<float> columns; // the text's width of each
    std::vector<float> rows;    // the text's height of each
    float titles = 0.0f;
    ImVec2 whole;               // with the borders
};

float text_height(const char* text, const float width) {
    return std::max(ImGui::GetTextLineHeight(), ImGui::CalcTextSize(text, nullptr, false, width).y);
}

Measures measure(const SheetTable& t) {
    Measures m;
    const std::size_t columns = t.titles.empty() ? (t.rows.empty() ? 0 : t.rows.front().size()) : t.titles.size();
    const float letter = ImGui::GetFontSize();
    for (std::size_t c = 0; c < columns; ++c) {
        float width = letter * 2.0f;
        for (const auto& row : t.rows)
            if (c < row.size()) width = std::max(width, std::min(ImGui::CalcTextSize(row[c].c_str()).x, letter * 24.0f));
        if (c < t.titles.size()) {
            width = std::max(width, longest_word(t.titles[c]));
            while (ImGui::CalcTextSize(t.titles[c], nullptr, false, width).y > ImGui::GetTextLineHeight() * 3.5f) width += letter * 0.5f;
        }
        m.columns.push_back(std::ceil(width) + 1.0f);
    }
    const auto& pad = ImGui::GetStyle().CellPadding;
    m.whole = {2.0f, 2.0f};
    for (const float w : m.columns) m.whole.x += w + pad.x * 2.0f + 1.0f;
    for (std::size_t c = 0; c < t.titles.size(); ++c) m.titles = std::max(m.titles, text_height(t.titles[c], m.columns[c]));
    if (!t.titles.empty()) m.whole.y += m.titles + pad.y * 2.0f;
    for (const auto& row : t.rows) {
        float h = ImGui::GetTextLineHeight();
        for (std::size_t c = 0; c < row.size() && c < columns; ++c) h = std::max(h, text_height(row[c].c_str(), m.columns[c]));
        m.rows.push_back(h);
        m.whole.y += h + pad.y * 2.0f;
    }
    return m;
}

// On lines as wide as the column, though a part of it is out of sight (ui::wrapped_text wraps by what is seen).
void cell_text(const char* text, const float width) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
}

} // namespace

float longest_word(const char* text) {
    float width = 0.0f;
    for (const char* word = text; *word != '\0';) {
        const char* end = word;
        while (*end != '\0' && *end != ' ') ++end;
        width = std::max(width, ImGui::CalcTextSize(word, end).x);
        word = *end == ' ' ? end + 1 : end;
    }
    return width;
}

ImVec2 sheet_table_size(const SheetTable& table) { return measure(table).whole; }

void draw_sheet_table(const SheetTable& t, const ImVec2 room) {
    const auto m = measure(t);
    if (m.columns.empty()) return;
    ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoHostExtendX | ImGuiTableFlags_NoSavedSettings;
    ImVec2 size{0.0f, 0.0f};
    const float bar = ImGui::GetStyle().ScrollbarSize;
    bool across = m.whole.x > room.x;
    const bool down = m.whole.y + (across ? bar : 0.0f) > room.y;
    across = across || (down && m.whole.x + bar > room.x);
    if (across || down) {
        flags |= (across ? ImGuiTableFlags_ScrollX : 0) | (down ? ImGuiTableFlags_ScrollY : 0);
        size = {std::min(room.x, m.whole.x + (down ? bar : 0.0f)), std::min(room.y, m.whole.y + (across ? bar : 0.0f))};
        size.y = std::max(size.y, ImGui::GetTextLineHeightWithSpacing() * 3.0f);
    }
    if (!ImGui::BeginTable(t.id, static_cast<int>(m.columns.size()), flags, size)) return;
    if (across || down) ImGui::TableSetupScrollFreeze(across ? t.freeze : 0, t.titles.empty() ? 0 : 1);
    for (const float w : m.columns) ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, w);
    if (!t.titles.empty()) {
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        for (std::size_t c = 0; c < t.titles.size(); ++c) {
            ImGui::TableNextColumn();
            cell_text(t.titles[c], m.columns[c]);
        }
    }
    for (std::size_t r = 0; r < t.rows.size(); ++r) {
        ImGui::TableNextRow();
        const bool sum = t.total && r + 1 == t.rows.size();
        if (sum) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGuiCol_TableHeaderBg));
        else if (std::find(t.heads.begin(), t.heads.end(), r) != t.heads.end()) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGuiCol_Header, 0.6f));
        for (std::size_t c = 0; c < t.rows[r].size() && c < m.columns.size(); ++c) {
            ImGui::TableNextColumn();
            if (c == 0 && t.click) {
                ImGui::PushID(static_cast<int>(r));
                const ImVec2 at = ImGui::GetCursorPos();
                if (ImGui::Selectable("##row", t.marked && t.marked(r), ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, {0.0f, m.rows[r]})) t.click(r);
                ImGui::SetCursorPos(at);
                ImGui::PopID();
            }
            const auto& text = t.rows[r][c];
            float width = m.columns[c];
            if (std::find(t.right.begin(), t.right.end(), static_cast<int>(c)) != t.right.end()) {
                const float shift = std::max(0.0f, width - ImGui::CalcTextSize(text.c_str(), nullptr, false, width).x - 1.0f);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + shift);
                width -= shift;
            }
            cell_text(text.c_str(), width);
        }
    }
    ImGui::EndTable();
}

} // namespace openrts::dispatch
