// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/ui/layout.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace openrts::ui {
namespace {

// The widths the collapsed windows had open, by their ImGui id; kept in the
// layout file beside ImGui's own (whose size is the narrow one then).
std::unordered_map<ImGuiID, float>& open_widths() {
    static std::unordered_map<ImGuiID, float> widths;
    return widths;
}

void* settings_open(ImGuiContext*, ImGuiSettingsHandler*, const char* name) {
    return std::strcmp(name, "Widths") == 0 ? reinterpret_cast<void*>(1) : nullptr;
}

void settings_line(ImGuiContext*, ImGuiSettingsHandler*, void*, const char* line) {
    char* end = nullptr;
    const auto id = std::strtoul(line, &end, 16); // "0x…=width"
    if (end == line || *end != '=') return;
    const float width = std::strtof(end + 1, nullptr);
    if (width > 0.0f) open_widths()[static_cast<ImGuiID>(id)] = width;
}

void settings_write(ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
    if (open_widths().empty()) return;
    out->appendf("[%s][Widths]\n", handler->TypeName);
    for (const auto& [id, width] : open_widths()) out->appendf("0x%08X=%.0f\n", static_cast<unsigned>(id), width);
    out->append("\n");
}

// The title bar's width that shows the whole title and its buttons
// (RenderWindowTitleBarContents' layout).
[[nodiscard]] float title_width(const ImGuiWindow& window, ImFont& font) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float font_size = (std::max)(1.0f, window.TitleBarHeight - style.FramePadding.y * 2.0f);
    const char* end = ImGui::FindRenderedTextEnd(window.Name);
    const float text = font.CalcTextSizeA(font_size, FLT_MAX, 0.0f, window.Name, end).x;
    const bool collapse_button = !(window.Flags & ImGuiWindowFlags_NoCollapse) && style.WindowMenuButtonPosition != ImGuiDir_None;
    const int buttons = (collapse_button ? 1 : 0) + (window.HasCloseButton ? 1 : 0);
    return style.FramePadding.x * 2.0f + text + buttons * (font_size + style.ItemInnerSpacing.x) + style.ItemInnerSpacing.x * 2.0f + 4.0f;
}

} // namespace

void narrow_collapsed_windows() {
    ImGuiContext* context = ImGui::GetCurrentContext();
    if (!context) return;
    if (!ImGui::FindSettingsHandler("OpenrtsCollapsed")) {
        ImGuiSettingsHandler handler;
        handler.TypeName = "OpenrtsCollapsed";
        handler.TypeHash = ImHashStr("OpenrtsCollapsed");
        handler.ReadOpenFn = settings_open;
        handler.ReadLineFn = settings_line;
        handler.WriteAllFn = settings_write;
        ImGui::AddSettingsHandler(&handler);
    }
    ImGuiContext& g = *context;
    ImFont* font = g.IO.FontDefault ? g.IO.FontDefault : g.IO.Fonts && !g.IO.Fonts->Fonts.empty() ? g.IO.Fonts->Fonts[0] : nullptr;
    if (!font || !font->IsLoaded()) return;
    auto& widths = open_widths();
    constexpr ImGuiWindowFlags not_these =
        ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse;
    for (ImGuiWindow* window : g.Windows) {
        // Only what was shown last frame, floating on its own (a docked window does not collapse).
        if (!window->Active || (window->Flags & not_these) || window->DockNode || window->DockNodeAsHost) continue;
        // Collapsed in the next Begin: a click on the arrow or the title (WantCollapseToggle) takes effect there.
        const bool collapsed = window->Collapsed != window->WantCollapseToggle;
        const auto it = widths.find(window->ID);
        if (collapsed) {
            const float open = it != widths.end() ? it->second : window->SizeFull.x;
            if (it == widths.end()) widths.emplace(window->ID, open);
            window->SizeFull.x = (std::min)(open, (std::max)(title_width(*window, *font), g.Style.WindowMinSize.x));
        } else if (it != widths.end()) {
            window->SizeFull.x = it->second;
            widths.erase(it);
            ImGui::MarkIniSettingsDirty(window);
        }
    }
}

} // namespace openrts::ui
