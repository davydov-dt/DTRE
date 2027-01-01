// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "asset_tiles.hpp"

#include <openrts/assets/model_import.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/ui/look.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>

namespace openrts::editor {

namespace {

// Pictures asked for in a frame: fewer than the viewer keeps
// (EditorThumbnails::kept), or they would push each other out.
constexpr int most_pictures = 288;

// The end of the line `text` starts, `width` wide: in its second half after a
// blank, "_" or "-", or before ".", when there is one, else where it is full.
const char* line_end(const char* text, const char* end, const float width) {
    const char* to = text;
    (void)ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), width, 0.0f, text, end, &to);
    if (to >= end) return end;
    if (to == text) { // narrower than a letter: one of them all the same
        ++to;
        while (to < end && (static_cast<unsigned char>(*to) & 0xC0) == 0x80) ++to;
        return to;
    }
    for (const char* at = to; at > text + (to - text) / 2; --at)
        if (*at == '.' || at[-1] == ' ' || at[-1] == '_' || at[-1] == '-') return at;
    return to;
}

int lines_of(const std::string& text, const float width) {
    int lines = 0;
    for (const char *at = text.c_str(), *end = at + text.size(); at < end; ++lines) {
        at = line_end(at, end, width);
        while (at < end && *at == ' ') ++at;
    }
    return std::max(lines, 1);
}

// Each line in the middle of `width`.
void draw_lines(ImDrawList& draw, const ImVec2 pos, const std::string& text, const float width, const ImU32 colour) {
    float y = pos.y;
    for (const char *at = text.c_str(), *end = at + text.size(); at < end; y += ImGui::GetTextLineHeight()) {
        const char* to = line_end(at, end, width);
        const float wide = ImGui::CalcTextSize(at, to).x;
        draw.AddText({std::floor(pos.x + (width - wide) * 0.5f), y}, colour, at, to);
        at = to;
        while (at < end && *at == ' ') ++at;
    }
}

// "x.material.json5": MATERIAL; "x.s": S.
std::string kind_letters(const std::string_view name) {
    auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot + 1 >= name.size()) return "?";
    auto kind = name.substr(dot + 1);
    if (kind == "json5" && dot > 0)
        if (const auto before = name.rfind('.', dot - 1); before != std::string_view::npos && before > 0) kind = name.substr(before + 1, dot - before - 1);
    std::string out(kind.substr(0, 10));
    for (auto& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

// Its picture has a ground of its own (a prefab's is of its models, a material's its ball).
bool is_model(const std::string& path) {
    return assets::model_file(path) != assets::ModelFile::none || scene::prefab_file(path) || project::material_file(path);
}

// A file with no picture: a sheet with a turned corner, its kind on it.
// Quiet: the pictures beside it are what one looks at.
void draw_kind(ImDrawList& draw, const ImVec2 min, const ImVec2 max, const std::string& name) {
    const float side = max.x - min.x, w = std::floor(side * 0.56f), h = std::floor(side * 0.72f), fold = std::floor(side * 0.15f);
    const ImVec2 a{std::floor((min.x + max.x - w) * 0.5f), std::floor((min.y + max.y - h) * 0.5f)}, b{a.x + w, a.y + h};
    const ImVec2 sheet[] = {a, {b.x - fold, a.y}, {b.x, a.y + fold}, b, {a.x, b.y}};
    draw.AddConvexPolyFilled(sheet, 5, ImGui::GetColorU32(ImGuiCol_Text, 0.07f));
    draw.AddPolyline(sheet, 5, ImGui::GetColorU32(ImGuiCol_Text, 0.22f), ImDrawFlags_Closed, 1.0f);
    const ImVec2 corner[] = {{b.x - fold, a.y}, {b.x, a.y + fold}, {b.x - fold, a.y + fold}};
    draw.AddConvexPolyFilled(corner, 3, ImGui::GetColorU32(ImGuiCol_Text, 0.22f));
    const auto letters = kind_letters(name);
    // As large as fits, no larger than a heading.
    float size = std::min(side * 0.2f, ImGui::GetFontSize() * 1.6f);
    auto* font = ImGui::GetFont();
    const float wide = font->CalcTextSizeA(size, FLT_MAX, 0.0f, letters.c_str()).x;
    if (wide > w * 0.84f) size *= w * 0.84f / wide;
    const auto room = font->CalcTextSizeA(size, FLT_MAX, 0.0f, letters.c_str());
    draw.AddText(font, size, {std::floor((a.x + b.x - room.x) * 0.5f), std::floor((a.y + b.y + fold - room.y) * 0.5f)}, ImGui::GetColorU32(ImGuiCol_Text, 0.6f),
                 letters.c_str());
}

// A folder: its back with the tab, its front over it. `up`: the way out.
void draw_folder(ImDrawList& draw, const ImVec2 min, const ImVec2 max, const bool up) {
    const float side = max.x - min.x, w = side * 0.66f, h = w * 0.76f;
    const ImVec2 a{std::floor((min.x + max.x - w) * 0.5f), std::floor((min.y + max.y - h) * 0.5f)}, b{a.x + w, a.y + h};
    const float r = std::max(2.0f, side * 0.035f);
    // The accent, the back darker (over the tile, not see-through).
    const auto accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    const auto shade = [&](const float k) { return ImGui::GetColorU32(ImVec4{accent.x * k, accent.y * k, accent.z * k, 1.0f}); };
    const auto back = shade(0.50f), front = shade(0.78f);
    draw.AddRectFilled(a, {a.x + w * 0.42f, a.y + h * 0.4f}, back, r);
    draw.AddRectFilled({a.x, a.y + h * 0.12f}, b, back, r);
    draw.AddRectFilled({a.x, a.y + h * 0.26f}, b, front, r);
    if (!up) return;
    // The folder over this one: an arrow on it.
    const ImVec2 c{(a.x + b.x) * 0.5f, a.y + h * 0.63f};
    const float arm = h * 0.17f, thick = std::max(2.0f, side * 0.025f);
    const auto white = IM_COL32(255, 255, 255, 235);
    draw.AddLine({c.x, c.y + arm * 1.2f}, {c.x, c.y - arm}, white, thick);
    const ImVec2 head[] = {{c.x - arm, c.y}, {c.x, c.y - arm}, {c.x + arm, c.y}};
    draw.AddPolyline(head, 3, white, 0, thick);
}

} // namespace

TileEvents draw_tiles(TileView& view, const char* id, const ImVec2 area, const int count, const std::string& place, const std::string& list, const std::function<AssetTile(int)>& tile,
                      const std::function<Thumbnail(const std::string&)>& thumbnail, const int scroll_to, const std::function<void(int)>& on_item) {
    TileEvents events;
    if (!ImGui::BeginChild(id, area, ImGuiChildFlags_Borders)) {
        ImGui::EndChild();
        return events;
    }
    const auto& style = ImGui::GetStyle();
    view.size = std::clamp(view.size, TileView::least, TileView::most);
    // As many as fit, then a little wider so that they fill the row.
    const float width = ImGui::GetContentRegionAvail().x, gap = style.ItemSpacing.x;
    const float least = view.size * ui::look::scale(); // with the interface's scale, as its letters
    const int columns = std::max(1, static_cast<int>((width + gap) / (least + gap)));
    const float side = std::floor(std::min((width - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns), least * 1.3f));
    const float pad = std::max(4.0f, std::floor(side * 0.05f)), line = ImGui::GetTextLineHeight(), picture = side - pad * 2.0f;
    const int rows = (count + columns - 1) / columns;
    // Each row as high as its longest name.
    const auto laid_for = list + "\n" + std::to_string(count) + "|" + std::to_string(static_cast<int>(side)) + "|" + std::to_string(columns) + "|"
                          + std::to_string(static_cast<int>(ImGui::GetFontSize() * 10.0f));
    if (view.laid_for != laid_for) {
        view.laid_for = laid_for;
        view.tops.assign(1, 0.0f);
        for (int r = 0; r < rows; ++r) {
            int lines = 1;
            for (int i = r * columns; i < std::min(count, (r + 1) * columns); ++i) {
                const auto t = tile(i);
                lines = std::max(lines, lines_of(t.name, picture) + (t.note.empty() ? 0 : lines_of(t.note, picture)));
            }
            view.tops.push_back(view.tops.back() + picture + pad * 2.5f + line * static_cast<float>(lines) + gap);
        }
    }
    const bool elsewhere = view.place != place;
    if (elsewhere) view.place = place;
    if (scroll_to >= 0 && scroll_to < count) {
        const auto row = static_cast<std::size_t>(scroll_to / columns);
        ImGui::SetScrollY(std::max(0.0f, (view.tops[row] + view.tops[row + 1] - ImGui::GetWindowHeight()) * 0.5f));
    } else if (elsewhere) {
        ImGui::SetScrollY(0.0f);
    }
    // The rows in sight, and one more each way for the keyboard.
    const float top = ImGui::GetScrollY(), bottom = top + ImGui::GetWindowHeight();
    const auto first_row = static_cast<int>(std::upper_bound(view.tops.begin(), view.tops.end(), top) - view.tops.begin()) - 1;
    const auto last_row = static_cast<int>(std::lower_bound(view.tops.begin(), view.tops.end(), bottom) - view.tops.begin());
    const auto origin = ImGui::GetCursorPos();
    auto& draw = *ImGui::GetWindowDrawList();
    const float rounding = std::max(style.FrameRounding, 4.0f);
    int pictures = 0;
    for (int r = std::max(0, first_row - 1); r < std::min(rows, last_row + 1); ++r) {
        const float height = view.tops[static_cast<std::size_t>(r) + 1] - view.tops[static_cast<std::size_t>(r)] - gap;
        for (int i = r * columns; i < std::min(count, (r + 1) * columns); ++i) {
            const auto t = tile(i);
            ImGui::PushID(i);
            ImGui::SetCursorPos({origin.x + static_cast<float>(i % columns) * (side + gap), origin.y + view.tops[static_cast<std::size_t>(r)]});
            const bool pressed = ImGui::InvisibleButton("##tile", {side, height}, ImGuiButtonFlags_EnableNav);
            const bool hovered = ImGui::IsItemHovered();
            if (pressed) events.clicked = i;
            if ((hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) || (pressed && t.folder && !ImGui::IsMouseReleased(ImGuiMouseButton_Left))) events.opened = i;
            const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            if (on_item) on_item(i);
            if (ImGui::IsRectVisible(min, max)) {
                draw.AddRectFilled(min, max, ImGui::GetColorU32(t.chosen ? ImGuiCol_Header : hovered ? ImGuiCol_HeaderHovered : ImGuiCol_FrameBg, t.chosen ? 1.0f : hovered ? 0.5f : 0.35f),
                                   rounding);
                const ImVec2 a{min.x + pad, min.y + pad}, b{a.x + picture, a.y + picture};
                if (t.folder) {
                    draw_folder(draw, a, b, t.up);
                } else {
                    Thumbnail shown{.state = Thumbnail::State::failed};
                    if (!t.picture.empty() && thumbnail && pictures < most_pictures) {
                        shown = thumbnail(t.picture);
                        if (shown.state != Thumbnail::State::failed) ++pictures;
                    }
                    if (shown.state == Thumbnail::State::ready) {
                        // A texture may be see-through and dark: something behind it.
                        if (!is_model(t.picture)) draw.AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_Text, 0.16f), rounding);
                        draw.AddImageRounded(shown.texture, a, b, {0, 0}, {1, 1}, IM_COL32_WHITE, rounding);
                    } else {
                        draw_kind(draw, a, b, t.name);
                    }
                }
                const float under = b.y + pad * 0.5f;
                draw_lines(draw, {a.x, under}, t.name, picture, ImGui::GetColorU32(ImGuiCol_Text));
                if (!t.note.empty())
                    draw_lines(draw, {a.x, under + line * static_cast<float>(lines_of(t.name, picture))}, t.note, picture, ImGui::GetColorU32(t.note_colour));
                if (t.chosen) draw.AddRect(min, max, ImGui::GetColorU32(ImGuiCol_CheckMark), rounding, 0, ui::look::px(2.0f));
            }
            ImGui::PopID();
        }
    }
    ImGui::SetCursorPos({origin.x, origin.y + std::max(0.0f, view.tops.back() - gap)});
    ImGui::Dummy({0.0f, 0.0f});
    ImGui::EndChild();
    return events;
}

} // namespace openrts::editor
