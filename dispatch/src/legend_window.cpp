// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Справка › Условные обозначения: a switch's states (screen 17), each drawn
// on the same piece of the station by the diagram's own code: a short name
// and the one sign that tells it (the dispatcher among the testers,
// 2026-12-14: «просто стрелка прямо», no paragraphs).

#include <openrts/dispatch/console.hpp>

#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using ui::tr;

namespace {

struct Cell {
    const char* title;
    const char* chip;
    Tone tone;
    const char* sign;
};

// The state of switch 9 (and of the station around it) each cell shows.
diagram::LiveState cell_state(const diagram::Layout& layout, const int i) {
    diagram::LiveState s;
    diagram::SwitchState nine;
    switch (i) {
    case 0: nine.position = diagram::SwitchPosition::plus; break;
    case 1: nine.position = diagram::SwitchPosition::minus; break;
    case 2: nine.position = diagram::SwitchPosition::moving; break;
    case 3: nine.position = diagram::SwitchPosition::no_control; break;
    case 4:
        if (const auto* route = layout.find_route("Н-3П")) s.set_route(*route);
        break;
    case 5:
        nine.position = diagram::SwitchPosition::minus;
        nine.blocked = true;
        break;
    case 6: s.occupied.insert("9СП"); break;
    case 7: nine.local = true; break;
    case 8: nine.position = diagram::SwitchPosition::trailed; break;
    default: break;
    }
    if (i != 4) s.switches["9"] = nine;
    s.signals["Н"].aspect = i == 4 ? diagram::Aspect::two_yellow : diagram::Aspect::red;
    return s;
}

} // namespace

void switch_legend_window(const diagram::Layout& layout, const Fonts& fonts, const double time, const bool still) {
    if (!ImGui::Begin(switch_legend_name().c_str(), nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        return;
    }
    const Cell cells[] = {
        {tr("Switch straight (plus)"), tr("plus"), Tone::neutral, tr("the straight way joined, a gap on the branch")},
        {tr("Switch to the branch (minus)"), tr("minus"), Tone::neutral, tr("the branch joined, a gap on the straight way")},
        {tr("Being thrown"), tr("being thrown"), Tone::neutral, tr("a gap on both ways")},
        {tr("No control"), tr("no control"), Tone::error, tr("a red circle with «!»; occupied: both branches red")},
        {tr("Locked by a route"), tr("in a route"), Tone::ok, tr("the route's band runs over the switch")},
        {tr("Locked by the DSP (ИЗ)"), tr("blocked by the DSP"), Tone::blocked, tr("the position as usual, a red frame over it")},
        {tr("Occupied"), tr("occupied"), Tone::error, tr("red the way the switch stands, the other branch grey")},
        {tr("Local control"), tr("local"), Tone::local, tr("a key by the number")},
        {tr("Trailed"), tr("trailed"), Tone::error, tr("as «No control»; the protocol says it is trailed")},
    };
    ui::wrapped_hint(tr("Switch 9 at the Н throat. Strokes across the tracks are insulated joints; the stroke along the track at "
                        "the switch is its normal (plus) position."));
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float gap = 10.0f;
    const float cw = (avail.x - 2 * gap) / 3;
    const float ch = (avail.y - 2 * gap) / 3;
    const float fh = ImGui::GetFrameHeight();
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    for (int i = 0; i < 9; ++i) {
        const auto& cell = cells[i];
        const float x0 = origin.x + static_cast<float>(i % 3) * (cw + gap);
        const float y0 = origin.y + static_cast<float>(i / 3) * (ch + gap);
        const ImRect box{{x0, y0}, {x0 + cw, y0 + ch}};
        list->AddRectFilled(box.Min, box.Max, diagram::mix(ImGui::GetColorU32(ImGuiCol_FrameBg), window, 0.75f), 3.0f);
        list->AddRect(box.Min, box.Max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
        list->PushClipRect(box.Min, box.Max, true);
        number_mark(list, x0 + 18, y0 + 17, i + 1);
        ImGui::PushFont(fonts.heading);
        const float th = ImGui::GetTextLineHeight();
        list->AddText(fonts.heading, fonts.heading->FontSize, {x0 + 36, y0 + 17 - th / 2}, ImGui::GetColorU32(ImGuiCol_Text), cell.title);
        ImGui::PopFont();
        ImGui::SetCursorScreenPos({x0, y0 + 7});
        chip({cell.chip, cell.tone, {}}, x0 + cw - 10);
        list->PopClipRect();
        // The piece of the station around switch 9, filling the cell.
        const ImRect frag{{x0 + 8, y0 + 34}, {x0 + cw - 8, y0 + ch - fh - 14}};
        diagram::DrawOptions options;
        const double half = static_cast<double>(frag.GetWidth() / frag.GetHeight()) * 4.66 / 2;
        // Switch 9 and the exits (x 18) with their names.
        options.view = std::array<double, 4>{12.8 - half, -3.62, 12.8 + half, 1.04};
        options.platforms = false;
        options.stretches = false;
        options.track_numbers = false;
        options.still = still;
        options.time = time;
        options.background = IM_COL32(13, 14, 17, 255);
        options.fonts = &fonts.diagram;
        list->AddRectFilled(frag.Min, frag.Max, options.background);
        diagram::draw(list, frag, layout, cell_state(layout, i), options);
        list->AddRect(frag.Min, frag.Max, diagram::mix(ImGui::GetColorU32(ImGuiCol_Border), window, 0.4f));
        list->PushClipRect(box.Min, box.Max, true);
        list->AddText({x0 + 12, box.Max.y - fh / 2 - 7 - ImGui::GetTextLineHeight() / 2}, ImGui::GetColorU32(ImGuiCol_Text), cell.sign);
        list->PopClipRect();
    }
    ImGui::SetCursorScreenPos({origin.x, origin.y + avail.y - 1.0f});
    ImGui::Dummy({1.0f, 1.0f});
    ImGui::End();
}

} // namespace openrts::dispatch
