// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The start menu's look and its forms, shared by the menus drawn with ImGui
// (openrts_game's launcher, openrts-zds-convert's window).

#ifdef OPENRTS_HAS_IMGUI
#include <cfloat>

#include <imgui.h>

namespace openrts::viewer::menu {

// The menu's look, pushed around its window only: the home page's dark cards
// with their light hairline and big rounded corners, white accents, no blue.
class MenuStyle {
public:
    MenuStyle() {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24.0f, 18.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {12.0f, 7.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {10.0f, 8.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 22.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 18.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 10.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {10.0f, 7.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, 10.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 22.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
        colour(ImGuiCol_WindowBg, {0.039f, 0.047f, 0.063f, 1.0f});
        colour(ImGuiCol_ChildBg, {0.090f, 0.094f, 0.110f, 1.0f});
        colour(ImGuiCol_PopupBg, {0.090f, 0.094f, 0.110f, 0.99f});
        colour(ImGuiCol_TitleBg, {0.090f, 0.094f, 0.110f, 1.0f});
        colour(ImGuiCol_TitleBgActive, {0.118f, 0.125f, 0.145f, 1.0f});
        colour(ImGuiCol_Border, {1.0f, 1.0f, 1.0f, 0.12f});
        colour(ImGuiCol_FrameBg, {1.0f, 1.0f, 1.0f, 0.05f});
        colour(ImGuiCol_FrameBgHovered, {1.0f, 1.0f, 1.0f, 0.09f});
        colour(ImGuiCol_FrameBgActive, {1.0f, 1.0f, 1.0f, 0.13f});
        colour(ImGuiCol_Header, {1.0f, 1.0f, 1.0f, 0.10f});
        colour(ImGuiCol_HeaderHovered, {1.0f, 1.0f, 1.0f, 0.14f});
        colour(ImGuiCol_HeaderActive, {1.0f, 1.0f, 1.0f, 0.18f});
        colour(ImGuiCol_Button, {1.0f, 1.0f, 1.0f, 0.08f});
        colour(ImGuiCol_ButtonHovered, {1.0f, 1.0f, 1.0f, 0.14f});
        colour(ImGuiCol_ButtonActive, {1.0f, 1.0f, 1.0f, 0.20f});
        colour(ImGuiCol_CheckMark, {0.96f, 0.97f, 0.98f, 1.0f});
        colour(ImGuiCol_SliderGrab, {0.82f, 0.84f, 0.88f, 1.0f});
        colour(ImGuiCol_SliderGrabActive, {1.0f, 1.0f, 1.0f, 1.0f});
        colour(ImGuiCol_TableHeaderBg, {0.10f, 0.105f, 0.12f, 1.0f});
        colour(ImGuiCol_TableRowBg, {0.0f, 0.0f, 0.0f, 0.0f});
        colour(ImGuiCol_TableRowBgAlt, {1.0f, 1.0f, 1.0f, 0.03f});
        colour(ImGuiCol_Separator, {1.0f, 1.0f, 1.0f, 0.09f});
        colour(ImGuiCol_Text, {0.961f, 0.969f, 0.980f, 1.0f});
        colour(ImGuiCol_TextDisabled, {0.620f, 0.643f, 0.690f, 1.0f});
        colour(ImGuiCol_Tab, {0.08f, 0.085f, 0.10f, 1.0f});
        colour(ImGuiCol_TabHovered, {1.0f, 1.0f, 1.0f, 0.10f});
        colour(ImGuiCol_TabSelected, {1.0f, 1.0f, 1.0f, 0.14f});
        colour(ImGuiCol_TabSelectedOverline, {0.96f, 0.97f, 0.98f, 1.0f});
        colour(ImGuiCol_TabDimmed, {0.08f, 0.085f, 0.10f, 1.0f});
        colour(ImGuiCol_TabDimmedSelected, {1.0f, 1.0f, 1.0f, 0.14f});
        colour(ImGuiCol_TabDimmedSelectedOverline, {0.96f, 0.97f, 0.98f, 1.0f});
        colour(ImGuiCol_TextSelectedBg, {1.0f, 1.0f, 1.0f, 0.25f});
        colour(ImGuiCol_NavCursor, {1.0f, 1.0f, 1.0f, 0.85f});
        colour(ImGuiCol_ScrollbarBg, {0.0f, 0.0f, 0.0f, 0.18f});
        colour(ImGuiCol_ScrollbarGrab, {1.0f, 1.0f, 1.0f, 0.18f});
        colour(ImGuiCol_ScrollbarGrabHovered, {1.0f, 1.0f, 1.0f, 0.28f});
        colour(ImGuiCol_ScrollbarGrabActive, {1.0f, 1.0f, 1.0f, 0.38f});
        colour(ImGuiCol_PlotHistogram, {0.96f, 0.97f, 0.98f, 1.0f});
        colour(ImGuiCol_DragDropTarget, {0.96f, 0.97f, 0.98f, 0.90f});
        colour(ImGuiCol_ModalWindowDimBg, {0.02f, 0.025f, 0.035f, 0.78f});
    }
    ~MenuStyle() {
        ImGui::PopStyleColor(colours_);
        ImGui::PopStyleVar(14);
    }
    MenuStyle(const MenuStyle&) = delete;
    MenuStyle& operator=(const MenuStyle&) = delete;

private:
    void colour(const ImGuiCol which, const ImVec4& value) {
        ImGui::PushStyleColor(which, value);
        ++colours_;
    }
    int colours_ = 0;
};

// A row of a form: the label on the left, the control filling the rest.
inline void form_row(const char* label) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    // Wrapped at the label column's edge (a long one, a narrow window: cut
    // off before; testers 2026-11-30).
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(label);
    ImGui::PopTextWrapPos();
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

[[nodiscard]] inline bool begin_form(const char* id, const float label_width) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) return false;
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, label_width);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

// What a choice means, on the screen under it (dim, wrapped), not only in a
// tooltip.
inline void hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

// Something to fix before going on (amber, wrapped).
inline void warning(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95f, 0.80f, 0.45f, 1.0f});
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

inline constexpr auto panel_flags = ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;

} // namespace openrts::viewer::menu
#endif
