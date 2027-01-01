// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// How the hump console looks as a block one (hump_look.hpp).

#include "hump_look.hpp"

#include <openrts/diagram/draw.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string_view>

#include <imgui_internal.h>

namespace openrts::dispatch::hump_look {

namespace {

int plates = 0;

constexpr std::pair<ImGuiCol, ImU32> plate_colours[] = {
    {ImGuiCol_Text, ink},
    {ImGuiCol_TextDisabled, IM_COL32(98, 88, 70, 255)},
    {ImGuiCol_WindowBg, tile},
    {ImGuiCol_ChildBg, tile},
    {ImGuiCol_Border, rust},
    {ImGuiCol_Separator, tile_dark},
    {ImGuiCol_TableHeaderBg, IM_COL32(213, 200, 170, 255)},
    {ImGuiCol_TableBorderStrong, IM_COL32(168, 150, 114, 255)},
    {ImGuiCol_TableBorderLight, tile_dark},
    {ImGuiCol_TableRowBg, IM_COL32(241, 234, 216, 255)},
    {ImGuiCol_TableRowBgAlt, IM_COL32(234, 225, 204, 255)},
    {ImGuiCol_ScrollbarBg, tile_beside},
    {ImGuiCol_ScrollbarGrab, IM_COL32(150, 134, 104, 255)},
    {ImGuiCol_ScrollbarGrabHovered, IM_COL32(128, 112, 84, 255)},
    {ImGuiCol_ScrollbarGrabActive, IM_COL32(106, 92, 68, 255)},
};

float brightness(const ImU32 c) {
    return static_cast<float>(c >> IM_COL32_R_SHIFT & 0xFF) * 0.3f + static_cast<float>(c >> IM_COL32_G_SHIFT & 0xFF) * 0.59f + static_cast<float>(c >> IM_COL32_B_SHIFT & 0xFF) * 0.11f;
}

// With the style's transparency: a console that does not work is pale.
ImU32 seen(const ImU32 c) { return ImGui::GetColorU32(c); }

} // namespace

Plates::Plates() {
    ++plates;
    for (const auto& [what, colour] : plate_colours) ImGui::PushStyleColor(what, colour);
}
Plates::~Plates() {
    ImGui::PopStyleColor(static_cast<int>(std::size(plate_colours)));
    --plates;
}
bool on_plates() noexcept { return plates > 0; }

ImU32 tone_ink(const Tone tone) { return on_plates() ? diagram::mix(tone_colour(tone), IM_COL32(0, 0, 0, 255), 0.45f) : tone_colour(tone); }

bool key(const char* label, const bool lit, const ImU32 colour, const ImVec2 size_asked) {
    const char* const end = ImGui::FindRenderedTextEnd(label);
    ImFont* const font = ImGui::GetFont();
    float text = ImGui::GetFontSize();
    const ImVec2 needs = font->CalcTextSizeA(text, FLT_MAX, 0.0f, label, end);
    const ImVec2 size{size_asked.x > 0.0f ? size_asked.x : needs.x + 16.0f, size_asked.y > 0.0f ? size_asked.y : ImGui::GetFrameHeight()};
    const bool pressed = ImGui::InvisibleButton(label, size);
    const bool down = ImGui::IsItemActive(), over = ImGui::IsItemHovered();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    auto* list = ImGui::GetWindowDrawList();
    constexpr ImU32 black = IM_COL32(0, 0, 0, 255), body = IM_COL32(50, 54, 57, 255);
    ImU32 face = lit ? diagram::mix(colour, black, 0.12f) : body;
    if (down) face = diagram::mix(face, black, 0.25f);
    else if (over) face = diagram::mix(face, IM_COL32_WHITE, 0.14f);
    const float round = 4.0f;
    if (lit) list->AddRect({a.x - 1.5f, a.y - 1.5f}, {b.x + 1.5f, b.y + 1.5f}, seen((colour & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 120)), round + 1.5f, 0, 3.0f);
    list->AddRectFilled({a.x, a.y + 1.0f}, {b.x, b.y + 1.0f}, seen(IM_COL32(0, 0, 0, 90)), round);
    list->AddRectFilled(a, b, seen(diagram::mix(face, black, 0.35f)), round);
    const float press = down ? 1.0f : 0.0f;
    list->AddRectFilled({a.x + 1.0f, a.y + 1.0f + press}, {b.x - 1.0f, b.y - 2.0f + press}, seen(face), round - 1.0f);
    list->AddLine({a.x + round, a.y + 1.5f + press}, {b.x - round, a.y + 1.5f + press}, seen(diagram::mix(face, IM_COL32_WHITE, 0.25f)), 1.0f);
    const float room = size.x - 8.0f;
    if (needs.x > room) text = std::max(11.0f, std::floor(text * room / needs.x));
    const ImVec2 s = font->CalcTextSizeA(text, FLT_MAX, 0.0f, label, end);
    const ImU32 letters = brightness(face) > 135.0f ? ink : IM_COL32(240, 242, 236, 255);
    list->PushClipRect(a, b, true);
    list->AddText(font, text, {std::floor((a.x + b.x - s.x) / 2), std::floor((a.y + b.y - s.y) / 2 - 0.5f + press)}, seen(letters), label, end);
    list->PopClipRect();
    return pressed;
}

void lever(const char* id, const char* name, const char* key, const char* arrow, const char* note, const bool up, const bool stays, const ImVec2 size, ImFont* bold) {
    (void)ImGui::InvisibleButton(id, size);
    const bool down = ImGui::IsItemActive(), over = ImGui::IsItemHovered();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    auto* list = ImGui::GetWindowDrawList();
    ImFont* const font = bold ? bold : ImGui::GetFont();
    const float x = std::floor((a.x + b.x) / 2) + 0.5f, letters = ImGui::GetFontSize();
    // As large as there is room for.
    const auto text = [&](const char* words, const float y, float height, const ImU32 colour) {
        const float room = size.x - 2.0f, needs = font->CalcTextSizeA(height, FLT_MAX, 0.0f, words).x;
        if (needs > room) height = std::max(9.0f, std::floor(height * room / needs));
        caps(list, font, height, {x, y}, seen(colour), words);
        return std::min(needs, room);
    };
    if (over || down) list->AddRectFilled({a.x + 0.5f, a.y}, {b.x - 0.5f, b.y}, seen((chosen & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, down ? 60 : 30)), 3.0f);
    const float top = a.y + letters * 0.55f;
    if (up) list->AddRectFilled({a.x + 1.0f, top - letters * 0.5f}, {b.x - 1.0f, top + letters * 0.5f}, seen(amber), 2.0f);
    (void)text(name, top, letters, ink);
    // The nut and the stick out of it, thicker to its end.
    const float under = letters * 0.55f, y = std::floor((top + b.y - under) / 2) + 0.5f, r = 7.0f, reach = std::max(10.0f, (b.y - a.y - 3.2f * letters) / 2 - 3.0f) * (up ? -1.0f : 1.0f);
    const ImVec2 tip{x, y + reach};
    if (up) list->AddCircleFilled(tip, 10.0f, seen(IM_COL32(255, 176, 32, 110)), 20);
    list->AddCircleFilled({x + 0.5f, y + 1.5f}, r + 1.0f, seen(IM_COL32(0, 0, 0, 70)), 20);
    list->AddCircleFilled({x, y}, r, seen(IM_COL32(128, 128, 124, 255)), 20);
    list->AddCircle({x, y}, r, seen(IM_COL32(72, 72, 70, 255)), 20, 1.0f);
    list->AddCircleFilled({x, y}, r * 0.55f, seen(IM_COL32(44, 44, 44, 255)), 16);
    list->AddQuadFilled({x - 2.0f, y}, {x + 2.0f, y}, {tip.x + 3.8f, tip.y}, {tip.x - 3.8f, tip.y}, seen(IM_COL32(24, 24, 25, 255)));
    list->AddCircleFilled(tip, 4.3f, seen(IM_COL32(24, 24, 25, 255)), 16);
    list->AddCircleFilled({tip.x - 1.2f, tip.y - 1.4f}, 1.5f, seen(IM_COL32(150, 150, 150, 255)), 8);
    if (stays) diagram::draw_icon(list, "lock", {x, up ? y + r + 8.0f : y - r - 8.0f}, 11.0f, seen(ink), seen(tile));
    if (*note != 0) {
        list->AddRectFilled({a.x + 0.5f, b.y - under - letters * 0.52f}, {b.x - 0.5f, b.y - under + letters * 0.52f}, seen(IM_COL32(190, 40, 32, 255)), 3.0f);
        (void)text(note, b.y - under, letters - 2.0f, IM_COL32_WHITE);
    } else if (*arrow != 0) {
        const float half = std::min(size.x / 2 - 1.0f, letters * 0.62f);
        list->AddRectFilled({x - half, b.y - under - letters * 0.52f}, {x + half, b.y - under + letters * 0.52f}, seen(chosen), 3.0f);
        caps(list, font, letters, {x, b.y - under}, seen(IM_COL32_WHITE), arrow);
    } else if (*key != 0) {
        (void)text(key, b.y - under, letters - 2.0f, IM_COL32(98, 88, 70, 255));
    }
}

void display(ImDrawList* list, const ImVec2 at, const ImVec2 size, const char* text, const bool lit, ImFont* font) {
    const ImVec2 b{at.x + size.x, at.y + size.y};
    list->AddRectFilled({at.x - 2.0f, at.y - 2.0f}, {b.x + 2.0f, b.y + 2.0f}, seen(IM_COL32(70, 74, 72, 255)), 4.0f);
    list->AddRectFilled(at, b, seen(IM_COL32(38, 6, 6, 255)), 3.0f);
    list->AddRectFilled(at, {b.x, at.y + size.y * 0.42f}, seen(IM_COL32(255, 120, 110, 16)), 3.0f);
    const float height = size.y * 0.86f;
    const ImVec2 s = font->CalcTextSizeA(height, FLT_MAX, 0.0f, text);
    const ImVec2 p{std::floor((at.x + b.x - s.x) / 2), std::floor((at.y + b.y - s.y) / 2)};
    if (lit)
        for (const ImVec2 d : {ImVec2{-1, 0}, ImVec2{1, 0}, ImVec2{0, -1}, ImVec2{0, 1}}) list->AddText(font, height, {p.x + d.x, p.y + d.y}, seen(IM_COL32(255, 40, 30, 60)), text);
    list->AddText(font, height, p, seen(lit ? IM_COL32(255, 62, 48, 255) : IM_COL32(104, 26, 22, 255)), text);
}

void begin_plate(const char* name, const ImVec2 size, ImFont* bold) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {9.0f, 7.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 4.0f);
    ImGui::BeginChild(name, size, ImGuiChildFlags_Borders);
    ImGui::PopStyleVar(2);
    const char* const end = ImGui::FindRenderedTextEnd(name);
    if (end == name) return;
    ImFont* const font = bold ? bold : ImGui::GetFont();
    const float height = ImGui::GetFontSize();
    const ImVec2 s = font->CalcTextSizeA(height, FLT_MAX, 0.0f, name, end);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled({p.x + 1.0f, p.y + 1.0f}, {p.x + s.x + 13.0f, p.y + height + 3.0f}, IM_COL32(0, 0, 0, 60), 1.0f);
    list->AddRectFilled(p, {p.x + s.x + 12.0f, p.y + height + 2.0f}, IM_COL32(244, 245, 240, 255), 1.0f);
    list->AddText(font, height, {p.x + 6.0f, p.y + 1.0f}, ink, name, end);
    ImGui::Dummy({s.x + 12.0f, height + 2.0f});
}
void end_plate() { ImGui::EndChild(); }

float caps(ImDrawList* list, ImFont* font, const float size, const ImVec2 centre, const ImU32 colour, const char* text, const bool left) {
    const float width = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text).x;
    // The capitals and the digits of the interface's faces: from 0.17 to 0.81 of the line.
    list->AddText(font, size, {std::floor(left ? centre.x : centre.x - width / 2), std::round(centre.y - size * 0.49f)}, colour, text);
    return width;
}

} // namespace openrts::dispatch::hump_look
