// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The map editor's look (openrts/ui/look.hpp): its fonts and icons into the
// atlas, its style, the scope that puts it on, its shared widgets.

#include <openrts/ui/look.hpp>

#include "look_icons.hpp"

#include <openrts/core/system_fonts.hpp>
#include <openrts/ui/layout.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <map>
#include <vector>

namespace openrts::ui::look {

namespace {

// The icons' characters: the private use area, one after another.
constexpr ImWchar first_icon = 0xE000;
constexpr std::size_t font_count = 6;

struct Card {
    ImDrawListSplitter splitter;
    ImVec2 min{};
    float width = 0.0f;
    float header = 0.0f; // its header's height
    float pad = 0.0f;    // the body's indent on both sides
    float work_max = 0.0f, content_max = 0.0f;
    bool open = false;
    bool drawn = false;   // false: the window skips its items, nothing to end
    bool hovered = false; // the header
};

struct Form {
    float label_width = 0.0f;
};

struct Toast {
    Icon icon = Icon::none;
    std::string text;
    Tone tone = Tone::neutral;
    double born = 0.0;
    float seconds = 0.0f;
    std::string key; // "" none
};

struct State {
    ImGuiContext* context = nullptr; // the one the look was installed into
    float scale = 1.0f;
    ImGuiStyle style; // the editor's
    ImGuiStyle saved; // ImGui's own while a scope is on
    int depth = 0;
    ImFont* fonts[font_count]{};
    std::deque<Card> cards; // kept: their splitters' memory is used again
    std::size_t card_depth = 0;
    std::vector<Form> forms;
    std::vector<Toast> toasts;
    ImVec2 dialogs_in{};     // the window's size the dialogs were placed in
    int dialogs_frame = -1;  // the frame it changed in
};

State& state() {
    static State s;
    return s;
}

constexpr ImVec4 card_colour{0.122f, 0.133f, 0.161f, 1.0f};
constexpr ImVec4 white{1.0f, 1.0f, 1.0f, 1.0f};

[[nodiscard]] ImVec4 with_alpha(const ImVec4& colour, const float alpha) {
    return {colour.x, colour.y, colour.z, colour.w * alpha};
}

[[nodiscard]] ImVec4 mix(const ImVec4& a, const ImVec4& b, const float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

// Whether the font has the icon's glyph (the editor's fonts do).
[[nodiscard]] bool has_icon(ImFont* font, const Icon icon) {
    const auto index = static_cast<std::size_t>(icon);
    return font && index < icon_count && font->FindGlyphNoFallback(static_cast<ImWchar>(first_icon + index)) != nullptr;
}

// The icon's square and the gap after it, for a font's size.
[[nodiscard]] float icon_side(const float font_size) {
    return std::round(font_size);
}
[[nodiscard]] float icon_gap(const float font_size) {
    return std::round(font_size * 0.375f);
}

// The editor's style at 100 %: calm dark surfaces, one accent.
[[nodiscard]] ImGuiStyle make_style() {
    ImGuiStyle s;
    ImGui::StyleColorsDark(&s);
    s.WindowPadding = {10.0f, 8.0f};
    s.FramePadding = {8.0f, 4.0f};
    s.CellPadding = {6.0f, 3.0f};
    s.ItemSpacing = {8.0f, 6.0f};
    s.ItemInnerSpacing = {6.0f, 4.0f};
    s.IndentSpacing = 18.0f;
    s.ScrollbarSize = 12.0f;
    s.GrabMinSize = 10.0f;
    s.WindowBorderSize = 1.0f;
    s.ChildBorderSize = 1.0f;
    s.PopupBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.TabBorderSize = 0.0f;
    s.TabBarBorderSize = 1.0f;
    s.TabBarOverlineSize = 2.0f;
    // A tab's cross: under the mouse, and only on a tab with room for it
    // beside the name (tabs that do not fit their row are squeezed).
    s.TabCloseButtonMinWidthSelected = 72.0f;
    s.TabCloseButtonMinWidthUnselected = 72.0f;
    s.WindowRounding = 6.0f;
    s.ChildRounding = 5.0f;
    s.FrameRounding = 4.0f;
    s.PopupRounding = 6.0f;
    s.ScrollbarRounding = 6.0f;
    s.GrabRounding = 3.0f;
    s.TabRounding = 4.0f;
    s.WindowMenuButtonPosition = ImGuiDir_None;
    s.SeparatorTextBorderSize = 1.0f;
    s.SeparatorTextPadding = {12.0f, 4.0f};
    s.DockingSeparatorSize = 2.0f;
    s.DisabledAlpha = 0.45f;

    using colour::accent, colour::accent_hovered, colour::accent_text, colour::base, colour::border, colour::border_soft, colour::panel,
        colour::raised;
    auto& c = s.Colors;
    c[ImGuiCol_Text] = colour::text;
    c[ImGuiCol_TextDisabled] = colour::text_dim;
    c[ImGuiCol_WindowBg] = panel;
    c[ImGuiCol_ChildBg] = {0.0f, 0.0f, 0.0f, 0.0f};
    c[ImGuiCol_PopupBg] = {raised.x, raised.y, raised.z, 0.985f};
    c[ImGuiCol_Border] = colour::rim;
    c[ImGuiCol_BorderShadow] = {0.0f, 0.0f, 0.0f, 0.0f};
    c[ImGuiCol_FrameBg] = colour::field;
    c[ImGuiCol_FrameBgHovered] = colour::field_hovered;
    c[ImGuiCol_FrameBgActive] = colour::field_active;
    c[ImGuiCol_TitleBg] = base;
    c[ImGuiCol_TitleBgActive] = {0.098f, 0.108f, 0.132f, 1.0f};
    c[ImGuiCol_TitleBgCollapsed] = base;
    c[ImGuiCol_MenuBarBg] = base;
    c[ImGuiCol_ScrollbarBg] = {0.0f, 0.0f, 0.0f, 0.0f};
    c[ImGuiCol_ScrollbarGrab] = {0.250f, 0.275f, 0.330f, 1.0f};
    c[ImGuiCol_ScrollbarGrabHovered] = {0.320f, 0.352f, 0.420f, 1.0f};
    c[ImGuiCol_ScrollbarGrabActive] = {0.390f, 0.430f, 0.510f, 1.0f};
    c[ImGuiCol_CheckMark] = accent_hovered;
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_SliderGrabActive] = accent_hovered;
    c[ImGuiCol_Button] = colour::button;
    c[ImGuiCol_ButtonHovered] = colour::button_hovered;
    // Pressed; the tools' windows also mark their chosen button with it
    // (as its ground): the accent, seen at once.
    c[ImGuiCol_ButtonActive] = accent;
    // What is chosen in a list and a section's bar: a muted blue, calm in a
    // column of bars; the mouse over a row: a lighter grey.
    c[ImGuiCol_Header] = {0.190f, 0.245f, 0.340f, 1.0f};
    c[ImGuiCol_HeaderHovered] = {0.205f, 0.228f, 0.280f, 1.0f};
    c[ImGuiCol_HeaderActive] = {0.225f, 0.300f, 0.430f, 1.0f};
    c[ImGuiCol_Separator] = border;
    c[ImGuiCol_SeparatorHovered] = with_alpha(accent, 0.65f);
    c[ImGuiCol_SeparatorActive] = accent;
    c[ImGuiCol_ResizeGrip] = {0.300f, 0.330f, 0.400f, 0.25f};
    c[ImGuiCol_ResizeGripHovered] = with_alpha(accent, 0.65f);
    c[ImGuiCol_ResizeGripActive] = accent;
    c[ImGuiCol_Tab] = {0.0f, 0.0f, 0.0f, 0.0f};
    c[ImGuiCol_TabHovered] = raised;
    c[ImGuiCol_TabSelected] = panel;
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmed] = {0.0f, 0.0f, 0.0f, 0.0f};
    c[ImGuiCol_TabDimmedSelected] = panel;
    c[ImGuiCol_TabDimmedSelectedOverline] = {0.300f, 0.330f, 0.400f, 1.0f};
    c[ImGuiCol_DockingPreview] = with_alpha(accent, 0.45f);
    c[ImGuiCol_DockingEmptyBg] = base;
    c[ImGuiCol_PlotLines] = accent_text;
    c[ImGuiCol_PlotLinesHovered] = white;
    c[ImGuiCol_PlotHistogram] = accent;
    c[ImGuiCol_PlotHistogramHovered] = accent_hovered;
    c[ImGuiCol_TableHeaderBg] = raised;
    c[ImGuiCol_TableBorderStrong] = border;
    c[ImGuiCol_TableBorderLight] = border_soft;
    c[ImGuiCol_TableRowBg] = {0.0f, 0.0f, 0.0f, 0.0f};
    c[ImGuiCol_TableRowBgAlt] = {1.0f, 1.0f, 1.0f, 0.022f};
    c[ImGuiCol_TextLink] = accent_text;
    c[ImGuiCol_TextSelectedBg] = with_alpha(accent, 0.42f);
    c[ImGuiCol_DragDropTarget] = accent_hovered;
    c[ImGuiCol_NavCursor] = accent_hovered;
    c[ImGuiCol_NavWindowingHighlight] = {1.0f, 1.0f, 1.0f, 0.70f};
    c[ImGuiCol_NavWindowingDimBg] = {0.0f, 0.0f, 0.0f, 0.45f};
    c[ImGuiCol_ModalWindowDimBg] = {0.0f, 0.0f, 0.0f, 0.55f};
    return s;
}

// A line of text drawn at `pos` with a font at its own size.
void draw_text(ImDrawList* list, ImFont* font, const ImVec2 pos, const ImU32 colour, const char* text, const char* end = nullptr) {
    list->AddText(font, font->FontSize, {std::floor(pos.x), std::floor(pos.y)}, colour, text, end);
}

// A text drawn by hand into ImGui's log, as ImGui puts its own there (a
// window copied as text, the tests).
void log_text(const ImVec2& pos, const char* text, const char* end) {
    if (ImGui::GetCurrentContext()->LogEnabled) ImGui::LogRenderedText(&pos, text, end);
}

[[nodiscard]] ImVec2 text_size(ImFont* font, const char* text, const char* end = nullptr) {
    return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text, end);
}

// Where the lines of `text` end when wrapped at `width`.
[[nodiscard]] std::vector<std::pair<const char*, const char*>> wrapped_lines(ImFont* font, const char* text, const float width) {
    std::vector<std::pair<const char*, const char*>> lines;
    const char* end = text + std::strlen(text);
    const char* at = text;
    while (at < end) {
        const char* stop = font->CalcWordWrapPositionA(1.0f, at, end, width);
        if (stop == at) stop = at + 1; // a word wider than the line: by a byte, no dead loop
        // A character whole.
        while (stop < end && (static_cast<unsigned char>(*stop) & 0xC0) == 0x80) ++stop;
        const char* line_end = stop;
        if (const char* newline = static_cast<const char*>(std::memchr(at, '\n', static_cast<std::size_t>(stop - at)))) {
            line_end = newline;
            stop = newline + 1;
        }
        lines.emplace_back(at, line_end);
        at = stop;
        while (at < end && *at == ' ') ++at;
    }
    return lines;
}

struct ButtonParts {
    const char* label_end = nullptr;
    bool icon = false;
    float icon_w = 0.0f, gap = 0.0f;     // the icon and the gap after it
    float text_w = 0.0f;                 // the label
    float key_gap = 0.0f, key_w = 0.0f;  // the key's name
    float menu_gap = 0.0f, menu_w = 0.0f; // the arrow
    float content = 0.0f;                // all of them
    float width = 0.0f, height = 0.0f;   // the button
};

[[nodiscard]] ButtonParts measure(const Icon icon, const char* label, const ButtonLook& look) {
    ButtonParts p;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float size = ImGui::GetFontSize();
    p.label_end = ImGui::FindRenderedTextEnd(label);
    const bool has_text = p.label_end > label;
    p.icon = icon != Icon::none && has_icon(ImGui::GetFont(), icon);
    if (p.icon) p.icon_w = icon_side(size);
    if (has_text) p.text_w = ImGui::CalcTextSize(label, p.label_end).x;
    if (p.icon && has_text) p.gap = icon_gap(size);
    if (look.key && look.key[0]) {
        ImFont* caption = font(Font::caption);
        p.key_w = text_size(caption, look.key).x;
        p.key_gap = std::round(size * 0.45f);
    }
    if (look.menu && has_icon(font(Font::caption), Icon::chevron_down)) {
        p.menu_w = icon_side(font(Font::caption)->FontSize);
        p.menu_gap = std::round(size * 0.2f);
    }
    p.content = p.icon_w + p.gap + p.text_w + p.key_gap + p.key_w + p.menu_gap + p.menu_w;
    // An icon alone: a square.
    const float pad = has_text || look.key || look.menu ? style.FramePadding.x : style.FramePadding.y;
    p.height = ImGui::GetFrameHeight();
    p.width = look.width > 0.0f ? look.width : std::ceil(p.content + pad * 2.0f);
    return p;
}

} // namespace

ImVec4 tone_colour(const Tone tone) {
    switch (tone) {
    case Tone::accent: return colour::accent_text;
    case Tone::good: return colour::good;
    case Tone::warn: return colour::warn;
    case Tone::bad: return colour::bad;
    case Tone::neutral: break;
    }
    return colour::text_dim;
}

ImU32 u32(const ImVec4& colour, const float alpha) {
    return ImGui::GetColorU32(with_alpha(colour, alpha));
}

const char* glyph(const Icon icon) {
    static const auto table = [] {
        std::array<std::array<char, 4>, icon_count> t{};
        for (std::size_t i = 0; i < icon_count; ++i) {
            const unsigned c = first_icon + static_cast<unsigned>(i);
            t[i] = {static_cast<char>(0xE0 | (c >> 12)), static_cast<char>(0x80 | ((c >> 6) & 0x3F)), static_cast<char>(0x80 | (c & 0x3F)), '\0'};
        }
        return t;
    }();
    const auto index = static_cast<std::size_t>(icon);
    if (index >= icon_count || !installed()) return "";
    return table[index].data();
}

std::string label(const Icon icon, const char* text) {
    return std::string(glyph(icon)) + (text ? text : "");
}

void install(const float scale) {
    auto& s = state();
    s.context = ImGui::GetCurrentContext();
    s.scale = std::clamp(scale, 1.0f, 2.0f);
    s.depth = 0;
    s.card_depth = 0;
    s.forms.clear();
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    // The program's own font stays the context's first: the game's windows'.
    if (atlas->Fonts.empty()) atlas->AddFontDefault();
    static const ImWchar ranges[] = {
        0x0020, 0x00FF, // Latin + Latin-1
        0x0400, 0x052F, // Cyrillic + supplement
        0x2010, 0x205E, // punctuation (dashes, quotes, ellipsis)
        0x2116, 0x2116, // numero sign
        0x2190, 0x2193, // arrows
        0x2212, 0x2212, // minus sign
        0,
    };
    const auto add = [&](const std::initializer_list<const char*> names, const float size, const float brighter) -> ImFont* {
        ImFontConfig config;
        // The thin strokes of small text a little denser on the dark.
        config.RasterizerMultiply = brighter;
        for (const auto& file : core::system_font_files(names))
            if (auto* loaded = atlas->AddFontFromFileTTF(file.c_str(), std::round(size * s.scale), &config, ranges)) return loaded;
        return nullptr;
    };
    // A proportional face with Cyrillic for the labels, its semibold for
    // the headings, a monospace one for the log, paths and numbers.
    const std::initializer_list<const char*> regular = {"segoeui.ttf", "Segoe UI", "tahoma.ttf", "Tahoma", "arial.ttf", "Arial",
                                                         "verdana.ttf", "Verdana", "DejaVuSans.ttf", "NotoSans-Regular.ttf"};
    const std::initializer_list<const char*> semibold = {"seguisb.ttf", "Segoe UI Semibold", "segoeuib.ttf", "Segoe UI Bold",
                                                          "tahomabd.ttf", "Tahoma Bold", "arialbd.ttf", "Arial Bold",
                                                          "DejaVuSans-Bold.ttf", "NotoSans-Bold.ttf"};
    const std::initializer_list<const char*> monospace = {"consola.ttf", "Consolas", "lucon.ttf", "Lucida Console", "cour.ttf",
                                                           "Courier New", "DejaVuSansMono.ttf"};
    ImFont* first = atlas->Fonts[0];
    ImFont* text = add(regular, 16.0f, 1.12f);
    ImFont* bold = add(semibold, 16.0f, 1.05f);
    ImFont* caption = add(regular, 14.0f, 1.15f);
    ImFont* heading = add(semibold, 20.0f, 1.0f);
    ImFont* title = add(semibold, 28.0f, 1.0f);
    ImFont* mono = add(monospace, 15.0f, 1.0f);
    if (!text) text = first;
    if (!bold) bold = text;
    if (!caption) caption = text;
    if (!heading) heading = bold;
    if (!title) title = heading;
    if (!mono) mono = first;
    s.fonts[static_cast<int>(Font::text)] = text;
    s.fonts[static_cast<int>(Font::bold)] = bold;
    s.fonts[static_cast<int>(Font::caption)] = caption;
    s.fonts[static_cast<int>(Font::heading)] = heading;
    s.fonts[static_cast<int>(Font::title)] = title;
    s.fonts[static_cast<int>(Font::mono)] = mono;

    // The icons: a square glyph for each in every font but the monospace
    // one, at the font's size, a little lower than the line's top (the
    // middle of the letters, not of the line).
    struct Placed {
        int rect;
        Icon icon;
    };
    std::vector<Placed> placed;
    std::vector<ImFont*> with_icons;
    // A font's size as it was asked for: ImFont::FontSize is set only by
    // the atlas' build, which comes after the icons are added.
    const auto size_of = [&](const ImFont* f) {
        if (f->FontSize > 0.0f) return f->FontSize;
        for (const ImFontConfig& config : atlas->Sources)
            if (config.DstFont == f && !config.MergeMode && config.SizePixels > 0.0f) return config.SizePixels;
        return 13.0f; // ImGui's own font
    };
    for (ImFont* f : {text, bold, caption, heading, title}) {
        if (std::find(with_icons.begin(), with_icons.end(), f) != with_icons.end()) continue;
        with_icons.push_back(f);
        const float font_size = size_of(f);
        const int side = static_cast<int>(icon_side(font_size));
        const float lower = std::round(font_size * 0.07f);
        for (std::size_t i = 0; i < icon_count; ++i) {
            const int rect = atlas->AddCustomRectFontGlyph(f, static_cast<ImWchar>(first_icon + i), side, side,
                                                           static_cast<float>(side) + icon_gap(font_size), {0.0f, lower});
            placed.push_back({rect, static_cast<Icon>(i)});
        }
    }
    atlas->Build();
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    atlas->GetTexDataAsAlpha8(&pixels, &width, &height);
    std::map<int, std::vector<std::vector<unsigned char>>> drawn; // by size, then by icon
    for (const auto& p : placed) {
        const ImFontAtlasCustomRect* rect = atlas->GetCustomRectByIndex(p.rect);
        if (!pixels || !rect->IsPacked()) continue;
        const int side = rect->Width;
        auto& of_size = drawn[side];
        if (of_size.empty()) of_size.resize(icon_count);
        auto& coverage = of_size[static_cast<std::size_t>(p.icon)];
        if (coverage.empty()) coverage = icon_coverage(p.icon, side);
        for (int row = 0; row < side && rect->Y + row < height; ++row)
            std::memcpy(pixels + static_cast<std::size_t>(rect->Y + row) * static_cast<std::size_t>(width) + rect->X,
                        coverage.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(side), static_cast<std::size_t>(side));
    }

    // The context's current font may be one the atlas no longer has
    // (cleared before another scale).
    if (const ImGuiContext* g = ImGui::GetCurrentContext(); !g->WithinFrameScope) ImGui::SetCurrentFont(ImGui::GetDefaultFont());

    s.style = make_style();
    s.style.ScaleAllSizes(s.scale);
}

bool installed() {
    const auto& s = state();
    return s.context != nullptr && s.context == ImGui::GetCurrentContext();
}

float scale() {
    return installed() ? state().scale : 1.0f;
}

float px(const float pixels) {
    const float scaled = std::round(pixels * scale());
    return pixels > 0.0f ? (std::max)(scaled, 1.0f) : scaled;
}

ImFont* font(const Font which) {
    const auto index = static_cast<std::size_t>(which);
    if (installed() && index < font_count && state().fonts[index]) return state().fonts[index];
    return ImGui::GetFont();
}

Scope::Scope(const bool on) {
    if (!on || !installed()) return;
    on_ = true;
    auto& s = state();
    if (s.depth++ > 0) return;
    ImGuiStyle& style = ImGui::GetStyle();
    s.saved = style;
    // A disabled block's alpha, when one is open, stays.
    const float alpha = style.Alpha;
    style = s.style;
    style.Alpha = alpha;
    ImGui::PushFont(s.fonts[static_cast<int>(Font::text)]);
}

Scope::~Scope() {
    if (!on_) return;
    auto& s = state();
    if (--s.depth > 0) return;
    ImGui::PopFont();
    ImGui::GetStyle() = s.saved;
}

FontScope::FontScope(const Font which) {
    ImGui::PushFont(font(which));
}

FontScope::~FontScope() {
    ImGui::PopFont();
}

// --- Buttons -------------------------------------------------------------

bool button(const Icon icon, const char* label, const ButtonLook& look) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const ImGuiStyle& style = ImGui::GetStyle();
    const ButtonParts p = measure(icon, label, look);
    const ImGuiID id = window->GetID(label);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, {pos.x + p.width, pos.y + p.height});
    ImGui::BeginDisabled(!look.enabled);
    ImGui::ItemSize(bb.GetSize(), style.FramePadding.y);
    if (!ImGui::ItemAdd(bb, id)) {
        ImGui::EndDisabled();
        return false;
    }
    bool hovered = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);
    const bool lit = look.selected || look.primary;
    ImVec4 ground;
    if (lit) ground = held && hovered ? mix(colour::accent, colour::base, 0.18f) : hovered ? colour::accent_hovered : colour::accent;
    else if (look.quiet) ground = held && hovered ? ImVec4{1.0f, 1.0f, 1.0f, 0.13f} : hovered ? ImVec4{1.0f, 1.0f, 1.0f, 0.075f} : ImVec4{};
    else ground = held && hovered ? colour::button_active : ImGui::GetStyleColorVec4(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    ImGui::RenderNavCursor(bb, id);
    if (ground.w > 0.0f) window->DrawList->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(ground), style.FrameRounding);
    // The rim ImGui's own buttons have.
    if (!lit && !look.quiet && style.FrameBorderSize > 0.0f)
        window->DrawList->AddRect(bb.Min, bb.Max, ImGui::GetColorU32(ImGuiCol_Border), style.FrameRounding, 0, style.FrameBorderSize);
    const ImVec4 ink = lit ? white : look.tone != Tone::neutral ? tone_colour(look.tone) : ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const ImVec4 icon_ink = ink;
    const ImVec4 quiet_ink = lit ? ImVec4{1.0f, 1.0f, 1.0f, 0.72f} : colour::text_dim;
    ImFont* text_font = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    float x = std::floor(bb.Min.x + (std::max)((p.width - p.content) * 0.5f, 0.0f));
    const float y = std::floor(bb.Min.y + (p.height - size) * 0.5f);
    if (p.icon) {
        window->DrawList->AddText(text_font, size, {x, y}, ImGui::GetColorU32(icon_ink), glyph(icon));
        x += p.icon_w + p.gap;
    }
    if (p.text_w > 0.0f) {
        window->DrawList->AddText(text_font, size, {x, y}, ImGui::GetColorU32(ink), label, p.label_end);
        log_text({x, y}, label, p.label_end);
        x += p.text_w;
    }
    if (p.key_w > 0.0f) {
        ImFont* caption = font(Font::caption);
        x += p.key_gap;
        // On the label's baseline.
        const float lower = std::round(text_font->Ascent * (size / text_font->FontSize) - caption->Ascent);
        draw_text(window->DrawList, caption, {x, y + lower}, ImGui::GetColorU32(quiet_ink), look.key);
        x += p.key_w;
    }
    if (p.menu_w > 0.0f) {
        ImFont* caption = font(Font::caption);
        x += p.menu_gap;
        draw_text(window->DrawList, caption, {x, y + std::round((size - caption->FontSize) * 0.5f)}, ImGui::GetColorU32(quiet_ink),
                  glyph(Icon::chevron_down));
    }
    ImGui::EndDisabled();
    return pressed && look.enabled;
}

float button_width(const Icon icon, const char* label, const ButtonLook& look) {
    return measure(icon, label, look).width;
}

float toolbar_divider_width() {
    return px(1.0f);
}

void toolbar_divider() {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return;
    const float height = ImGui::GetFrameHeight();
    const float width = toolbar_divider_width();
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, {pos.x + width, pos.y + height});
    ImGui::ItemSize(bb.GetSize(), ImGui::GetStyle().FramePadding.y);
    if (!ImGui::ItemAdd(bb, 0)) return;
    window->DrawList->AddRectFilled({pos.x, std::floor(pos.y + height * 0.18f)}, {pos.x + width, std::floor(pos.y + height * 0.82f)},
                                    ImGui::GetColorU32(colour::border));
}

// --- A toolbar that wraps ------------------------------------------------

namespace {

// Between a group's items, between groups (their line in the middle), between rows.
[[nodiscard]] float flow_gap() {
    return px(2.0f);
}
[[nodiscard]] float flow_group_gap() {
    return px(13.0f);
}
[[nodiscard]] float flow_row_gap() {
    return px(4.0f);
}

} // namespace

void Flow::measure(const float room) {
    places_.clear();
    next_ = 0;
    drawing_ = false;
    room_ = (std::max)(room, 1.0f);
    row_height_ = ImGui::GetFrameHeight();
    rows_ = 1;
}

bool Flow::item(const float width, const int group, const bool right) {
    if (!drawing_) {
        places_.push_back({.width = width, .group = group, .right = right});
        return false;
    }
    // One more than were measured (something changed between the passes):
    // not drawn in this frame.
    if (next_ >= places_.size()) return false;
    const Place& place = places_[next_++];
    const ImVec2 at{origin_.x + place.x, origin_.y + static_cast<float>(place.row) * (row_height_ + flow_row_gap())};
    if (place.line) {
        const float x = std::floor(at.x - flow_group_gap() * 0.5f);
        ImGui::GetWindowDrawList()->AddRectFilled({x, std::floor(at.y + row_height_ * 0.22f)}, {x + px(1.0f), std::floor(at.y + row_height_ * 0.78f)},
                                                  ImGui::GetColorU32(colour::border));
    }
    ImGui::SetCursorScreenPos(at);
    return true;
}

void Flow::arrange() {
    float x = 0.0f;
    int row = 0;
    int last_group = 0;
    bool empty = true; // the row has no item yet
    // The next of those that flow from the left.
    const auto put = [&](Place& place) {
        float gap = empty ? 0.0f : place.group == last_group ? flow_gap() : flow_group_gap();
        if (!empty && x + gap + place.width > room_) {
            ++row;
            x = 0.0f;
            gap = 0.0f;
            empty = true;
        }
        place.line = !empty && place.group != last_group;
        place.x = x + gap;
        place.row = row;
        x = place.x + place.width;
        last_group = place.group;
        empty = false;
    };
    for (Place& place : places_)
        if (!place.right) put(place);
    // Those at the right edge: how wide they are together.
    float together = 0.0f;
    bool any = false;
    int group = 0;
    for (const Place& place : places_) {
        if (!place.right) continue;
        if (any) together += place.group == group ? flow_gap() : flow_group_gap();
        together += place.width;
        group = place.group;
        any = true;
    }
    if (any) {
        const bool beside = empty || x + flow_group_gap() + together <= room_;
        if (beside || together <= room_) {
            if (!beside) ++row;
            float at = room_ - together;
            bool first = true;
            for (Place& place : places_) {
                if (!place.right) continue;
                if (!first) at += place.group == group ? flow_gap() : flow_group_gap();
                place.line = !first && place.group != group;
                place.x = std::floor(at);
                place.row = row;
                at += place.width;
                group = place.group;
                first = false;
            }
        } else {
            // Wider than a row: they flow on from the left, a row lower.
            if (!empty) {
                ++row;
                x = 0.0f;
                empty = true;
            }
            for (Place& place : places_)
                if (place.right) put(place);
        }
    }
    rows_ = row + 1;
}

void Flow::draw() {
    drawing_ = true;
    next_ = 0;
    origin_ = ImGui::GetCursorScreenPos();
}

void Flow::done() {
    drawing_ = false;
    // The rows as one item: what follows starts under them.
    ImGui::SetCursorScreenPos(origin_);
    ImGui::Dummy({room_, height()});
}

float Flow::height() const noexcept {
    return static_cast<float>(rows_) * row_height_ + static_cast<float>(rows_ - 1) * flow_row_gap();
}

// --- Sections, forms, cards ----------------------------------------------

void section(const char* title, const Icon icon) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return;
    const FontScope bold(Font::bold);
    const std::string text = label(icon, title);
    const char* end = ImGui::FindRenderedTextEnd(text.c_str());
    const ImVec2 size = ImGui::CalcTextSize(text.c_str(), end);
    const float height = size.y + px(4.0f);
    const ImVec2 pos = window->DC.CursorPos;
    const float right = window->WorkRect.Max.x;
    const ImRect bb(pos, {pos.x + size.x, pos.y + height});
    ImGui::ItemSize(bb.GetSize(), 0.0f);
    if (!ImGui::ItemAdd(bb, 0)) return;
    const float y = pos.y + height - size.y;
    window->DrawList->AddText({std::floor(pos.x), std::floor(y)}, ImGui::GetColorU32(colour::text_dim), text.c_str(), end);
    log_text({pos.x, y}, text.c_str(), end);
    const float from = pos.x + size.x + px(8.0f);
    const float line = std::floor(y + size.y * 0.55f);
    if (right > from) window->DrawList->AddRectFilled({from, line}, {right, line + 1.0f}, ImGui::GetColorU32(colour::border_soft));
}

bool begin_card(const char* id, const char* title, const Icon icon, const bool open_at_first) {
    auto& s = state();
    if (s.card_depth >= s.cards.size()) s.cards.emplace_back();
    Card& card = s.cards[s.card_depth++];
    card.drawn = false;
    card.open = false;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    card.drawn = true;
    ImGui::PushID(id);
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImGuiID header_id = window->GetID("##card");
    ImGuiStorage* storage = window->DC.StateStorage;
    bool open = storage->GetInt(header_id, open_at_first ? 1 : 0) != 0;

    card.min = window->DC.CursorPos;
    card.width = (std::max)(ImGui::GetContentRegionAvail().x, px(40.0f));
    card.header = ImGui::GetFrameHeight() + px(2.0f);
    card.pad = px(10.0f);
    // The card's ground under what is drawn on it, once its height is known.
    card.splitter.Split(window->DrawList, 2);
    card.splitter.SetCurrentChannel(window->DrawList, 1);

    const ImRect bb(card.min, {card.min.x + card.width, card.min.y + card.header});
    ImGui::ItemSize(bb.GetSize(), 0.0f);
    bool hovered = false, held = false;
    if (ImGui::ItemAdd(bb, header_id)) {
        if (ImGui::ButtonBehavior(bb, header_id, &hovered, &held)) {
            open = !open;
            storage->SetInt(header_id, open ? 1 : 0);
        }
        ImGui::RenderNavCursor(bb, header_id);
        ImFont* text_font = ImGui::GetFont();
        const float size = ImGui::GetFontSize();
        float x = card.min.x + px(8.0f);
        const float y = std::floor(card.min.y + (card.header - size) * 0.5f);
        if (has_icon(text_font, Icon::chevron_down)) {
            window->DrawList->AddText(text_font, size, {x, y}, ImGui::GetColorU32(colour::text_dim),
                                      glyph(open ? Icon::chevron_down : Icon::chevron_right));
            x += icon_side(size) + px(4.0f);
        }
        if (icon != Icon::none && has_icon(text_font, icon)) {
            window->DrawList->AddText(text_font, size, {x, y}, ImGui::GetColorU32(colour::accent_text), glyph(icon));
            x += icon_side(size) + icon_gap(size);
        }
        ImFont* bold = font(Font::bold);
        const ImVec4 clip(bb.Min.x, bb.Min.y, bb.Max.x - px(6.0f), bb.Max.y);
        window->DrawList->AddText(bold, bold->FontSize, {x, y}, ImGui::GetColorU32(ImGuiCol_Text), title, ImGui::FindRenderedTextEnd(title), 0.0f,
                                  &clip);
        log_text({x, y}, title, ImGui::FindRenderedTextEnd(title));
    }
    card.hovered = hovered;
    card.open = open;
    if (open) {
        // The body: inside the card's sides, a little under its header.
        ImGui::Indent(card.pad);
        card.work_max = window->WorkRect.Max.x;
        card.content_max = window->ContentRegionRect.Max.x;
        window->WorkRect.Max.x -= card.pad;
        window->ContentRegionRect.Max.x -= card.pad;
        window->DC.CursorPos.y += px(6.0f) - style.ItemSpacing.y;
    }
    return open;
}

void end_card() {
    auto& s = state();
    if (s.card_depth == 0) return;
    Card& card = s.cards[--s.card_depth];
    if (!card.drawn) return;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const ImGuiStyle& style = ImGui::GetStyle();
    float bottom = card.min.y + card.header;
    if (card.open) {
        ImGui::Unindent(card.pad);
        window->WorkRect.Max.x = card.work_max;
        window->ContentRegionRect.Max.x = card.content_max;
        bottom = (std::max)(bottom + px(6.0f), window->DC.CursorPos.y - style.ItemSpacing.y + px(8.0f));
    }
    // The next item under the card.
    window->DC.CursorPos = {card.min.x, bottom + style.ItemSpacing.y};
    window->DC.CursorMaxPos.y = (std::max)(window->DC.CursorMaxPos.y, bottom);
    window->DC.CursorPosPrevLine = {card.min.x + card.width, card.min.y};
    window->DC.PrevLineSize.y = bottom - card.min.y;
    window->DC.CurrLineSize.y = 0.0f;
    window->DC.PrevLineTextBaseOffset = 0.0f;
    window->DC.CurrLineTextBaseOffset = 0.0f;
    window->DC.IsSameLine = false;

    const float rounding = px(5.0f);
    const ImVec2 max{card.min.x + card.width, bottom};
    card.splitter.SetCurrentChannel(window->DrawList, 0);
    if (card.open) window->DrawList->AddRectFilled(card.min, max, ImGui::GetColorU32(card_colour), rounding);
    window->DrawList->AddRectFilled(card.min, {max.x, card.min.y + card.header},
                                    ImGui::GetColorU32(card.hovered ? mix(colour::raised, colour::field, 0.6f) : colour::raised), rounding,
                                    card.open ? ImDrawFlags_RoundCornersTop : ImDrawFlags_RoundCornersAll);
    window->DrawList->AddRect(card.min, max, ImGui::GetColorU32(colour::border_soft), rounding);
    card.splitter.Merge(window->DrawList);
    ImGui::PopID();
}

bool begin_form(const char* id, const float label_share) {
    ImGui::PushID(id);
    Form form;
    form.label_width = std::floor(std::clamp(ImGui::GetContentRegionAvail().x * label_share, px(84.0f), px(260.0f)));
    state().forms.push_back(form);
    return true;
}

void form_row(const char* text, const bool marked) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return;
    const auto& forms = state().forms;
    const float width = forms.empty() ? std::floor(ImGui::GetContentRegionAvail().x * 0.40f) : forms.back().label_width;
    const float left = window->DC.CursorPos.x;
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, marked ? colour::accent_text : colour::text_dim);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextUnformatted(text, ImGui::FindRenderedTextEnd(text));
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::SameLine();
    window->DC.CursorPos.x = left + width;
    ImGui::SetNextItemWidth(-FLT_MIN);
}

void form_wide(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour::text_dim);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text, ImGui::FindRenderedTextEnd(text));
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

float form_field_width() {
    const auto& forms = state().forms;
    const float avail = ImGui::GetContentRegionAvail().x;
    return (std::max)(avail - (forms.empty() ? std::floor(avail * 0.40f) : forms.back().label_width), 1.0f);
}

void end_form() {
    auto& forms = state().forms;
    if (!forms.empty()) forms.pop_back();
    ImGui::PopID();
}

float axes_width(const int count) {
    const float size = ImGui::GetFontSize();
    const float tag = std::round(size * 1.15f);
    // A number's room: "-1024.000", a place within a tile, whole in its field.
    const float number = ImGui::CalcTextSize("-1024.000").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    return static_cast<float>(count) * (tag + number) + static_cast<float>(count - 1) * ImGui::GetStyle().ItemInnerSpacing.x;
}

bool drag_axes(const char* id, double* values, const int count, const float speed, const char* format, const bool read_only) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems || count <= 0) return false;
    static constexpr const char* letters[] = {"X", "Y", "Z", "W"};
    const ImVec4 colours[] = {colour::axis_x, colour::axis_y, colour::axis_z, colour::text_dim};
    const ImGuiStyle& style = ImGui::GetStyle();
    const float full = ImGui::CalcItemWidth();
    const float size = ImGui::GetFontSize();
    const float tag = std::round(size * 1.15f);
    const float gap = style.ItemInnerSpacing.x;
    // In a row when each field has room for its number, else one under another.
    const bool row = full >= axes_width(count);
    const float cell = row ? std::floor((full - gap * static_cast<float>(count - 1)) / static_cast<float>(count)) : full;
    const float height = ImGui::GetFrameHeight();
    ImFont* bold = font(Font::bold);
    bool changed = false;
    ImGui::PushID(id);
    ImGui::BeginGroup();
    for (int i = 0; i < count && i < 4; ++i) {
        if (i > 0 && row) ImGui::SameLine(0.0f, gap);
        ImGui::PushID(i);
        // The axis' letter on its colour; the field's rounded corners lie on it.
        const ImVec2 pos = window->DC.CursorPos;
        const ImRect tag_bb(pos, {pos.x + tag, pos.y + height});
        ImGui::ItemSize(tag_bb.GetSize(), style.FramePadding.y);
        if (ImGui::ItemAdd(tag_bb, 0)) {
            window->DrawList->AddRectFilled(pos, {pos.x + tag + style.FrameRounding, pos.y + height},
                                            ImGui::GetColorU32(mix(colour::field, colours[i], 0.30f)), style.FrameRounding,
                                            ImDrawFlags_RoundCornersLeft);
            const ImVec2 letter = text_size(bold, letters[i]);
            draw_text(window->DrawList, bold, {pos.x + (tag - letter.x) * 0.5f, pos.y + (height - bold->FontSize) * 0.5f},
                      ImGui::GetColorU32(mix(colours[i], white, 0.25f)), letters[i]);
        }
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetNextItemWidth((std::max)(cell - tag, 1.0f));
        if (ImGui::DragScalar("##v", ImGuiDataType_Double, &values[i], speed, nullptr, nullptr, format,
                              read_only ? ImGuiSliderFlags_ReadOnly : ImGuiSliderFlags_None))
            changed = true;
        ImGui::PopID();
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed && !read_only;
}

bool search_field(const char* id, const char* hint_text, char* text, const std::size_t size) {
    std::string hint_line = label(Icon::search, hint_text);
    // A hint longer than the field ends in "...": no letter cut in half.
    const float room = ImGui::CalcItemWidth() - ImGui::GetStyle().FramePadding.x * 2.0f;
    if (ImGui::CalcTextSize(hint_line.c_str()).x > room) {
        const std::size_t least = std::strlen(glyph(Icon::search));
        std::string cut = hint_line;
        while (cut.size() > least) {
            // One character (UTF-8) shorter.
            std::size_t end = cut.size() - 1;
            while (end > least && (static_cast<unsigned char>(cut[end]) & 0xC0) == 0x80) --end;
            cut.resize(end);
            while (cut.size() > least && cut.back() == ' ') cut.pop_back();
            if (ImGui::CalcTextSize((cut + "...").c_str()).x <= room) break;
        }
        hint_line = cut.size() > least ? cut + "..." : cut;
    }
    return ImGui::InputTextWithHint(id, hint_line.c_str(), text, size);
}

bool begin_panel(const char* id, const ImVec2 size, const ImGuiChildFlags flags) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, card_colour);
    ImGui::PushStyleColor(ImGuiCol_Border, colour::border_soft);
    const bool shown = ImGui::BeginChild(id, size, flags | ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor(2);
    return shown;
}

void end_panel() {
    ImGui::EndChild();
}

bool tile_button(const char* id, const Icon icon, const char* title, const char* note_text, const ImVec2 size, const bool enabled) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const ImGuiID item = window->GetID(id);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, {pos.x + size.x, pos.y + size.y});
    ImGui::BeginDisabled(!enabled);
    ImGui::ItemSize(bb.GetSize(), 0.0f);
    if (!ImGui::ItemAdd(bb, item)) {
        ImGui::EndDisabled();
        return false;
    }
    bool hovered = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, item, &hovered, &held);
    const float rounding = px(8.0f);
    const ImVec4 ground = held && hovered ? colour::field : hovered ? mix(colour::raised, colour::field, 0.7f) : colour::raised;
    window->DrawList->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(ground), rounding);
    window->DrawList->AddRect(bb.Min, bb.Max, ImGui::GetColorU32(hovered ? colour::accent : colour::border), rounding, 0,
                              hovered ? px(1.5f) : 1.0f);
    ImGui::RenderNavCursor(bb, item);
    // The icon in a rounded square on the left, the title and the note
    // beside it; a low tile has a smaller square.
    const float pad = size.y >= px(76.0f) ? px(14.0f) : px(10.0f);
    const float square = std::floor((std::min)(px(46.0f), size.y - pad * 2.0f));
    const ImVec2 square_min{bb.Min.x + pad, std::floor(bb.Min.y + (size.y - square) * 0.5f)};
    window->DrawList->AddRectFilled(square_min, {square_min.x + square, square_min.y + square}, ImGui::GetColorU32(colour::accent_soft),
                                    px(8.0f));
    ImFont* large = font(square >= px(42.0f) ? Font::title : Font::heading);
    if (has_icon(large, icon)) {
        const float side = icon_side(large->FontSize);
        // Without the glyph's own lowering: in the square's middle.
        const float lower = std::round(large->FontSize * 0.07f);
        draw_text(window->DrawList, large, {square_min.x + (square - side) * 0.5f, square_min.y + (square - side) * 0.5f - lower},
                  ImGui::GetColorU32(white), glyph(icon));
    }
    ImFont* heading = font(Font::bold);
    ImFont* caption = font(Font::caption);
    const float text_left = square_min.x + square + px(12.0f);
    const float text_width = (std::max)(bb.Max.x - pad - text_left, px(20.0f));
    // The title in two lines at most; the note under it when the whole of it has room.
    auto title_lines = wrapped_lines(heading, title ? title : "", text_width);
    if (title_lines.size() > 2) title_lines.resize(2);
    const float title_line = heading->FontSize + px(1.0f);
    const float title_height = title_line * static_cast<float>(title_lines.size());
    auto lines = wrapped_lines(caption, note_text ? note_text : "", text_width);
    const float line = caption->FontSize + px(2.0f);
    if (title_height + px(4.0f) + line * static_cast<float>(lines.size()) > size.y - px(12.0f)) lines.clear();
    const float block = title_height + (lines.empty() ? 0.0f : px(4.0f) + line * static_cast<float>(lines.size()));
    float y = std::floor(bb.Min.y + (std::max)((size.y - block) * 0.5f, px(4.0f)));
    const ImVec4 clip(bb.Min.x, bb.Min.y, bb.Max.x - px(6.0f), bb.Max.y - px(2.0f));
    for (const auto& [from, to] : title_lines) {
        window->DrawList->AddText(heading, heading->FontSize, {text_left, y}, ImGui::GetColorU32(ImGuiCol_Text), from, to, 0.0f, &clip);
        y += title_line;
    }
    y += px(4.0f) - px(1.0f);
    for (const auto& [from, to] : lines) {
        window->DrawList->AddText(caption, caption->FontSize, {text_left, y}, ImGui::GetColorU32(colour::text_dim), from, to, 0.0f, &clip);
        y += line;
    }
    ImGui::EndDisabled();
    return pressed && enabled;
}

float picture_card_height(const float width, const int title_lines) {
    const float title = (font(Font::bold)->FontSize + px(1.0f)) * static_cast<float>(std::clamp(title_lines, 1, 2));
    return std::floor(width * 9.0f / 16.0f) + px(8.0f) + title + px(2.0f) + font(Font::caption)->FontSize + px(10.0f);
}

int picture_card_lines(const char* title, const float width) {
    return wrapped_lines(font(Font::bold), title ? title : "", (std::max)(width - px(10.0f) * 2.0f, px(20.0f))).size() > 1 ? 2 : 1;
}

bool picture_card(const char* id, const ImTextureID picture, const Icon icon, const char* title, const char* line, const float width,
                  const bool enabled, const int title_lines) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const ImGuiID item = window->GetID(id);
    ImFont* bold = font(Font::bold);
    ImFont* caption = font(Font::caption);
    const float image_height = std::floor(width * 9.0f / 16.0f);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, {pos.x + width, pos.y + picture_card_height(width, title_lines)});
    ImGui::BeginDisabled(!enabled);
    ImGui::ItemSize(bb.GetSize(), 0.0f);
    if (!ImGui::ItemAdd(bb, item)) {
        ImGui::EndDisabled();
        return false;
    }
    bool hovered = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, item, &hovered, &held);
    const float rounding = px(8.0f);
    ImDrawList* list = window->DrawList;
    list->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(hovered ? mix(colour::raised, colour::field, 0.7f) : colour::raised), rounding);
    const ImVec2 image_max{bb.Max.x, bb.Min.y + image_height};
    if (picture) {
        list->AddImageRounded(picture, bb.Min, image_max, {0.0f, 0.0f}, {1.0f, 1.0f}, ImGui::GetColorU32(held && hovered ? ImVec4{0.85f, 0.85f, 0.85f, 1.0f} : white),
                              rounding, ImDrawFlags_RoundCornersTop);
    } else {
        // No picture yet: the icon on a quiet ground.
        list->AddRectFilled(bb.Min, image_max, ImGui::GetColorU32(colour::field), rounding, ImDrawFlags_RoundCornersTop);
        ImFont* large = font(Font::title);
        if (has_icon(large, icon)) {
            const float side = icon_side(large->FontSize);
            const float lower = std::round(large->FontSize * 0.07f);
            draw_text(list, large, {bb.Min.x + (width - side) * 0.5f, bb.Min.y + (image_height - side) * 0.5f - lower},
                      ImGui::GetColorU32(colour::text_faint), glyph(icon));
        }
    }
    list->AddRect(bb.Min, bb.Max, ImGui::GetColorU32(hovered ? colour::accent : colour::border), rounding, 0, hovered ? px(1.5f) : 1.0f);
    ImGui::RenderNavCursor(bb, item);
    // The title under the picture, wrapped; its last line takes what is
    // left of it, dots where that does not fit. Then the dim line.
    const float pad = px(10.0f);
    const float left = bb.Min.x + pad, right = bb.Max.x - pad;
    float y = image_max.y + px(8.0f);
    const char* title_end = ImGui::FindRenderedTextEnd(title);
    const std::string title_text(title, title_end);
    const auto title_rows = wrapped_lines(bold, title_text.c_str(), right - left);
    const int shown = std::clamp(static_cast<int>(title_rows.size()), 1, std::clamp(title_lines, 1, 2));
    ImGui::PushFont(bold);
    for (int i = 0; i < shown && i < static_cast<int>(title_rows.size()); ++i) {
        const auto& [from, to] = title_rows[static_cast<std::size_t>(i)];
        const char* row_end = i == shown - 1 ? title_text.c_str() + title_text.size() : to;
        ImGui::RenderTextEllipsis(list, {left, y}, {right, y + bold->FontSize}, right, right, from, row_end, nullptr);
        y += bold->FontSize + px(1.0f);
    }
    ImGui::PopFont();
    y += px(2.0f);
    if (line && *line) {
        ImGui::PushFont(caption);
        ImGui::PushStyleColor(ImGuiCol_Text, enabled ? colour::text_dim : colour::warn);
        ImGui::RenderTextEllipsis(list, {left, y}, {right, y + caption->FontSize}, right, right, line, nullptr, nullptr);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
    ImGui::EndDisabled();
    return pressed && enabled;
}

// --- Dialogs ---------------------------------------------------------------

bool begin_dialog(const char* title, const float width) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    // In the middle when it appears, and again when the window's size
    // changes: a dialog is not left outside a window made smaller.
    auto& s = state();
    if (s.dialogs_in.x != viewport->Size.x || s.dialogs_in.y != viewport->Size.y) {
        s.dialogs_in = viewport->Size;
        s.dialogs_frame = ImGui::GetFrameCount();
    }
    ImGui::SetNextWindowPos(viewport->GetCenter(), s.dialogs_frame == ImGui::GetFrameCount() ? ImGuiCond_Always : ImGuiCond_Appearing, {0.5f, 0.5f});
    // As high as its content.
    ImGui::SetNextWindowSize({(std::min)(px(width), (std::max)(viewport->WorkSize.x - px(32.0f), px(200.0f))), 0.0f}, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18.0f), px(14.0f)});
    const bool open = ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::PopStyleVar();
    return open;
}

void end_dialog() {
    ImGui::EndPopup();
}

DialogChoice dialog_buttons(const char* ok, const char* cancel, const bool ok_enabled, const bool keys, const char* other) {
    const float least = px(96.0f);
    const float ok_width = (std::max)(button_width(Icon::none, ok, {.primary = true}), least);
    const float other_width = other ? (std::max)(button_width(Icon::none, other), least) : 0.0f;
    const float cancel_width = cancel ? (std::max)(button_width(Icon::none, cancel), least) : 0.0f;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    ImGui::Dummy({0.0f, px(4.0f)});
    const float room = ImGui::GetContentRegionAvail().x;
    const float all = ok_width + (other ? gap + other_width : 0.0f) + (cancel ? gap + cancel_width : 0.0f);
    // In a row at the right; with no room for the row, one under another,
    // each as wide as the dialog.
    const bool row = all <= room;
    if (row) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - all);
    DialogChoice choice = DialogChoice::none;
    if (button(Icon::none, ok, {.primary = true, .enabled = ok_enabled, .width = row ? ok_width : room})) choice = DialogChoice::ok;
    if (other) {
        if (row) ImGui::SameLine(0.0f, gap);
        if (button(Icon::none, other, {.width = row ? other_width : room})) choice = DialogChoice::other;
    }
    if (cancel) {
        if (row) ImGui::SameLine(0.0f, gap);
        if (button(Icon::none, cancel, {.width = row ? cancel_width : room})) choice = DialogChoice::cancel;
    }
    if (keys && choice == DialogChoice::none && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
        if (ok_enabled && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) choice = DialogChoice::ok;
        else if (cancel && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) choice = DialogChoice::cancel;
    }
    return choice;
}

bool checkbox(const char* label, bool* value) {
    ImGui::PushID(label);
    bool changed = ImGui::Checkbox("##box", value);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(label, ImGui::FindRenderedTextEnd(label));
    ImGui::PopTextWrapPos();
    if (ImGui::IsItemClicked()) {
        *value = !*value;
        changed = true;
    }
    ImGui::PopID();
    return changed;
}

void same_line_for_box(const char* label) {
    same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label, nullptr, true).x);
}

// --- Small things --------------------------------------------------------

void chip(const char* text, const Tone tone) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return;
    ImFont* caption = font(Font::caption);
    const char* end = ImGui::FindRenderedTextEnd(text);
    const ImVec2 size = text_size(caption, text, end);
    const float pad_x = px(7.0f);
    const float height = (std::max)(caption->FontSize + px(4.0f), ImGui::GetFontSize());
    const ImVec2 pos = window->DC.CursorPos;
    // In the text's line: as high as it, a little wider.
    const float lower = window->DC.CurrLineTextBaseOffset;
    const ImRect bb({pos.x, pos.y + lower}, {pos.x + size.x + pad_x * 2.0f, pos.y + lower + height});
    ImGui::ItemSize({bb.GetWidth(), height}, 0.0f);
    if (!ImGui::ItemAdd(bb, 0)) return;
    const ImVec4 ink = tone_colour(tone);
    window->DrawList->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(with_alpha(ink, 0.16f)), height * 0.5f);
    draw_text(window->DrawList, caption, {bb.Min.x + pad_x, bb.Min.y + (height - caption->FontSize) * 0.5f}, ImGui::GetColorU32(ink), text, end);
}

void dot(const Tone tone) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return;
    const float size = ImGui::GetFontSize();
    const float radius = std::round(size * 0.24f);
    const ImVec2 pos = window->DC.CursorPos;
    const float lower = window->DC.CurrLineTextBaseOffset;
    const ImRect bb({pos.x, pos.y + lower}, {pos.x + radius * 2.0f + px(2.0f), pos.y + lower + size});
    ImGui::ItemSize({bb.GetWidth(), size}, 0.0f);
    if (!ImGui::ItemAdd(bb, 0)) return;
    window->DrawList->AddCircleFilled({bb.Min.x + radius + px(1.0f), std::floor(bb.Min.y + size * 0.55f)}, radius,
                                      ImGui::GetColorU32(tone_colour(tone)));
}

void key_cap(const char* key) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return;
    ImFont* caption = font(Font::caption);
    const ImVec2 size = text_size(caption, key);
    const float pad_x = px(5.0f);
    const float height = (std::max)(caption->FontSize + px(3.0f), ImGui::GetFontSize());
    const ImVec2 pos = window->DC.CursorPos;
    const float lower = window->DC.CurrLineTextBaseOffset;
    const ImRect bb({pos.x, pos.y + lower}, {pos.x + (std::max)(size.x + pad_x * 2.0f, height), pos.y + lower + height});
    ImGui::ItemSize({bb.GetWidth(), height}, 0.0f);
    if (!ImGui::ItemAdd(bb, 0)) return;
    window->DrawList->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(colour::field), px(4.0f));
    window->DrawList->AddRect(bb.Min, bb.Max, ImGui::GetColorU32(colour::border), px(4.0f));
    draw_text(window->DrawList, caption, {bb.Min.x + (bb.GetWidth() - size.x) * 0.5f, bb.Min.y + (height - caption->FontSize) * 0.5f},
              ImGui::GetColorU32(colour::text_dim), key);
}

void hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour::text_dim);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void note(const Icon icon, const char* text, const Tone tone) {
    const ImVec4 ink = tone_colour(tone);
    ImGui::PushStyleColor(ImGuiCol_Text, ink);
    if (icon != Icon::none && has_icon(ImGui::GetFont(), icon)) {
        ImGui::TextUnformatted(glyph(icon));
        ImGui::SameLine(0.0f, 0.0f);
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

namespace {

// A text in the line of the item before it, cut with "..." at the edge of
// what the window shows; a note with room for less than a few letters is
// not drawn (the window scrolls to it).
void row_part(const char* text, const float gap, const ImVec4& ink, const bool note) {
    ImGui::SameLine(0.0f, gap);
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return;
    const char* end = ImGui::FindRenderedTextEnd(text);
    const ImVec2 size = ImGui::CalcTextSize(text, end);
    const ImVec2 pos{window->DC.CursorPos.x, window->DC.CursorPos.y + window->DC.CurrLineTextBaseOffset};
    const ImRect bb(pos, {pos.x + size.x, pos.y + size.y});
    ImGui::ItemSize(size, 0.0f);
    if (!ImGui::ItemAdd(bb, 0)) return;
    const float edge = (std::min)(bb.Max.x, window->InnerClipRect.Max.x - px(2.0f));
    if (edge <= bb.Min.x) return;
    if (note && edge < bb.Max.x && edge - bb.Min.x < ImGui::GetFontSize() * 2.0f) return;
    ImGui::PushStyleColor(ImGuiCol_Text, ink);
    ImGui::RenderTextEllipsis(window->DrawList, bb.Min, {edge, bb.Max.y}, edge, edge, text, end, &size);
    ImGui::PopStyleColor();
}

} // namespace

void row_text(const char* text) {
    row_part(text, 0.0f, ImGui::GetStyleColorVec4(ImGuiCol_Text), false);
}

void row_note(const char* text, const Tone tone) {
    row_part(text, px(8.0f), tone_colour(tone), true);
}

void empty_state(const Icon icon, const char* title, const char* text) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < px(40.0f)) return;
    ImFont* large = font(Font::title);
    ImFont* bold = font(Font::bold);
    ImFont* body = ImGui::GetFont();
    const float body_size = ImGui::GetFontSize();
    const float width = (std::min)(avail.x - px(16.0f), px(420.0f));
    const bool with_icon = has_icon(large, icon);
    const auto title_lines = wrapped_lines(bold, title ? title : "", width);
    const auto text_lines = wrapped_lines(body, text ? text : "", width);
    const float icon_h = with_icon ? icon_side(large->FontSize) + px(10.0f) : 0.0f;
    const float title_h = static_cast<float>(title_lines.size()) * (bold->FontSize + px(2.0f));
    const float text_h = static_cast<float>(text_lines.size()) * (body_size + px(2.0f));
    const float block = icon_h + title_h + (text_lines.empty() ? 0.0f : px(4.0f)) + text_h;
    const ImVec2 pos = window->DC.CursorPos;
    // In the middle of what is left, a little above it; under the last item when there is no room.
    const float top = pos.y + (std::max)((avail.y - block) * 0.42f, px(10.0f));
    const float centre = pos.x + avail.x * 0.5f;
    float y = top;
    if (with_icon) {
        const float side = icon_side(large->FontSize);
        draw_text(window->DrawList, large, {centre - side * 0.5f, y}, ImGui::GetColorU32(colour::text_faint), glyph(icon));
        y += icon_h;
    }
    for (const auto& [from, to] : title_lines) {
        const float w = text_size(bold, from, to).x;
        draw_text(window->DrawList, bold, {centre - w * 0.5f, y}, ImGui::GetColorU32(colour::text), from, to);
        y += bold->FontSize + px(2.0f);
    }
    if (!text_lines.empty()) y += px(4.0f);
    for (const auto& [from, to] : text_lines) {
        const float w = body->CalcTextSizeA(body_size, FLT_MAX, 0.0f, from, to).x;
        window->DrawList->AddText(body, body_size, {std::floor(centre - w * 0.5f), std::floor(y)}, ImGui::GetColorU32(colour::text_dim), from, to);
        y += body_size + px(2.0f);
    }
    ImGui::Dummy({avail.x, y - pos.y});
}

// --- Messages that fade --------------------------------------------------

void toast(const Icon icon, const std::string& text, const Tone tone, const float seconds, const char* key) {
    if (!ImGui::GetCurrentContext()) return;
    auto& list = state().toasts;
    const double now = ImGui::GetTime();
    // The same message again, or the next one of its key: in the place
    // of the last, its time from the start (shown at once, not faded in).
    for (auto& t : list)
        if (key ? t.key == key : t.key.empty() && t.text == text) {
            const bool shown = now - t.born > 0.12 && now - t.born < static_cast<double>(t.seconds);
            t.icon = icon;
            t.text = text;
            t.tone = tone;
            t.born = shown ? now - 0.12 : now;
            t.seconds = seconds;
            return;
        }
    if (list.size() >= 4) list.erase(list.begin());
    list.push_back({icon, text, tone, now, seconds, key ? key : ""});
}

void draw_toasts(ImDrawList* list, const ImVec2 anchor, const float width) {
    auto& all = state().toasts;
    const double now = ImGui::GetTime();
    std::erase_if(all, [&](const Toast& t) { return now - t.born > static_cast<double>(t.seconds) || now < t.born; });
    if (all.empty() || !list) return;
    ImFont* body = font(Font::text);
    const float size = body->FontSize;
    const float pad_x = px(12.0f), pad_y = px(7.0f);
    const float line = size + px(2.0f);
    float bottom = anchor.y;
    for (auto it = all.rbegin(); it != all.rend(); ++it) {
        const float age = static_cast<float>(now - it->born);
        const float left = it->seconds - age;
        const float alpha = std::clamp((std::min)(age / 0.12f, left / 0.45f), 0.0f, 1.0f);
        const bool with_icon = has_icon(body, it->icon);
        const float icon_width = with_icon ? icon_side(size) + icon_gap(size) : 0.0f;
        // A long one (an error's text) in lines, none wider than the picture allows.
        const float room = (std::max)((std::min)(width, px(620.0f)) - pad_x * 2.0f - icon_width, px(80.0f));
        const auto lines = wrapped_lines(body, it->text.c_str(), room);
        float text_width = 0.0f;
        for (const auto& [from, to] : lines) text_width = (std::max)(text_width, text_size(body, from, to).x);
        const float box_width = pad_x * 2.0f + icon_width + text_width;
        const float height = pad_y * 2.0f + size + line * static_cast<float>(lines.empty() ? 0 : lines.size() - 1);
        const ImVec2 min{std::floor(anchor.x - box_width * 0.5f), std::floor(bottom - height)};
        const ImVec2 max{min.x + box_width, min.y + height};
        const float rounding = lines.size() > 1 ? px(10.0f) : height * 0.5f;
        const ImVec4 ink = it->tone == Tone::neutral ? colour::accent_text : tone_colour(it->tone);
        list->AddRectFilled(min, max, ImGui::GetColorU32(with_alpha(colour::raised, 0.96f * alpha)), rounding);
        list->AddRect(min, max, ImGui::GetColorU32(with_alpha(mix(colour::border, ink, 0.35f), alpha)), rounding);
        float x = min.x + pad_x;
        if (with_icon) {
            draw_text(list, body, {x, min.y + pad_y}, ImGui::GetColorU32(with_alpha(ink, alpha)), glyph(it->icon));
            x += icon_width;
        }
        float y = min.y + pad_y;
        for (const auto& [from, to] : lines) {
            draw_text(list, body, {x, y}, ImGui::GetColorU32(with_alpha(colour::text, alpha)), from, to);
            y += line;
        }
        bottom = min.y - px(6.0f);
    }
}

int toast_count() {
    return static_cast<int>(state().toasts.size());
}

// --- Over the picture ----------------------------------------------------

float picture_line(ImDrawList* list, const ImVec2 corner, const float width, const Icon icon, const char* name, const char* key,
                   const char* words) {
    if (!list) return corner.y;
    ImFont* body = font(Font::text);
    ImFont* bold = font(Font::bold);
    ImFont* caption = font(Font::caption);
    const float size = body->FontSize;
    const float pad_x = px(10.0f), pad_y = px(6.0f);
    const float line = size + px(2.0f);
    const bool with_icon = has_icon(body, icon);
    const float icon_width = with_icon ? icon_side(size) + icon_gap(size) : 0.0f;
    const float name_width = name && *name ? text_size(bold, name).x : 0.0f;
    const bool with_key = key && *key;
    const float key_text = with_key ? text_size(caption, key).x : 0.0f;
    const float key_height = caption->FontSize + px(3.0f);
    const float key_width = with_key ? (std::max)(key_text + px(5.0f) * 2.0f, key_height) : 0.0f;
    const float head = icon_width + name_width + (with_key ? px(7.0f) + key_width : 0.0f);
    // The words after the head in its line; under it, from the left, when
    // the line has no room for them.
    const float room = (std::max)(width - pad_x * 2.0f, px(120.0f));
    const float gap = px(10.0f);
    const bool has_words = words && *words;
    auto lines = has_words ? wrapped_lines(body, words, (std::max)(room - head - gap, px(40.0f))) : std::vector<std::pair<const char*, const char*>>();
    const bool under = has_words && (lines.size() > 1 || room - head - gap < px(160.0f));
    if (under) lines = wrapped_lines(body, words, room);
    float words_width = 0.0f;
    for (const auto& [from, to] : lines) words_width = (std::max)(words_width, text_size(body, from, to).x);
    const float inner = under ? (std::max)(head, words_width) : head + (has_words ? gap + words_width : 0.0f);
    const float rows = under ? 1.0f + static_cast<float>(lines.size()) : 1.0f;
    const float height = pad_y * 2.0f + size + line * (rows - 1.0f);
    const ImVec2 min{std::floor(corner.x), std::floor(corner.y - height)};
    const ImVec2 max{min.x + pad_x * 2.0f + inner, min.y + height};
    list->AddRectFilled(min, max, ImGui::GetColorU32(with_alpha(colour::base, 0.84f)), px(8.0f));
    list->AddRect(min, max, ImGui::GetColorU32(with_alpha(colour::border, 0.9f)), px(8.0f));
    float x = min.x + pad_x;
    const float y = min.y + pad_y;
    if (with_icon) {
        draw_text(list, body, {x, y}, ImGui::GetColorU32(colour::accent_text), glyph(icon));
        x += icon_width;
    }
    if (name_width > 0.0f) {
        draw_text(list, bold, {x, y}, ImGui::GetColorU32(colour::text), name);
        x += name_width;
    }
    if (with_key) {
        x += px(7.0f);
        const ImVec2 key_min{std::floor(x), std::floor(y + (size - key_height) * 0.5f)};
        list->AddRectFilled(key_min, {key_min.x + key_width, key_min.y + key_height}, ImGui::GetColorU32(colour::field), px(4.0f));
        list->AddRect(key_min, {key_min.x + key_width, key_min.y + key_height}, ImGui::GetColorU32(colour::border), px(4.0f));
        draw_text(list, caption, {key_min.x + (key_width - key_text) * 0.5f, key_min.y + (key_height - caption->FontSize) * 0.5f},
                  ImGui::GetColorU32(colour::text_dim), key);
        x += key_width;
    }
    float words_y = under ? y + line : y;
    const float words_x = under ? min.x + pad_x : x + gap;
    for (const auto& [from, to] : lines) {
        draw_text(list, body, {words_x, words_y}, ImGui::GetColorU32(colour::text_dim), from, to);
        words_y += line;
    }
    return min.y;
}

} // namespace openrts::ui::look
