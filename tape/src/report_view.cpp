// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/tape/report_view.hpp>

#include <openrts/tape/files.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdio>

#include <imgui.h>

namespace openrts::tape {
namespace {

using ui::tr;
using ui::trf;

constexpr ImVec4 violation_colour{1.0f, 0.45f, 0.40f, 1.0f};
constexpr ImVec4 remark_colour{0.95f, 0.65f, 0.2f, 1.0f};

void verdict(const TapeReport& report) {
    const bool bad = report.violations > 0;
    const bool some = bad || report.remarks > 0;
    if (some) ImGui::PushStyleColor(ImGuiCol_Text, bad ? violation_colour : remark_colour);
    ImGui::TextUnformatted(report_verdict(report).c_str());
    if (some) ImGui::PopStyleColor();
}

} // namespace

void draw_report(const TapeReport& report, bool& all, const float height) {
    ui::wrapped_text(report_figures(report).c_str());
    verdict(report);
    ui::wrapped_checkbox(tr("The facts too"), &all);
    std::vector<const ReportFinding*> shown;
    for (const auto& f : report.findings)
        if (all || f.weight != Severity::note) shown.push_back(&f);
    if (shown.empty()) return;
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                      ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    const float font = ImGui::GetFontSize();
    if (!ImGui::BeginTable("##tape_report", 5, flags, ImVec2(0.0f, height > 0.0f ? height : std::max(ImGui::GetContentRegionAvail().y, font * 7.0f)))) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn(tr("time"), ImGuiTableColumnFlags_WidthFixed, font * 5.0f);
    ImGui::TableSetupColumn(tr("where"), ImGuiTableColumnFlags_WidthFixed, font * 8.0f);
    ImGui::TableSetupColumn(tr("rule"), ImGuiTableColumnFlags_WidthFixed, font * 14.0f);
    ImGui::TableSetupColumn(tr("value"), ImGuiTableColumnFlags_WidthFixed, font * 7.5f);
    ImGui::TableSetupColumn(tr("what"), ImGuiTableColumnFlags_WidthFixed, font * 34.0f);
    ImGui::TableHeadersRow();
    for (const auto* f : shown) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const bool coloured = f->weight != Severity::note;
        if (coloured) ImGui::PushStyleColor(ImGuiCol_Text, f->weight == Severity::violation ? violation_colour : remark_colour);
        ImGui::TextUnformatted(f->clock >= 0 ? clock_text(f->clock).c_str() : "");
        if (coloured) ImGui::PopStyleColor();
        ImGui::TableSetColumnIndex(1);
        ui::wrapped_text(f->place.c_str());
        ImGui::TableSetColumnIndex(2);
        ui::wrapped_text(f->rule.c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::TextUnformatted(f->value.c_str());
        ImGui::TableSetColumnIndex(4);
        ui::wrapped_text(f->text.c_str());
    }
    ImGui::EndTable();
    if (report.left_out > 0) ImGui::TextUnformatted(trf("and %u more", static_cast<unsigned>(report.left_out)).c_str());
}

void draw_handed_tapes(const std::span<const HandedTape> tapes, std::uint32_t& chosen, bool& all) {
    const HandedTape* picked = nullptr;
    for (const auto& t : tapes)
        if (t.id == chosen) picked = &t;
    const float font = ImGui::GetFontSize();
    const float left = ImGui::GetContentRegionAvail().y;
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("##tapes_handed_in", 5, flags, ImVec2(0.0f, picked ? std::max(left * 0.35f, font * 6.0f) : std::max(left, font * 6.0f)))) {
        ImGui::TableSetupScrollFreeze(1, 1);
        ImGui::TableSetupColumn(tr("came"));
        ImGui::TableSetupColumn(tr("driver"));
        ImGui::TableSetupColumn(tr("train"));
        ImGui::TableSetupColumn(tr("found"));
        ImGui::TableSetupColumn(tr("run"));
        ImGui::TableHeadersRow();
        for (const auto& t : tapes) {
            if (!t.report) continue;
            ImGui::PushID(static_cast<int>(t.id));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(t.when.c_str(), t.id == chosen, ImGuiSelectableFlags_SpanAllColumns)) chosen = t.id == chosen ? 0 : t.id;
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(t.driver.c_str());
            ImGui::TableNextColumn();
            if (t.train_number != 0) ImGui::Text("%u", static_cast<unsigned>(t.train_number));
            ImGui::TableNextColumn();
            verdict(*t.report);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(report_figures(*t.report).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!picked || !picked->report) return;
    ImGui::Separator();
    ImGui::TextUnformatted((picked->train_number != 0 ? trf("%s, train %u", picked->driver.c_str(), static_cast<unsigned>(picked->train_number)) : picked->driver).c_str());
    draw_report(*picked->report, all);
}

} // namespace openrts::tape
