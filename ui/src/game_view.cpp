// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/ui/game_view.hpp>

#include <imgui_internal.h>

#include <algorithm>

namespace openrts::ui {

namespace {

struct State {
    bool set = false;
    GameView view;
    ImDrawList* panel_list = nullptr;
    int frame = -1;          // ImGui's frame the view was set in
    int foreground_clip = -1; // the frame the foreground list got its clip
    int covered = -1;         // the frame a menu covers the game (set_game_covered)
    ImGuiID dock_class = 0;
};

State& state() {
    static State s;
    return s;
}

// Never drawn: the game's lines and texts while its picture is not shown.
ImDrawList* unseen_list() {
    static ImDrawList list(ImGui::GetDrawListSharedData());
    static int frame = -1;
    if (frame != ImGui::GetFrameCount()) {
        frame = ImGui::GetFrameCount();
        list._Data = ImGui::GetDrawListSharedData();
        list._ResetForNewFrame();
        list.PushTextureID(ImGui::GetIO().Fonts->TexID);
        list.PushClipRect({0.0f, 0.0f}, {0.0f, 0.0f}, false);
    }
    return &list;
}

bool shown(const State& s) {
    return !s.set || s.frame == ImGui::GetFrameCount();
}

// One of the editor's: of its dock class, or docked in its dock space.
bool editors(const ImGuiWindow* window, const ImGuiID dock_class) {
    return window->WindowClass.ClassId == dock_class || window->DockNode != nullptr;
}

} // namespace

bool game_shown() {
    return shown(state());
}

int game_windows_start() {
    return GImGui->WindowsActiveCount;
}

void game_windows_end(const int start) {
    const auto& s = state();
    if (shown(s)) return;
    ImGuiContext& g = *GImGui;
    for (ImGuiWindow* window : g.Windows) {
        // The roots begun since the mark (a child goes with its root; a
        // docked window is a child of the editor's dock space).
        if (window->LastFrameActive != g.FrameCount || window->BeginOrderWithinContext < start) continue;
        if (window->Flags & ImGuiWindowFlags_ChildWindow) continue;
        // A tooltip, popup or menu opened from the editor's windows (the
        // map's) stays; a window of the game's begun inside one of them
        // (the lamp gizmo, inside the inspector's) does not.
        constexpr ImGuiWindowFlags opened = ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_ChildMenu;
        bool keep = editors(window, s.dock_class);
        for (const ImGuiWindow* from = window; from && !keep && (from->Flags & opened); from = from->ParentWindowInBeginStack) {
            const ImGuiWindow* parent = from->ParentWindowInBeginStack;
            // Its window's root: a docked window's own, not crossing the dock.
            keep = parent && (editors(parent, s.dock_class) || (parent->RootWindow && editors(parent->RootWindow, s.dock_class)));
        }
        if (!keep) window->Hidden = true;
    }
}

GameView game_view() {
    const auto& s = state();
    if (s.set) return s.view;
    return {.pos = {0.0f, 0.0f}, .size = ImGui::GetIO().DisplaySize};
}

bool game_in_panel() {
    return state().set;
}

void set_game_view(const GameView& view, ImDrawList* panel_list) {
    auto& s = state();
    s.set = true;
    s.view = view;
    s.panel_list = panel_list;
    s.frame = ImGui::GetFrameCount();
    // The panel's list after its window ended: from here on clipped to the picture.
    if (panel_list) panel_list->PushClipRect(view.pos, view.bottom_right(), false);
}

void clear_game_view() {
    auto& s = state();
    s.set = false;
    s.panel_list = nullptr;
}

ImDrawList* game_foreground() {
    auto& s = state();
    if (!shown(s)) return unseen_list();
    // The map editor: the panel's own list, over the picture and its
    // window's items, under the editor's menus, popups and windows (on the
    // foreground list the frame rate covered its menus, 2026-12-05).
    if (s.set && s.panel_list && s.frame == ImGui::GetFrameCount()) return s.panel_list;
    // The game's menu over it: under every window (and the menu's dimming).
    if (s.covered == ImGui::GetFrameCount()) return ImGui::GetBackgroundDrawList();
    ImDrawList* list = ImGui::GetForegroundDrawList();
    // Once a frame (the list is new each frame): the picture's clip.
    if (s.set && s.foreground_clip != ImGui::GetFrameCount()) {
        list->PushClipRect(s.view.pos, s.view.bottom_right(), false);
        s.foreground_clip = ImGui::GetFrameCount();
    }
    return list;
}

ImDrawList* game_background() {
    auto& s = state();
    if (!shown(s)) return unseen_list();
    if (s.set && s.panel_list && s.frame == ImGui::GetFrameCount()) return s.panel_list;
    return ImGui::GetBackgroundDrawList();
}

void set_game_covered() {
    state().covered = ImGui::GetFrameCount();
}

void set_dock_class(const ImGuiID id) {
    state().dock_class = id;
}

bool editor_docking() {
    return state().dock_class != 0;
}

void keep_in_game_view(const char* window_name) {
    const auto& s = state();
    if (!s.set) return;
    const GameView view = s.view;
    const ImGuiNextWindowData& next = GImGui->NextWindowData;
    if (!(next.HasFlags & ImGuiNextWindowDataFlags_HasSizeConstraint))
        ImGui::SetNextWindowSizeConstraints({0.0f, 0.0f}, view.size);
    const ImGuiWindow* window = ImGui::FindWindowByName(window_name);
    if (!window) {
        // Its first time: in the picture's corner, unless placed by its own.
        if (!(next.HasFlags & ImGuiNextWindowDataFlags_HasPos)) ImGui::SetNextWindowPos(view.offset(24.0f, 24.0f));
        return;
    }
    const ImVec2 size{(std::min)(window->Size.x, view.size.x), (std::min)(window->Size.y, view.size.y)};
    const ImVec2 low = view.pos;
    const ImVec2 high{view.pos.x + view.size.x - size.x, view.pos.y + view.size.y - size.y};
    const ImVec2 at{std::clamp(window->Pos.x, low.x, high.x), std::clamp(window->Pos.y, low.y, high.y)};
    if (at.x != window->Pos.x || at.y != window->Pos.y) ImGui::SetNextWindowPos(at);
}

void dock_next_beside(const char* window_name) {
    if (state().dock_class == 0) return;
    if (const ImGuiWindow* beside = ImGui::FindWindowByName(window_name); beside && beside->DockId != 0)
        ImGui::SetNextWindowDockID(beside->DockId, ImGuiCond_FirstUseEver);
}

void dockable_next_window() {
    const auto& s = state();
    if (s.dock_class == 0) return;
    ImGuiWindowClass window_class;
    window_class.ClassId = s.dock_class;
    window_class.DockingAllowUnclassed = false;
    ImGui::SetNextWindowClass(&window_class);
}

} // namespace openrts::ui
