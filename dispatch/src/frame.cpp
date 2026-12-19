// The consoles' frame: fonts, colours by meaning, chips, the menu bar, the
// status line and the command bar (include/openrts/dispatch/console.hpp).

#include <openrts/dispatch/console.hpp>

#include <openrts/core/system_fonts.hpp>
#include <openrts/ui/fonts.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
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
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0400, 0x052F, 0x2010, 0x205E, 0x2116, 0x2116, 0x2190, 0x2193, 0x2212, 0x2212, 0};
    if (const auto file = core::system_font_file({"seguisb.ttf", "Segoe UI Semibold", "segoeui.ttf", "Segoe UI", "arialbd.ttf", "Arial Bold", "DejaVuSans-Bold.ttf"})) {
        fonts.title = io.Fonts->AddFontFromFileTTF(file->c_str(), 27.0f, nullptr, ranges);
        fonts.heading = io.Fonts->AddFontFromFileTTF(file->c_str(), 24.0f, nullptr, ranges);
    }
    fonts.diagram = diagram::add_fonts();
    if (!fonts.title) fonts.title = fonts.ui;
    if (!fonts.heading) fonts.heading = fonts.ui;
    if (!fonts.bold) fonts.bold = fonts.ui;
    return fonts;
}

unsigned int tone_colour(const Tone tone) {
    switch (tone) {
    case Tone::normal: return ImGui::GetColorU32(ImGuiCol_Text);
    case Tone::ok: return diagram::colour("ok");
    case Tone::warn: return diagram::colour("warn");
    case Tone::error: return diagram::colour("error");
    case Tone::info: return diagram::colour("info");
    case Tone::neutral: return diagram::colour("neutral");
    case Tone::disabled: return ImGui::GetColorU32(ImGuiCol_TextDisabled);
    case Tone::moving: return IM_COL32(255, 204, 0, 255);
    case Tone::blocked: return diagram::colour("blocked");
    case Tone::local: return diagram::colour("local");
    }
    return ImGui::GetColorU32(ImGuiCol_Text);
}

float chip(const Chip& c, const float right_edge) {
    const ImU32 col = tone_colour(c.tone);
    const ImU32 base = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const float h = ImGui::GetFrameHeight() - 2.0f;
    const float lead = h * 0.55f;
    const float w = ImGui::CalcTextSize(c.text.c_str()).x + 14.0f + lead;
    ImVec2 p = ImGui::GetCursorScreenPos();
    if (right_edge > 0.0f) p.x = right_edge - w;
    p.y += 1.0f;
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(p, {p.x + w, p.y + h}, diagram::mix(col, base, 0.78f), h / 2);
    list->AddRect(p, {p.x + w, p.y + h}, diagram::mix(col, base, 0.35f), h / 2);
    const ImVec2 mark{p.x + 7 + h * 0.2f, p.y + h / 2};
    if (c.icon.empty()) {
        list->AddCircleFilled(mark, h * 0.17f, col, 12);
    } else {
        diagram::draw_icon(list, c.icon, {p.x + 7 + h * 0.25f, p.y + h / 2}, h * 0.62f, col, base);
    }
    list->AddText({p.x + 7 + lead, p.y + (h - ImGui::GetTextLineHeight()) / 2}, diagram::mix(col, IM_COL32_WHITE, 0.4f), c.text.c_str());
    if (right_edge <= 0.0f) ImGui::Dummy({w, h + 2.0f});
    return w;
}

void number_mark(ImDrawList* list, const float x, const float y, const int number, const float radius) {
    const ImU32 col = diagram::colour("callout");
    list->AddCircleFilled({x, y}, radius, col, 24);
    const std::string n = std::to_string(number);
    const ImVec2 size = ImGui::CalcTextSize(n.c_str());
    list->AddText({x - size.x / 2, y - size.y / 2}, IM_COL32(20, 12, 30, 255), n.c_str());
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

// A command of the bar: its name and the dim line under it; the chosen one
// lit and framed, a responsible one red.
bool command_button(const Command& c, const Fonts& fonts, const float height) {
    const ImGuiStyle& style = ImGui::GetStyle();
    ImFont* small = fonts.ui;
    const float small_size = 13.0f;
    const float label_w = ImGui::CalcTextSize(c.label.c_str()).x;
    const float sub_w = small->CalcTextSizeA(small_size, FLT_MAX, 0.0f, c.sub.c_str()).x;
    const float w = std::ceil(std::max(label_w, sub_w) + 2 * style.FramePadding.x + 8.0f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(c.label.c_str());
    const bool pressed = ImGui::InvisibleButton("##command", {w, height});
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImGui::PopID();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    ImU32 fill;
    if (c.responsible) {
        const ImU32 base = diagram::colour("error");
        fill = diagram::mix(base, window, held || c.chosen ? 0.2f : hovered ? 0.45f : 0.68f);
    } else {
        fill = ImGui::GetColorU32(c.chosen || held ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    }
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(p, {p.x + w, p.y + height}, fill, style.FrameRounding);
    if (c.chosen) list->AddRect(p, {p.x + w, p.y + height}, diagram::mix(ImGui::GetColorU32(ImGuiCol_Text), fill, 0.25f), style.FrameRounding);
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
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
        for (std::size_t i = 0; i < console.commands.size(); ++i) {
            if (i > 0) ImGui::SameLine(0.0f, 6.0f);
            if (command_button(console.commands[i], fonts, height)) {
                for (auto& c : console.commands) c.chosen = false;
                console.commands[i].chosen = true;
                console.mode = trf("Mode: %s", console.commands[i].label.c_str());
            }
        }
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::BeginGroup();
        ImGui::PushFont(fonts.bold);
        ImGui::TextUnformatted(console.mode.c_str());
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(console.mode_hint.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::EndGroup();
    }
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
