// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// АРМ ДСП: the route queue (screen 13) and the journal (screen 37) under the
// diagram (screen 01).

#include <openrts/dispatch/console.hpp>

#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <string>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using ui::tr;
using ui::trf;

namespace {

bool contains(const std::string& text, const std::string& search) {
    return search.empty() || ui::search_form(text).find(ui::search_form(search)) != std::string::npos;
}

} // namespace

void queue_window(Console& console) {
    if (!ImGui::Begin(queue_window_name(console).c_str())) {
        ImGui::End();
        return;
    }
    static int whose = 0;
    static bool waiting_only = false;
    ImGui::RadioButton(tr("All"), &whose, 0);
    ImGui::SameLine();
    ImGui::RadioButton(tr("Mine"), &whose, 1);
    ImGui::SameLine();
    ImGui::RadioButton(tr("Automation##whose"), &whose, 2);
    ImGui::SameLine(0.0f, 18.0f);
    ImGui::Checkbox(tr("Waiting only"), &waiting_only);
    {
        const char* order = tr("the list's order is the queue's");
        const float w = ImGui::CalcTextSize(order).x;
        const float right = ImGui::GetWindowContentRegionMax().x;
        ImGui::SameLine();
        if (ImGui::GetCursorPosX() + w + 8.0f < right) {
            ImGui::SetCursorPosX(right - w);
            ImGui::TextDisabled("%s", order);
        } else {
            ImGui::NewLine();
        }
    }
    const float bottom = ImGui::GetFrameHeightWithSpacing() + 2.0f;
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (ImGui::BeginTable("##queue", 6, flags, {0.0f, std::max(60.0f, ImGui::GetContentRegionAvail().y - bottom)})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("№", ImGuiTableColumnFlags_WidthFixed, 26.0f);
        ImGui::TableSetupColumn(tr("Route"), ImGuiTableColumnFlags_WidthFixed, 122.0f);
        ImGui::TableSetupColumn(tr("Train"), ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableSetupColumn(tr("Route state"), ImGuiTableColumnFlags_WidthFixed, 156.0f);
        ImGui::TableSetupColumn(tr("What is done / why it waits"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Set by"), ImGuiTableColumnFlags_WidthFixed, 148.0f);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < console.queue.size(); ++i) {
            const auto& row = console.queue[i];
            const bool is_automation = console.live ? row.automatic : row.by == tr("automation");
            if (whose == 1 && is_automation) continue;
            if (whose == 2 && !is_automation) continue;
            if (waiting_only && !(console.live ? row.waiting : row.state.tone == Tone::info)) continue;
            ImGui::TableNextRow(ImGuiTableRowFlags_None, 30.0f);
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(i));
            const bool chosen = console.queue_selected == static_cast<int>(i);
            if (ImGui::Selectable(std::to_string(i + 1).c_str(), chosen, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                                  {0.0f, 26.0f}))
                console.queue_selected = static_cast<int>(i);
            ImGui::PopID();
            ImGui::TableNextColumn();
            ui::wrapped_text(row.route.c_str()); // «Выезд за Н: Ч5, путь I» is longer than the column
            ImGui::TableNextColumn();
            if (row.train.number.empty()) {
                ImGui::TextDisabled("—");
            } else {
                auto* list = ImGui::GetWindowDrawList();
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const auto box = diagram::draw_train_badge(list, {p.x, p.y + 1.0f}, row.train, nullptr, 14.0f, IM_COL32(12, 13, 16, 255), false, true);
                ImGui::Dummy({box.GetWidth(), box.GetHeight()});
            }
            ImGui::TableNextColumn();
            chip(row.state);
            ImGui::TableNextColumn();
            ui::wrapped_text(row.why.c_str());
            ImGui::TableNextColumn();
            ui::wrapped_text(row.by.c_str()); // «игрок … с карты (поезд № 2001)» is longer than the column
        }
        ImGui::EndTable();
    }
    // The chosen route's commands.
    const bool any = console.queue_selected >= 0 && console.queue_selected < static_cast<int>(console.queue.size());
    if (any) {
        const auto& row = console.queue[static_cast<std::size_t>(console.queue_selected)];
        ImGui::TextDisabled("%s", trf("Chosen: %d. %s", console.queue_selected + 1, row.route.c_str()).c_str());
    } else {
        ImGui::TextDisabled("%s", tr("Nothing chosen"));
    }
    if (console.live) {
        // In work the list is the interlocking's: the buttons only ask.
        const auto* row = any ? &console.queue[static_cast<std::size_t>(console.queue_selected)] : nullptr;
        ImGui::BeginDisabled(!any);
        // A button chooses the command; pressed again it confirms it (as RMB on the diagram does), and says so.
        const bool cancel_chosen = any && console.queue_pending == 1;
        const bool auto_chosen = any && console.queue_pending == 2;
        const char* cancel = cancel_chosen ? tr("Confirm the cancel (or RMB on the diagram)")
                             : row && row->waiting ? tr("Remove from the queue") : tr("Cancel the route");
        ui::same_line_for(cancel);
        if (cancel_chosen) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool cancel_pressed = ImGui::Button(cancel);
        if (cancel_chosen) ImGui::PopStyleColor();
        if (cancel_pressed && any) console.actions.push_back(cancel_chosen ? std::string("desk.confirm") : "queue.cancel:" + std::to_string(console.queue_selected));
        const char* auto_working = auto_chosen ? tr("Confirm the auto working (or RMB on the diagram)")
                                   : row && row->auto_working ? tr("Auto working: switch off") : tr("Auto working: switch on");
        ui::same_line_for(auto_working);
        if (auto_chosen) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool auto_pressed = ImGui::Button(auto_working);
        if (auto_chosen) ImGui::PopStyleColor();
        if (auto_pressed && any) console.actions.push_back(auto_chosen ? std::string("desk.confirm") : "queue.auto:" + std::to_string(console.queue_selected));
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!any || console.queue_selected == 0);
    if (ImGui::Button(tr("Up"))) {
        std::swap(console.queue[static_cast<std::size_t>(console.queue_selected)], console.queue[static_cast<std::size_t>(console.queue_selected - 1)]);
        --console.queue_selected;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!any || console.queue_selected + 1 >= static_cast<int>(console.queue.size()));
    if (ImGui::Button(tr("Down"))) {
        std::swap(console.queue[static_cast<std::size_t>(console.queue_selected)], console.queue[static_cast<std::size_t>(console.queue_selected + 1)]);
        ++console.queue_selected;
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!any);
    ui::same_line_for(tr("Hold"));
    ImGui::Button(tr("Hold"));
    ui::same_line_for(tr("Remove from the queue"));
    if (ImGui::Button(tr("Remove from the queue")) && any) {
        console.queue.erase(console.queue.begin() + console.queue_selected);
        console.queue_selected = -1;
    }
    ImGui::EndDisabled();
    ImGui::End();
}

void journal_window(Console& console) {
    if (!panels().journal) return;
    if (!begin_panel(journal_window_name().c_str(), panels().journal)) {
        ImGui::End();
        return;
    }
    static int kind = 0;
    static char search[128] = "";
    const char* kinds[] = {tr("all"), tr("commands"), tr("the server"), tr("the DNC")};
    ImGui::SetNextItemWidth(190.0f);
    if (ImGui::BeginCombo("##kind", trf("Messages: %s", kinds[kind]).c_str())) {
        for (int i = 0; i < 4; ++i)
            if (ImGui::Selectable(kinds[i], kind == i)) kind = i;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", tr("search the protocol..."), search, sizeof search);
    // Two columns, as the dispatcher's messages window (протокол): the date and time, the message. A message from
    // someone else than this ДСП or the interlocking names him at its start.
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("##journal", 2, flags)) {
        const std::string when_sample = console.date.empty() ? std::string("00:00:00") : console.date + " 00:00:00";
        const float when_w = std::max(ImGui::CalcTextSize(when_sample.c_str()).x, ImGui::CalcTextSize(tr("Date and time")).x) +
                             ImGui::GetStyle().CellPadding.x * 2.0f + 4.0f;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Date and time"), ImGuiTableColumnFlags_WidthFixed, when_w);
        ImGui::TableSetupColumn(tr("Message"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGuiTable* table = ImGui::GetCurrentTable();
        int index = -1;
        for (const auto& row : console.journal) {
            ++index;
            const bool command = row.who == tr("DSP");
            const bool server = row.who == tr("Server");
            if ((kind == 1 && !command) || (kind == 2 && !server) || (kind == 3 && row.who != tr("DNC"))) continue;
            if (!contains(row.text, search) && !contains(row.who, search)) continue;
            const std::string when = console.date.empty() ? row.time : console.date + " " + row.time;
            const std::string message = (command || server || row.who.empty()) ? row.text : row.who + ": " + row.text;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (row.tone == Tone::disabled) ImGui::TextDisabled("%s", when.c_str());
            else ImGui::TextUnformatted(when.c_str());
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(row.tone));
            ui::wrapped_text(message.c_str());
            ImGui::PopStyleColor();
            if (index == console.journal_selected) { // the row a screen of the plan speaks of: framed
                ImGui::TableEndRow(table);
                const ImU32 colour = row.tone == Tone::normal || row.tone == Tone::disabled ? diagram::colour("selected") : tone_colour(row.tone);
                ImGui::GetWindowDrawList()->AddRect({table->OuterRect.Min.x + 1.0f, table->RowPosY1}, {table->OuterRect.Max.x - 1.0f, table->RowPosY2},
                                                    colour, 0.0f, 0, 1.5f);
            }
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

} // namespace openrts::dispatch
