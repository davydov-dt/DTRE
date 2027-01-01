// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The consoles' frame: fonts, colours by meaning, chips, the menu bar, the
// status line and the command bar (include/openrts/dispatch/console.hpp).

#include <openrts/dispatch/console.hpp>

#include <openrts/core/system_fonts.hpp>
#include <openrts/ui/fonts.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>
#include <cfloat>
#include <filesystem>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using ui::tr;
using ui::trf;

Fonts load_fonts() {
    ui::load_fonts();
    Fonts fonts;
    auto& io = ImGui::GetIO();
    fonts.ui = io.Fonts->Fonts.empty() ? nullptr : io.Fonts->Fonts[0];
    fonts.bold = ui::bold_font();
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0400, 0x052F, 0x2010, 0x205E, 0x2116, 0x2116, 0x2190, 0x21FF, 0x2200, 0x22FF, 0};
    if (const auto file = core::system_font_file({"seguisb.ttf", "Segoe UI Semibold", "segoeui.ttf", "Segoe UI", "arialbd.ttf", "Arial Bold", "DejaVuSans-Bold.ttf"})) {
        fonts.title = io.Fonts->AddFontFromFileTTF(file->c_str(), 27.0f, nullptr, ranges);
        fonts.heading = io.Fonts->AddFontFromFileTTF(file->c_str(), 24.0f, nullptr, ranges);
    }
    // The consoles' signs the interface's ranges leave out: every arrow, the
    // mathematical operators (≥, ≈), the check mark and the cross. From the
    // font's own file first, then from the ones that have what it lacks (a
    // font merged later fills only the gaps).
    static const ImWchar signs[] = {0x2190, 0x21FF, 0x2200, 0x22FF, 0x2713, 0x2717, 0};
    const auto widen = [&](ImFont* font, const float size, std::initializer_list<const char*> files) {
        if (!font) return;
        for (const auto& file : core::system_font_files(files)) {
            ImFontConfig merge;
            merge.MergeMode = true;
            merge.DstFont = font;
            io.Fonts->AddFontFromFileTTF(file.c_str(), size, &merge, signs);
        }
    };
    widen(fonts.ui, 15.0f, {"consola.ttf", "Consolas", "seguisym.ttf", "Segoe UI Symbol", "DejaVuSansMono.ttf", "DejaVuSans.ttf"});
    if (fonts.bold != fonts.ui) widen(fonts.bold, 15.0f, {"consolab.ttf", "Consolas Bold", "seguisym.ttf", "Segoe UI Symbol", "DejaVuSansMono-Bold.ttf"});
    if (fonts.title != fonts.ui) widen(fonts.title, 27.0f, {"seguisym.ttf", "Segoe UI Symbol", "DejaVuSans-Bold.ttf"});
    if (fonts.heading != fonts.ui) widen(fonts.heading, 24.0f, {"seguisym.ttf", "Segoe UI Symbol", "DejaVuSans-Bold.ttf"});
    fonts.diagram = diagram::add_fonts();
    if (!fonts.title) fonts.title = fonts.ui;
    if (!fonts.heading) fonts.heading = fonts.ui;
    if (!fonts.bold) fonts.bold = fonts.ui;
    return fonts;
}

std::string command_bar_name() { return std::string(tr("Commands")) + "###commands"; }
std::string object_window_name() { return std::string(tr("Object")) + "###object"; }
std::string train_window_name() { return std::string(tr("Train")) + "###train"; }
std::string stretch_window_name() { return std::string(tr("Stretch")) + "###stretch"; }
std::string queue_window_name(const Console& console) {
    return trf("Route queue (%d)", static_cast<int>(console.queue.size())) + "###queue";
}
std::string automation_window_name() { return std::string(tr("Automation")) + "###automation"; }
std::string journal_window_name() { return std::string(tr("Protocol")) + "###journal"; }
std::string responsible_window_name(const Console& console) {
    return trf("Responsible commands (%d)", console.responsible_count) + "###responsible";
}
std::string station_tab_name(const StationTab& tab) { return tab.title + "###" + tab.id; }
std::string switch_legend_name() { return std::string(tr("Legend: a switch")) + "###legend_switch"; }
std::string legend_tab_name(const int which) {
    switch (which) {
    case 1: return std::string(tr("Signal heads")) + "###legend_signals";
    case 2: return std::string(tr("Sections and routes")) + "###legend_sections";
    default: return std::string(tr("Trains")) + "###legend_trains";
    }
}

MenuActions menu_bar(const std::string& right) {
    MenuActions actions;
    if (!ImGui::BeginMainMenuBar()) return actions;
    if (ImGui::BeginMenu(tr("File"))) {
        ImGui::MenuItem(tr("Connect to a server..."), nullptr, false, false);
        ImGui::MenuItem(tr("Log out"), nullptr, false, false);
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Quit"))) actions.quit = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("View"))) {
        ImGui::MenuItem(tr("DSP layout"), nullptr, true);
        ImGui::MenuItem(tr("DNC layout"), nullptr, false, false);
        ImGui::MenuItem(tr("Compact"), nullptr, false, false);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Console"))) {
        ImGui::MenuItem(tr("Train route"), "F1");
        ImGui::MenuItem(tr("Shunting route"), "F2");
        ImGui::MenuItem(tr("Cancel a route"), "F3");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Station"))) {
        ImGui::MenuItem(tr("Take control"), nullptr, false, false);
        ImGui::MenuItem(tr("Hand over control"), nullptr, false, false);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Help"))) {
        if (ImGui::MenuItem(tr("Symbols"))) actions.legend = true;
        ImGui::EndMenu();
    }
    if (!right.empty()) {
        const float w = ImGui::CalcTextSize(right.c_str()).x;
        ImGui::SameLine(ImGui::GetWindowWidth() - w - ImGui::GetStyle().WindowPadding.x - 4.0f);
        ImGui::TextDisabled("%s", right.c_str());
    }
    ImGui::EndMainMenuBar();
    return actions;
}

namespace {

// One item of the status line: a dot of its tone (unless plain) and its text.
float status_item_width(const StatusItem& item) {
    const float dot = item.tone == Tone::normal ? 0.0f : 12.0f;
    return dot + ImGui::CalcTextSize(item.text.c_str()).x;
}

void status_item(ImDrawList* list, const ImVec2 at, const StatusItem& item) {
    float x = at.x;
    const float cy = at.y + ImGui::GetTextLineHeight() / 2;
    if (item.tone != Tone::normal) {
        list->AddCircleFilled({x + 4, cy}, 4.0f, tone_colour(item.tone), 12);
        x += 12.0f;
    }
    list->AddText({x, at.y}, ImGui::GetColorU32(ImGuiCol_Text), item.text.c_str());
}

} // namespace

float status_bar(const std::vector<StatusItem>& items) {
    const float h = ImGui::GetFrameHeight();
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    if (ImGui::BeginViewportSideBar("##status", ImGui::GetMainViewport(), ImGuiDir_Down, h, flags)) {
        if (ImGui::BeginMenuBar()) {
            auto* list = ImGui::GetWindowDrawList();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float gap = ImGui::CalcTextSize("   ").x;
            float x = p.x;
            for (const auto& item : items) {
                if (item.right) continue;
                status_item(list, {x, p.y}, item);
                x += status_item_width(item) + gap;
            }
            float right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
            for (auto it = items.rbegin(); it != items.rend(); ++it) {
                if (!it->right) continue;
                const float w = status_item_width(*it);
                right -= w;
                status_item(list, {right, p.y}, *it);
                right -= gap;
            }
            ImGui::Dummy({1.0f, ImGui::GetTextLineHeight()});
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
    return h;
}

namespace {

// The rows of a status line `width` wide: where each item goes (x from the
// left edge, its row), and how many rows there are.
int flow_status(const std::vector<StatusItem>& items, const float width, std::vector<std::pair<float, int>>* places) {
    const float gap = ImGui::CalcTextSize("   ").x;
    float x = 0.0f;
    int row = 0;
    for (const auto& item : items) {
        const float w = status_item_width(item);
        if (x > 0.0f && x + w > width) {
            x = 0.0f;
            ++row;
        }
        if (places) places->emplace_back(x, row);
        x += w + gap;
    }
    return items.empty() ? 0 : row + 1;
}

} // namespace

float status_row_height(const std::vector<StatusItem>& items, const float width) {
    const int rows = std::max(1, flow_status(items, width - 12.0f, nullptr));
    return static_cast<float>(rows) * ImGui::GetTextLineHeightWithSpacing() + 6.0f;
}

void status_row(const std::vector<StatusItem>& items) {
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = status_row_height(items, width);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(p, {p.x + width, p.y + height}, ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    std::vector<std::pair<float, int>> places;
    flow_status(items, width - 12.0f, &places);
    list->PushClipRect(p, {p.x + width, p.y + height}, true);
    for (std::size_t i = 0; i < items.size(); ++i)
        status_item(list, {p.x + 6.0f + places[i].first, p.y + 3.0f + static_cast<float>(places[i].second) * ImGui::GetTextLineHeightWithSpacing()}, items[i]);
    list->PopClipRect();
    ImGui::Dummy({width, height});
}

namespace {

constexpr float command_sub_size = 13.0f;

float command_width(const Command& c, const Fonts& fonts) {
    const float sub_w = fonts.ui->CalcTextSizeA(command_sub_size, FLT_MAX, 0.0f, c.sub.c_str()).x;
    return std::ceil(std::max(ImGui::CalcTextSize(c.label.c_str()).x, sub_w) + 2 * ImGui::GetStyle().FramePadding.x + 8.0f);
}

// A command of the bar: its name and the dim line under it; the chosen one
// lit and framed, a responsible one red.
bool command_button(const Command& c, const Fonts& fonts, const float height) {
    const ImGuiStyle& style = ImGui::GetStyle();
    ImFont* small = fonts.ui;
    const float small_size = command_sub_size;
    const float label_w = ImGui::CalcTextSize(c.label.c_str()).x;
    const float sub_w = small->CalcTextSizeA(small_size, FLT_MAX, 0.0f, c.sub.c_str()).x;
    const float w = command_width(c, fonts);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(c.label.c_str());
    if (c.disabled) ImGui::BeginDisabled();
    const bool pressed = ImGui::InvisibleButton("##command", {w, height});
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    if (c.disabled) ImGui::EndDisabled();
    ImGui::PopID();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    ImU32 fill;
    if (c.responsible) {
        const ImU32 base = diagram::colour("error");
        fill = diagram::mix(base, window, held || c.chosen ? 0.2f : hovered ? 0.45f : 0.68f);
    } else {
        fill = ImGui::GetColorU32(c.chosen || held ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    }
    if (c.disabled) fill = diagram::mix(fill, window, 0.55f);
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(p, {p.x + w, p.y + height}, fill, style.FrameRounding);
    if (c.chosen) list->AddRect(p, {p.x + w, p.y + height}, diagram::mix(ImGui::GetColorU32(ImGuiCol_Text), fill, 0.25f), style.FrameRounding);
    const ImU32 text = ImGui::GetColorU32(c.disabled ? ImGuiCol_TextDisabled : ImGuiCol_Text);
    const float lines = ImGui::GetTextLineHeight() + small_size + 3.0f;
    const float top = p.y + (height - lines) / 2;
    list->AddText({p.x + (w - label_w) / 2, top}, text, c.label.c_str());
    list->AddText(small, small_size, {p.x + (w - sub_w) / 2, top + ImGui::GetTextLineHeight() + 3.0f}, diagram::mix(text, fill, 0.3f),
                  c.sub.c_str());
    return pressed;
}

} // namespace

void command_bar(Console& console, const Fonts& fonts) {
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin(command_bar_name().c_str(), nullptr, flags)) {
        const float height = 42.0f;
        // What does not fit in the row goes on in the next one, and the bar is as high as its rows.
        const float left = ImGui::GetCursorScreenPos().x;
        const float width = ImGui::GetContentRegionAvail().x;
        const float top = ImGui::GetCursorScreenPos().y;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 6.0f});
        for (std::size_t i = 0; i < console.commands.size(); ++i) {
            if (i > 0 && ImGui::GetItemRectMax().x - left + 6.0f + command_width(console.commands[i], fonts) <= width) ImGui::SameLine(0.0f, 6.0f);
            if (command_button(console.commands[i], fonts, height)) {
                for (auto& c : console.commands) c.chosen = false;
                console.commands[i].chosen = true;
                console.mode = trf("Mode: %s", console.commands[i].label.c_str());
            }
        }
        // The mode beside the last button where its words fit in two lines there, else under the buttons.
        ImGui::PushFont(fonts.bold);
        const float mode_w = ImGui::CalcTextSize(console.mode.c_str()).x;
        ImGui::PopFont();
        const float buttons_end = console.commands.empty() ? top : ImGui::GetItemRectMax().y;
        const float room = console.commands.empty() ? 0.0f : width - (ImGui::GetItemRectMax().x - left) - 14.0f;
        const float hint_h = ImGui::CalcTextSize(console.mode_hint.c_str(), nullptr, false, std::max(room, 1.0f)).y;
        if (mode_w <= room && hint_h <= ImGui::GetTextLineHeight() * 2.5f) ImGui::SameLine(0.0f, 14.0f);
        ImGui::PopStyleVar();
        ImGui::BeginGroup();
        ImGui::PushFont(fonts.bold);
        ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(console.mode_tone));
        ImGui::TextUnformatted(console.mode.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(console.mode_hint.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::EndGroup();
        const float needed = std::ceil(std::max(ImGui::GetItemRectMax().y, buttons_end) - top + 2 * ImGui::GetStyle().WindowPadding.y);
        // Its place in the layout follows: the others have the rest.
        ImGuiDockNode* node = ImGui::GetCurrentWindow()->DockNode;
        if (node && node->ParentNode && node->ParentNode->SplitAxis == ImGuiAxis_Y && std::abs(node->Size.y - needed) > 0.5f &&
            needed < node->ParentNode->Size.y * 0.5f) {
            node->Size.y = node->SizeRef.y = needed;
            node->WantLockSizeOnce = true;
        }
    }
    ImGui::End();
}

void title_right(const std::string_view text) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (text.empty() || !window || window->DockIsActive || (window->Flags & ImGuiWindowFlags_NoTitleBar)) return;
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImRect bar = window->TitleBarRect();
    float right = bar.Max.x - style.FramePadding.x;
    if (window->HasCloseButton) right -= ImGui::GetFontSize() + style.ItemInnerSpacing.x;
    const ImVec2 size = ImGui::CalcTextSize(text.data(), text.data() + text.size());
    // Not over the title itself in a narrow window: what does not fit is cut at its left.
    const char* title_end = ImGui::FindRenderedTextEnd(window->Name);
    const float title_right_edge = bar.Min.x + style.FramePadding.x + ImGui::GetFontSize() + style.ItemInnerSpacing.x +
                                   ImGui::CalcTextSize(window->Name, title_end).x + 12.0f;
    ImDrawList* list = window->DrawList;
    list->PushClipRect({std::max(bar.Min.x, title_right_edge), bar.Min.y}, bar.Max, false);
    list->AddText({right - size.x, bar.Min.y + (bar.GetHeight() - size.y) * 0.5f}, diagram::mix(ImGui::GetColorU32(ImGuiCol_Text), ImGui::GetColorU32(ImGuiCol_TitleBgActive), 0.3f),
                  text.data(), text.data() + text.size());
    list->PopClipRect();
}

namespace {

bool work_area_set = false;
ImVec2 work_area_pos;
ImVec2 work_area_size;
bool consoles_keys = true;

} // namespace

void set_work_area(const ImVec2 pos, const ImVec2 size) {
    work_area_set = true;
    work_area_pos = pos;
    work_area_size = size;
}

void reset_work_area() { work_area_set = false; }

ImVec2 work_pos() { return work_area_set ? work_area_pos : ImGui::GetMainViewport()->WorkPos; }

ImVec2 work_size() { return work_area_set ? work_area_size : ImGui::GetMainViewport()->WorkSize; }

ImVec2 work_centre() {
    const ImVec2 pos = work_pos();
    const ImVec2 size = work_size();
    return {pos.x + size.x * 0.5f, pos.y + size.y * 0.5f};
}

void set_keys_enabled(const bool enabled) { consoles_keys = enabled; }

bool keys_enabled() { return consoles_keys; }

bool key_pressed(const ImGuiKey key) { return consoles_keys && ImGui::IsKeyPressed(key, false); }

void dim_behind(const float amount, const bool blocks_input) {
    ImGui::SetNextWindowPos(work_pos());
    ImGui::SetNextWindowSize(work_size());
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4{0.0f, 0.0f, 0.0f, amount});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!blocks_input) flags |= ImGuiWindowFlags_NoInputs;
    ImGui::Begin("##dim_behind", nullptr, flags);
    // Above the docked windows, under the dialog that is begun next.
    if (ImGui::IsWindowAppearing()) ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

bool begin_floating(const char* name, bool* open, const int window_flags) {
    ImGui::PushStyleColor(ImGuiCol_TitleBg, IM_COL32(44, 66, 96, 255));
    ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed, IM_COL32(44, 66, 96, 255));
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, IM_COL32(48, 104, 176, 255));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(98, 140, 192, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f);
    const bool shown = ImGui::Begin(name, open, window_flags);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    return shown;
}

Panels& panels() {
    static Panels kept;
    return kept;
}

bool begin_panel(const char* name, bool& shown) {
    bool open = true;
    const bool drawn = ImGui::Begin(name, &open);
    if (!open) {
        shown = false;
        ImGui::MarkIniSettingsDirty();
    }
    return drawn;
}

float legend_width(const float width) { return std::max(1.0f, width - ImGui::GetFontSize() - ImGui::GetStyle().ItemSpacing.x); }

void closable_legend(const float height, const std::function<void()>& draw) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
    if (ImGui::BeginChild("##legend", {legend_width(width), height}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) draw();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    if (ImGui::CloseButton(ImGui::GetID("##legend_close"), {at.x + width - ImGui::GetFontSize(), at.y})) {
        panels().legend = false;
        ImGui::MarkIniSettingsDirty();
    }
}

void panel_window(const std::string& name, std::vector<Block>& blocks, Context& context, const int window_flags, bool* open) {
    if (ImGui::Begin(name.c_str(), open, window_flags)) draw_blocks(blocks, context);
    ImGui::End();
}

void later_window(const std::string& name, const char* picture) {
    if (ImGui::Begin(name.c_str())) {
        ImGui::PushTextWrapPos(0.0f);
        if (picture) {
            ImGui::TextDisabled("%s", trf("This view is not drawn in ImGui yet: see the plan's picture %s (docs/images/signalling).", picture).c_str());
        } else {
            ImGui::TextDisabled("%s", tr("This view is not drawn in ImGui yet."));
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

} // namespace openrts::dispatch
