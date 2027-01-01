// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// АРМ ДСП: the chosen object's panel (screen 01, right): its name and state,
// its properties, a signal's lights as on site, its commands, its history.

#include <openrts/dispatch/console.hpp>

#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using ui::tr;
using ui::trf;

namespace {

void button_row(const ObjectPanel& panel) {
    const float gap = 8.0f;
    const float w = (ImGui::GetContentRegionAvail().x - gap) / 2;
    for (std::size_t i = 0; i < panel.buttons.size(); ++i) {
        const auto& b = panel.buttons[i];
        if (i % 2 == 1) ImGui::SameLine(0.0f, gap);
        if (b.disabled) ImGui::BeginDisabled();
        if (b.responsible) {
            const ImU32 base = diagram::colour("error");
            const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
            ImGui::PushStyleColor(ImGuiCol_Button, diagram::mix(base, window, 0.68f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, diagram::mix(base, window, 0.45f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, diagram::mix(base, window, 0.2f));
        }
        ImGui::Button(b.label.c_str(), {w, 24.0f});
        if (b.responsible) ImGui::PopStyleColor(3);
        if (b.disabled) ImGui::EndDisabled();
    }
}

} // namespace

void object_window(Console& console, const Fonts& fonts, const double time, const bool still) {
    if (ImGui::Begin(object_window_name().c_str())) object_panel(console, fonts, time, still);
    ImGui::End();
}

void object_panel(Console& console, const Fonts& fonts, const double time, const bool still) {
    const ObjectPanel& panel = console.object;
    const std::string& name = panel.object.key;
    // The name, large, and its state at the right.
    {
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushFont(fonts.title);
        ImGui::TextUnformatted(panel.title.c_str());
        ImGui::PopFont();
        if (panel.chip) {
            const ImVec2 after = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos({at.x, at.y + 3.0f});
            chip(*panel.chip, right);
            ImGui::SetCursorScreenPos(after);
        }
    }
    ImGui::Spacing();
    if (!panel.blocks.empty()) {
        Context context;
        context.fonts = &fonts;
        context.time = time;
        context.still = still;
        draw_blocks(console.object.blocks, context);
        console.actions.insert(console.actions.end(), context.actions.begin(), context.actions.end());
        return;
    }
    // Its properties: the name dim, the value wrapped in its column.
    if (!panel.properties.empty() && ImGui::BeginTable("##properties", 2, ImGuiTableFlags_None)) {
        ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, 112.0f);
        ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
        for (const auto& p : panel.properties) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ui::wrapped_hint(p.label.c_str());
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(p.tone));
            ui::wrapped_text(p.value.c_str());
            ImGui::PopStyleColor();
            ImGui::Dummy({1.0f, 2.0f});
        }
        ImGui::EndTable();
    }
    // A signal's lights as on site.
    if (!panel.lenses.empty()) {
        ImGui::SeparatorText(tr("Lights on site"));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const auto box = diagram::draw_signal_head(ImGui::GetWindowDrawList(), {at.x + 6.0f, at.y + 2.0f}, panel.lenses, panel.lit, 9.0f,
                                                   panel.lens_texts, fonts.ui, ImGui::GetColorU32(ImGuiCol_Text),
                                                   ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ImGui::Dummy({box.GetWidth(), box.GetHeight() + 8.0f});
    }
    if (!panel.buttons.empty()) {
        ImGui::SeparatorText(trf("Commands for %s", name.c_str()).c_str());
        button_row(panel);
    }
    if (!panel.note.empty()) ui::wrapped_hint(panel.note.c_str());
    if (!panel.history.empty()) {
        ImGui::Spacing();
        ImGui::SeparatorText(trf("History of %s", name.c_str()).c_str());
        if (ImGui::BeginTable("##history", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn(tr("Time"), ImGuiTableColumnFlags_WidthFixed, 80.0f);
            ImGui::TableSetupColumn(tr("Event"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (const auto& h : panel.history) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(h.time.c_str());
                ImGui::TableNextColumn();
                ui::wrapped_text(h.text.c_str());
            }
            ImGui::EndTable();
        }
    }
}

} // namespace openrts::dispatch
