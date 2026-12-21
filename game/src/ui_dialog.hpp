#pragma once

#include <imgui.h>

#include <openrts/ui/fonts.hpp>

namespace openrts::game::dialogs {

// The launcher's large dialogue: a header with the title and a close cross, a
// body, and a footer row of actions at the bottom.  Both editors use it so
// their confirmations look the same.
inline bool begin_dialogue(const char* id, const char* title, const ImVec2 size, bool& closed) {
    closed = false;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2{0.5f, 0.5f});
    ImGui::SetNextWindowSize(size, ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) return false;

    constexpr float header = 48.0f;
    constexpr ImU32 title_colour = IM_COL32(245, 247, 250, 255);
    constexpr ImU32 cross_colour = IM_COL32(158, 164, 176, 255);
    constexpr ImU32 line_colour = IM_COL32(255, 255, 255, 24);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    draw->AddRectFilled(origin, ImVec2{origin.x + size.x, origin.y + header}, IM_COL32(23, 24, 28, 255),
                        ImGui::GetStyle().WindowRounding, ImDrawFlags_RoundCornersTop);
    draw->AddLine(ImVec2{origin.x, origin.y + header}, ImVec2{origin.x + size.x, origin.y + header}, line_colour);
    draw->AddText(ui::heading_font(), 18.0f, ImVec2{origin.x + 24.0f, origin.y + 15.0f}, title_colour, title);

    ImGui::SetCursorScreenPos(ImVec2{origin.x + size.x - 42.0f, origin.y + 9.0f});
    ImGui::InvisibleButton("##dialogue_close", ImVec2{30.0f, 30.0f});
    draw->AddText(ui::body_font(), 20.0f, ImVec2{origin.x + size.x - 33.0f, origin.y + 12.0f},
                  ImGui::IsItemHovered() ? title_colour : cross_colour, "×");
    if (ImGui::IsItemClicked()) {
        closed = true;
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        closed = true;
        ImGui::CloseCurrentPopup();
    }

    ImGui::Indent(16.0f);
    ImGui::SetCursorScreenPos(ImVec2{origin.x + 24.0f, origin.y + header + 20.0f});
    return true;
}

// The footer's separator and the position of its right-aligned buttons.
inline void dialogue_actions(const ImVec2 size, const float buttons_width) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    const float footer = origin.y + size.y - 78.0f;
    draw->AddLine(ImVec2{origin.x, footer}, ImVec2{origin.x + size.x, footer}, IM_COL32(255, 255, 255, 24));
    ImGui::SetCursorScreenPos(ImVec2{origin.x + size.x - 16.0f - buttons_width, origin.y + size.y - 66.0f});
}

inline void dialogue_text_wrap(const ImVec2 size) { ImGui::PushTextWrapPos(size.x - 48.0f); }

// Puts the next line back on the body's left axis (24 px from the window edge).
inline void dialogue_align() {
    ImGui::SetCursorScreenPos(ImVec2{ImGui::GetWindowPos().x + 24.0f, ImGui::GetCursorScreenPos().y});
}

inline void end_dialogue() {
    ImGui::Unindent(16.0f);
    ImGui::EndPopup();
}

} // namespace openrts::game::ui
