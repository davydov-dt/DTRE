// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/ui/layout.hpp>

#include <imgui.h>

#include <algorithm>
#include <cstring>
#include <string>

namespace openrts::ui {
namespace {

// The window's shown right edge, where its content is now (scrolled sideways or not).
[[nodiscard]] float visible_right() {
    return ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
}

// The row's right edge: the column's (a table's cell) or the window's shown one.
[[nodiscard]] float row_right() {
    return (std::min)(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x, visible_right());
}

} // namespace

float wrap_pos_here() {
    // PushTextWrapPos's x is the window's, its scroll added back.
    return row_right() - ImGui::GetWindowPos().x + ImGui::GetScrollX();
}

float visible_width() {
    return (std::max)(1.0f, visible_right() - ImGui::GetCursorScreenPos().x);
}

void same_line_for(const char* label) {
    same_line_if_fits(ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f);
}

void same_line_if_fits(const float width) {
    // From the next row's start (where the cursor is after an item).
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= row_right()) ImGui::SameLine();
}

bool wrapped_checkbox(const char* label, bool* value) {
    ImGui::PushID(label);
    bool changed = ImGui::Checkbox("##box", value);
    ImGui::PopID();
    const char* shown_end = std::strstr(label, "##");
    if (!shown_end) shown_end = label + std::strlen(label);
    if (shown_end != label) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::PushTextWrapPos(wrap_pos_here());
        ImGui::TextUnformatted(label, shown_end);
        ImGui::PopTextWrapPos();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            *value = !*value;
            changed = true;
        }
    }
    return changed;
}

bool wrapped_button(const char* label) {
    const char* shown_end = std::strstr(label, "##");
    if (!shown_end) shown_end = label + std::strlen(label);
    // The words in lines as wide as the row leaves (a word wider alone on its line).
    const float room = row_right() - ImGui::GetCursorScreenPos().x - ImGui::GetStyle().FramePadding.x * 2.0f;
    std::string lines, line;
    for (const char* at = label; at < shown_end;) {
        const char* space = std::find(at, shown_end, ' ');
        const std::string word(at, space);
        const auto longer = line.empty() ? word : line + ' ' + word;
        if (!line.empty() && ImGui::CalcTextSize(longer.c_str()).x > room) {
            lines += line + '\n';
            line = word;
        } else {
            line = longer;
        }
        at = space == shown_end ? shown_end : space + 1;
    }
    lines += line;
    // The id: the label's whole text (its "##id" in it), not the lines.
    lines += "###";
    lines += label;
    return ImGui::Button(lines.c_str());
}

bool standing_route_row(const char* label, const char* words, const char* id, const bool selected) {
    std::string text = std::string(label) + " — " + words;
    if (ImGui::CalcTextSize(text.c_str()).x > ImGui::GetContentRegionAvail().x) text = std::string(label) + "\n    " + words;
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.8f, 1.0f, 1.0f));
    const bool clicked = ImGui::Selectable((text + "##" + id).c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick);
    ImGui::PopStyleColor();
    return clicked;
}

void wrapped_text(const char* text, const char* text_end) {
    ImGui::PushTextWrapPos(wrap_pos_here());
    ImGui::TextUnformatted(text, text_end);
    ImGui::PopTextWrapPos();
}

void wrapped_hint(const char* text, const char* text_end) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    wrapped_text(text, text_end);
    ImGui::PopStyleColor();
}

} // namespace openrts::ui
