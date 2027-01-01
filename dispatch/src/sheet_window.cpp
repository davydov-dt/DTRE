// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A printed sheet before it is printed (hump_desk.hpp, SheetWindow): its pages as they will be on the paper.

#include <openrts/dispatch/hump_desk.hpp>

#include <openrts/core/user_data.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>

#include <imgui.h>

namespace openrts::dispatch {

using ui::tr;
using ui::trf;

namespace {

void draw_page(ImDrawList* list, const ImVec2 at, const float scale, const SheetDocument& document, const SheetPage& page, const SheetFont& font) {
    const ImVec2 end{at.x + static_cast<float>(document.width) * scale, at.y + static_cast<float>(document.height) * scale};
    list->AddRectFilled({at.x + 3.0f, at.y + 3.0f}, {end.x + 3.0f, end.y + 3.0f}, IM_COL32(0, 0, 0, 90));
    list->AddRectFilled(at, end, IM_COL32_WHITE);
    const auto point = [&](const double x, const double y) { return ImVec2{at.x + static_cast<float>(x) * scale, at.y + static_cast<float>(y) * scale}; };
    constexpr ImU32 ink = IM_COL32(18, 18, 18, 255);
    for (const auto& l : page.lines) {
        auto a = point(l.x0, l.y0), b = point(l.x1, l.y1);
        a = {std::floor(a.x), std::floor(a.y) + 0.5f};
        b = {std::floor(b.x), std::floor(b.y) + 0.5f};
        list->AddLine(a, b, ink, std::max(1.0f, static_cast<float>(l.width) * scale));
    }
    for (const auto& t : page.texts) {
        const double em = t.size_pt * millimetres_a_point * static_cast<double>(scale);
        const auto size = static_cast<float>(em * font.height_em());
        ImFont* face = diagram::sans_font(size);
        auto pen = point(t.x, t.y);
        pen.y = std::floor(pen.y - static_cast<float>(em * font.ascent_em()) + 0.5f);
        double x = pen.x;
        // Letter by letter where the sheet has them, as on the paper.
        for (const auto c : sheet_characters(t.text)) {
            face->RenderChar(list, size, {static_cast<float>(x), pen.y}, ink, static_cast<ImWchar>(c));
            x += font.advance_em(c) * em;
        }
    }
}

} // namespace

void SheetWindow::make(const HumpSheetData& data) {
    if (made_of_ && made_of_->first == kind_ && made_of_->second == data) return;
    made_of_ = {kind_, data};
    document_ = hump_sheet(kind_, data, *SheetFont::system());
}

void SheetWindow::save(const HumpSheetData& data) {
    make(data);
    said_.clear();
    std::string error;
    const auto path = save_sheet_pdf(document_, *SheetFont::system(), core::find_user_data_directory() / "sheets", error);
    said_error_ = path.empty();
    const auto words = path.u8string();
    said_ = path.empty() ? error : trf("Saved: %s", reinterpret_cast<const char*>(words.c_str()));
}

void SheetWindow::draw(const HumpSheetData& data, const Fonts& fonts) {
    make(data);
    const auto* screen = ImGui::GetMainViewport();
    const ImVec2 size{std::min(900.0f, screen->WorkSize.x * 0.9f), screen->WorkSize.y * 0.92f};
    ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos({screen->WorkPos.x + (screen->WorkSize.x - size.x) / 2, screen->WorkPos.y + (screen->WorkSize.y - size.y) / 2}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints({360.0f, 240.0f}, {FLT_MAX, FLT_MAX});
    if (std::exchange(front_, false)) ImGui::SetNextWindowFocus();
    if (!begin_floating((std::string(kind_ == HumpSheet::cuts ? tr("Print: the sorting list") : tr("Print: the cars' and sorting list")) + "###sheet").c_str(), &open_, ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    const auto font = SheetFont::system();
    const bool busy = printer_.busy();
    ImGui::PushFont(fonts.bold);
    ImGui::BeginDisabled(!SheetPrinter::there() || busy || data.cuts.empty());
    if (ImGui::Button(!SheetPrinter::there() ? tr("Printing is only on Windows") : busy ? tr("The printing window is open...") : tr("Print it..."))) {
        said_.clear();
        printer_.print(document_, font, screen->PlatformHandleRaw);
    }
    ImGui::EndDisabled();
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::BeginDisabled(data.cuts.empty());
    if (ImGui::Button(tr("Save as PDF"))) save(data);
    ImGui::EndDisabled();
    bool error = said_error_;
    const auto said = said_.empty() ? printer_.said(error) : said_;
    if (!said.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(error ? Tone::error : Tone::ok));
        ui::wrapped_text(said.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(96, 100, 106, 255));
    if (ImGui::BeginChild("##pages", {0.0f, 0.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        constexpr float margin = 14.0f;
        // As wide as the window, but never so small that the smallest letters cannot be read.
        const float scale = std::clamp((ImGui::GetContentRegionAvail().x - margin * 2.0f) / static_cast<float>(document_.width), 3.2f, 6.0f);
        const ImVec2 paper{static_cast<float>(document_.width) * scale, static_cast<float>(document_.height) * scale};
        const float left = std::max(margin, (ImGui::GetContentRegionAvail().x - paper.x) / 2.0f);
        for (const auto& page : document_.pages) {
            const auto at = ImGui::GetCursorScreenPos();
            ImGui::Dummy({paper.x + margin * 2.0f, paper.y + margin * 1.5f});
            if (ImGui::IsItemVisible()) draw_page(ImGui::GetWindowDrawList(), {std::floor(at.x + left), std::floor(at.y + margin)}, scale, document_, page, *font);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::End();
}

} // namespace openrts::dispatch
