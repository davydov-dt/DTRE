// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The consoles' panels as data: blocks and the items of their rows drawn by
// ImGui (include/openrts/dispatch/blocks.hpp).

#include "blocks_internal.hpp"
#include "hump_look.hpp"

#include <openrts/dispatch/client.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <numbers>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using ui::tr;
using ui::trf;

namespace detail {

Face face(const Context& context, const std::string_view name) {
    ImFont* ui = ImGui::GetFont();
    const Face plain{ui, ImGui::GetFontSize()};
    if (name.empty() || !context.fonts) return plain;
    const Fonts& f = *context.fonts;
    const auto of = [&](ImFont* font) { return font ? Face{font, font->FontSize} : plain; };
    if (name == "bold") return of(f.bold);
    if (name == "small") return {ui, 13.0f};
    if (name == "heading") return of(f.heading);
    if (name == "title") return of(f.title);
    if (name == "sans") return of(f.diagram.sans);
    if (name == "sans_bold") return of(f.diagram.sans_bold);
    if (name == "mono") return of(f.diagram.mono_bold);
    return plain;
}

ImU32 text_colour(const Tone tone, const bool dim) {
    if (dim) return ImGui::GetColorU32(ImGuiCol_TextDisabled);
    return tone_colour(tone);
}

ImVec2 text_size(const Face& f, const std::string& s, const float wrap) {
    return f.font->CalcTextSizeA(f.size, FLT_MAX, wrap, s.c_str(), s.c_str() + s.size());
}

void text_at(ImDrawList* list, const Face& f, const ImVec2 at, const ImU32 colour, const std::string& s, const float wrap) {
    list->AddText(f.font, f.size, {std::floor(at.x), std::floor(at.y)}, colour, s.c_str(), s.c_str() + s.size(), wrap);
}

namespace {
bool is_status_icon(const std::string_view name) {
    return name == "ok" || name == "fail" || name == "info" || name == "question" || name == "warn" || name == "clock" || name == "check" ||
           name == "user" || name == "net";
}

} // namespace

void any_icon(ImDrawList* list, const std::string_view name, const ImVec2 centre, const float size, const ImU32 colour, const ImU32 background) {
    if (is_status_icon(name)) status_icon(list, name, centre, size, colour, background);
    else diagram::draw_icon(list, name, centre, size, colour, background);
}

// A pie of what is left: the plan's timers.
void countdown_at(ImDrawList* list, const ImVec2 centre, const float r, const float fraction, const ImU32 colour, const ImU32 background) {
    list->AddCircleFilled(centre, r, diagram::mix(colour, background, 0.8f), 24);
    const float f = std::clamp(fraction, 0.0f, 1.0f);
    if (f > 0.0f) {
        const float a0 = -std::numbers::pi_v<float> / 2;
        list->PathLineTo(centre);
        list->PathArcTo(centre, r, a0, a0 + f * 2.0f * std::numbers::pi_v<float>, 24);
        list->PathFillConcave(colour);
    }
    list->AddCircle(centre, r, colour, 24, 1.5f);
}

void dashes(ImDrawList* list, const ImVec2 a, const ImVec2 b, const ImU32 colour, const float width, const float dash, const float gap) {
    const float len = std::hypot(b.x - a.x, b.y - a.y);
    if (len <= 0.0f) return;
    const ImVec2 u{(b.x - a.x) / len, (b.y - a.y) / len};
    for (float t = 0.0f; t < len; t += dash + gap) {
        const float e = std::min(len, t + dash);
        list->AddLine({a.x + u.x * t, a.y + u.y * t}, {a.x + u.x * e, a.y + u.y * e}, colour, width);
    }
}

} // namespace detail

using namespace detail;

namespace {

ImVec2 operator+(const ImVec2 a, const ImVec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }

std::map<std::string, BlockDraw, std::less<>>& registry() {
    static std::map<std::string, BlockDraw, std::less<>> kinds;
    return kinds;
}

// Wrapped text at the cursor in the room left, as an item.
void text_block(const Face& f, const ImU32 colour, const std::string& s, const float indent = 0.0f) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = std::max(40.0f, ImGui::GetContentRegionAvail().x - indent);
    const ImVec2 size = text_size(f, s, width);
    text_at(ImGui::GetWindowDrawList(), f, {p.x + indent, p.y}, colour, s, width);
    ImGui::Dummy({indent + size.x, size.y});
}

ImU32 lamp_colour(const std::string& name) {
    if (name.empty()) return diagram::colour("lamp_off");
    const ImU32 c = diagram::colour("lamp_" + name);
    return c == IM_COL32(255, 0, 255, 255) ? diagram::colour(name) : c;
}

// ---------------------------------------------------------------- items

ImVec2 button_size(const Item& it, const Context& context) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const Face small = face(context, "small");
    const float label_w = ImGui::CalcTextSize(it.text.c_str()).x;
    const float sub_w = it.sub.empty() ? 0.0f : text_size(small, it.sub).x;
    const float key_w = it.key.empty() ? 0.0f : text_size(small, it.key).x + 14.0f;
    float w = std::ceil(std::max(label_w + key_w, sub_w) + 2 * style.FramePadding.x + 8.0f);
    if (it.width > 0.0f) w = it.width;
    float h = it.sub.empty() ? ImGui::GetFrameHeight() : 42.0f;
    if (it.height > 0.0f) h = it.height;
    return {w, h};
}

bool button_at(Item& it, Context& context, const ImVec2 p, const ImVec2 size) {
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetCursorScreenPos(p);
    if (it.disabled) ImGui::BeginDisabled();
    const bool pressed = ImGui::InvisibleButton("##button", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    ImU32 fill = 0;
    if (it.responsible || it.tone == Tone::error) {
        const ImU32 base = diagram::colour("error");
        fill = diagram::mix(base, window, held || it.chosen ? 0.2f : hovered ? 0.45f : 0.68f);
    } else if (it.tone != Tone::normal && it.tone != Tone::disabled) {
        fill = diagram::mix(tone_colour(it.tone), window, held || it.chosen ? 0.3f : hovered ? 0.5f : 0.66f);
    } else {
        fill = ImGui::GetColorU32(it.chosen || held ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    }
    if (it.disabled) fill = diagram::mix(fill, window, 0.45f);
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(p, p + size, fill, style.FrameRounding);
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    if (it.chosen) list->AddRect(p, p + size, diagram::mix(ImGui::GetColorU32(ImGuiCol_Text), fill, 0.25f), style.FrameRounding);
    const Face small = face(context, "small");
    const float label_w = ImGui::CalcTextSize(it.text.c_str()).x;
    const float key_w = it.key.empty() ? 0.0f : text_size(small, it.key).x + 14.0f;
    const float th = ImGui::GetTextLineHeight();
    list->PushClipRect(p, p + size, true);
    if (it.wrap && it.sub.empty() && label_w > size.x - 2 * style.FramePadding.x) {
        // A label longer than the button goes on in further lines (buttons_block gave it the height).
        const float inner = std::max(40.0f, size.x - 2 * style.FramePadding.x);
        const float lines = ImGui::CalcTextSize(it.text.c_str(), nullptr, false, inner).y;
        list->AddText(nullptr, 0.0f, {std::floor(p.x + style.FramePadding.x), std::floor(p.y + (size.y - lines) / 2)}, text, it.text.c_str(), nullptr, inner);
    } else if (it.sub.empty()) {
        const float x = it.key.empty() ? p.x + (size.x - label_w) / 2 : p.x + (size.x - label_w - key_w) / 2;
        list->AddText({std::floor(x), std::floor(p.y + (size.y - th) / 2)}, text, it.text.c_str());
        if (!it.key.empty())
            text_at(list, small, {p.x + size.x - key_w + 6.0f, p.y + (size.y - small.size) / 2}, diagram::mix(text, fill, 0.35f), it.key);
    } else {
        const float sub_w = text_size(small, it.sub).x;
        const float lines = th + small.size + 3.0f;
        const float top = p.y + (size.y - lines) / 2;
        list->AddText({std::floor(p.x + (size.x - label_w) / 2), std::floor(top)}, text, it.text.c_str());
        text_at(list, small, {p.x + (size.x - sub_w) / 2, top + th + 3.0f}, diagram::mix(text, fill, 0.3f), it.sub);
    }
    list->PopClipRect();
    if (it.disabled) ImGui::EndDisabled();
    if (pressed && !it.action.empty()) context.actions.push_back(it.action);
    return pressed;
}

std::string toggle_text(const Item& it) {
    return trf("%s: %s", it.text.c_str(), it.on ? tr("on") : tr("off (a toggle)"));
}

ImVec2 toggle_size(const Item& it) {
    const ImGuiStyle& style = ImGui::GetStyle();
    return {std::ceil(ImGui::CalcTextSize(toggle_text(it).c_str()).x + 2 * style.FramePadding.x + 16.0f), ImGui::GetFrameHeight()};
}

bool toggle_at(Item& it, Context& context, const ImVec2 p, const ImVec2 size) {
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetCursorScreenPos(p);
    if (it.disabled) ImGui::BeginDisabled();
    const bool pressed = ImGui::InvisibleButton("##toggle", size);
    const bool hovered = ImGui::IsItemHovered();
    if (pressed) {
        it.on = !it.on;
        if (!it.action.empty()) context.actions.push_back(it.action);
    }
    const std::string text = toggle_text(it);
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    ImU32 fill = ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    if (it.on && !hovered) fill = diagram::mix(ImGui::GetColorU32(ImGuiCol_ButtonActive), window, 0.25f);
    if (it.disabled) fill = diagram::mix(fill, window, 0.45f);
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(p, p + size, fill, style.FrameRounding);
    ImU32 dot = it.on ? diagram::colour("ok") : diagram::mix(ImGui::GetColorU32(ImGuiCol_TextDisabled), fill, 0.3f);
    if (it.disabled) dot = diagram::mix(dot, window, 0.5f);
    list->AddCircleFilled({p.x + style.FramePadding.x + 5, p.y + size.y / 2}, 4.5f, dot, 12);
    list->AddText({p.x + style.FramePadding.x + 14, p.y + style.FramePadding.y}, ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
    if (it.disabled) ImGui::EndDisabled();
    return pressed;
}

float segment_width(const std::string& option) {
    return std::ceil(ImGui::CalcTextSize(option.c_str()).x + 2 * ImGui::GetStyle().FramePadding.x + 16.0f);
}

// A combo's or an input's width: its own; below zero what is left of the row
// from the cursor (the whole of a table's cell); 160 px when not said.
float field_width(const Item& it) {
    if (it.width > 0.0f) return it.width;
    if (it.width < 0.0f) return std::max(40.0f, ImGui::GetContentRegionAvail().x + it.width + 1.0f);
    return 160.0f;
}

ImVec2 item_size(const Item& it, const Context& context, const float wrap) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float fh = ImGui::GetFrameHeight();
    const std::string& k = it.kind;
    if (k == "text") {
        const Face f = face(context, it.font);
        ImVec2 s = text_size(f, it.text, it.wrap ? std::max(40.0f, wrap) : 0.0f);
        if (it.wrap) s.x = std::max(40.0f, wrap);
        if (it.width > 0.0f) s.x = it.width;
        return s;
    }
    if (k == "key") return text_size(face(context, "small"), it.text);
    if (k == "chip") return {chip_width({it.text, it.tone, it.icon}), fh};
    if (k == "train") return diagram::train_badge_size(it.train, 14.0f);
    if (k == "button") return button_size(it, context);
    if (k == "toggle") return toggle_size(it);
    if (k == "radio" || k == "check") return {fh + style.ItemInnerSpacing.x + ImGui::CalcTextSize(it.text.c_str()).x, fh};
    if (k == "combo" || k == "input" || k == "slider") {
        const float w = field_width(it);
        const float label = it.sub.empty() || k == "input" ? 0.0f : style.ItemInnerSpacing.x + ImGui::CalcTextSize(it.sub.c_str()).x;
        return {w + label, fh};
    }
    if (k == "progress") return {it.width > 0.0f ? it.width : 160.0f, it.height > 0.0f ? it.height : fh};
    if (k == "countdown") {
        const float r = it.height > 0.0f ? it.height / 2 : 8.0f;
        const float tw = it.text.empty() ? 0.0f : 6.0f + text_size(face(context, it.font), it.text).x;
        return {2 * r + tw, std::max(2 * r, ImGui::GetTextLineHeight())};
    }
    if (k == "lamp") return {it.flashing ? 20.0f : 14.0f, 14.0f};
    if (k == "icon") {
        const float s = it.width > 0.0f ? it.width : 16.0f;
        return {s, s};
    }
    if (k == "mark") {
        const float r = it.width > 0.0f ? it.width / 2 : 10.0f;
        return {2 * r, 2 * r};
    }
    if (k == "gap") return {it.width, 1.0f};
    if (k == "segment") {
        float w = 0.0f;
        for (const auto& o : it.options) w += segment_width(o);
        return {w, fh + 2.0f};
    }
    return {0.0f, 0.0f};
}

void item_draw(Item& it, Context& context, const ImVec2 p, const ImVec2 size) {
    const ImGuiStyle& style = ImGui::GetStyle();
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const std::string& k = it.kind;
    if (k == "text") {
        text_at(list, face(context, it.font), p, text_colour(it.tone, it.dim), it.text, it.wrap ? size.x : 0.0f);
    } else if (k == "key") {
        text_at(list, face(context, "small"), p, ImGui::GetColorU32(ImGuiCol_TextDisabled), it.text);
    } else if (k == "chip") {
        ImGui::SetCursorScreenPos({p.x, p.y - 1.0f});
        chip({it.text, it.tone, it.icon});
    } else if (k == "train") {
        diagram::draw_train_badge(list, p, it.train, nullptr, 14.0f, IM_COL32(12, 13, 16, 255), it.dim, true);
    } else if (k == "button") {
        button_at(it, context, p, size);
    } else if (k == "toggle") {
        toggle_at(it, context, p, size);
    } else if (k == "radio" || k == "check") {
        ImGui::SetCursorScreenPos(p);
        if (it.disabled) ImGui::BeginDisabled();
        bool changed = false;
        if (k == "radio") {
            if (ImGui::RadioButton(it.text.c_str(), it.on)) {
                it.on = true;
                changed = true;
            }
        } else {
            changed = ImGui::Checkbox(it.text.c_str(), &it.on);
        }
        if (it.disabled) ImGui::EndDisabled();
        if (changed && !it.action.empty()) context.actions.push_back(it.action);
    } else if (k == "combo") {
        ImGui::SetCursorScreenPos(p);
        if (it.disabled) ImGui::BeginDisabled();
        ImGui::SetNextItemWidth(field_width(it));
        if (ImGui::BeginCombo("##combo", it.text.c_str())) {
            for (const auto& o : it.options)
                if (ImGui::Selectable(o.c_str(), o == it.text)) {
                    it.text = o;
                    if (!it.action.empty()) context.actions.push_back(it.action + ":" + o);
                }
            ImGui::EndCombo();
        }
        if (!it.sub.empty()) {
            ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
            ImGui::TextUnformatted(it.sub.c_str());
        }
        if (it.disabled) ImGui::EndDisabled();
    } else if (k == "input") {
        ImGui::SetCursorScreenPos(p);
        if (it.disabled) ImGui::BeginDisabled();
        char buffer[512];
        const std::size_t length = std::min(it.text.size(), sizeof buffer - 1);
        std::memcpy(buffer, it.text.data(), length);
        buffer[length] = 0;
        ImGui::SetNextItemWidth(field_width(it));
        if (ImGui::InputTextWithHint("##input", it.sub.c_str(), buffer, sizeof buffer)) it.text = buffer;
        if (it.disabled) ImGui::EndDisabled();
    } else if (k == "slider") {
        const float w = field_width(it);
        ImGui::SetCursorScreenPos(p);
        ImGui::InvisibleButton("##slider", {w, size.y});
        if (ImGui::IsItemActive()) it.fraction = std::clamp((ImGui::GetIO().MousePos.x - p.x) / w, 0.0f, 1.0f);
        list->AddRectFilled(p, {p.x + w, p.y + size.y}, ImGui::GetColorU32(ImGuiCol_FrameBg), style.FrameRounding);
        const float gx = p.x + 2 + (w - 14) * std::clamp(it.fraction, 0.0f, 1.0f);
        list->AddRectFilled({gx, p.y + 2}, {gx + 10, p.y + size.y - 2}, ImGui::GetColorU32(ImGuiCol_SliderGrab), style.GrabRounding);
        const float tw = ImGui::CalcTextSize(it.text.c_str()).x;
        list->AddText({p.x + (w - tw) / 2, p.y + style.FramePadding.y}, ImGui::GetColorU32(ImGuiCol_Text), it.text.c_str());
        if (!it.sub.empty())
            list->AddText({p.x + w + style.ItemInnerSpacing.x, p.y + style.FramePadding.y}, ImGui::GetColorU32(ImGuiCol_Text), it.sub.c_str());
    } else if (k == "progress") {
        const ImU32 col = it.tone == Tone::normal ? diagram::colour("release") : tone_colour(it.tone);
        const float edge = p.x + size.x * std::clamp(it.fraction, 0.0f, 1.0f);
        list->AddRectFilled(p, p + size, ImGui::GetColorU32(ImGuiCol_FrameBg), style.FrameRounding);
        list->AddRectFilled(p, {edge, p.y + size.y}, col, style.FrameRounding);
        if (!it.text.empty()) {
            // Dark over the filled part, light over the rest.
            const float tw = ImGui::CalcTextSize(it.text.c_str()).x;
            const ImVec2 at{p.x + (size.x - tw) / 2, p.y + (size.y - ImGui::GetTextLineHeight()) / 2};
            list->PushClipRect(p, {edge, p.y + size.y}, true);
            list->AddText(at, IM_COL32(16, 14, 10, 255), it.text.c_str());
            list->PopClipRect();
            list->PushClipRect({edge, p.y}, p + size, true);
            list->AddText(at, ImGui::GetColorU32(ImGuiCol_Text), it.text.c_str());
            list->PopClipRect();
        }
    } else if (k == "countdown") {
        const float r = it.height > 0.0f ? it.height / 2 : 8.0f;
        const ImU32 col = it.tone == Tone::normal ? diagram::colour("release") : tone_colour(it.tone);
        countdown_at(list, {p.x + r, p.y + size.y / 2}, r, it.fraction, col, window);
        if (!it.text.empty()) {
            const Face f = face(context, it.font);
            text_at(list, f, {p.x + 2 * r + 6.0f, p.y + (size.y - f.size) / 2}, col, it.text);
        }
    } else if (k == "lamp") {
        const float pad = it.flashing ? 3.0f : 0.0f;
        const ImVec2 c{p.x + 7.0f + pad, p.y + size.y / 2};
        const ImU32 lit = it.icon.empty() ? tone_colour(it.tone) : lamp_colour(it.icon);
        // A flashing lamp is lit 0.6 of each second; in a still picture it is lit with a ring around it.
        const bool on = !it.flashing || context.still || std::fmod(context.time, 1.0) < 0.6;
        list->AddCircleFilled(c, 6.0f, on ? lit : diagram::colour("lamp_off"), 16);
        list->AddCircle(c, 6.0f, IM_COL32(150, 156, 166, 255), 16, 1.0f);
        if (it.flashing && context.still) list->AddCircle(c, 9.0f, lit, 20, 1.4f);
    } else if (k == "icon") {
        const ImU32 col = it.dim ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : tone_colour(it.tone);
        any_icon(list, it.icon.empty() ? it.text : it.icon, {p.x + size.x / 2, p.y + size.y / 2}, size.x, col, window);
    } else if (k == "mark") {
        number_mark(list, p.x + size.x / 2, p.y + size.y / 2, it.number, size.x / 2, it.tone == Tone::normal ? 0 : tone_colour(it.tone));
    } else if (k == "segment") {
        float x = p.x;
        for (std::size_t i = 0; i < it.options.size(); ++i) {
            const auto& o = it.options[i];
            const float w = segment_width(o);
            ImGui::SetCursorScreenPos({x, p.y});
            ImGui::PushID(static_cast<int>(i));
            if (it.disabled) ImGui::BeginDisabled();
            if (ImGui::InvisibleButton("##segment", {w, size.y})) {
                it.selected = static_cast<int>(i);
                if (!it.action.empty()) context.actions.push_back(it.action + ":" + o);
            }
            const bool hovered = ImGui::IsItemHovered();
            if (it.disabled) ImGui::EndDisabled();
            ImGui::PopID();
            const bool sel = it.selected == static_cast<int>(i);
            const ImU32 base = it.tone == Tone::normal ? diagram::colour("ok") : tone_colour(it.tone);
            const ImU32 fill = sel ? diagram::mix(base, window, 0.25f) : ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
            list->AddRectFilled({x, p.y}, {x + w - 1.0f, p.y + size.y}, fill);
            const ImU32 text = sel ? IM_COL32(14, 18, 14, 255) : ImGui::GetColorU32(it.disabled ? ImGuiCol_TextDisabled : ImGuiCol_Text);
            const float tw = ImGui::CalcTextSize(o.c_str()).x;
            list->AddText({x + (w - tw) / 2, p.y + (size.y - ImGui::GetTextLineHeight()) / 2}, text, o.c_str());
            x += w;
        }
    }
}

} // namespace

void register_block(std::string kind, BlockDraw draw) {
    registry()[std::move(kind)] = std::move(draw);
}

void draw_train_schedule(const std::vector<std::array<std::string, 9>>& rows, const float room) {
    // The columns' widths, in the font's sizes: a title wraps inside its own.
    constexpr float ems[9] = {8.5f, 4.5f, 5.0f, 7.5f, 8.5f, 8.5f, 6.5f, 7.0f, 12.0f};
    const auto titles = schedule_titles();
    const float font = ImGui::GetFontSize();
    const ImGuiStyle& style = ImGui::GetStyle();
    float widths[9];
    float total = 1.0f;
    for (int c = 0; c < 9; ++c) {
        widths[c] = std::floor(ems[c] * font);
        total += widths[c] + style.CellPadding.x * 2.0f + 1.0f;
    }
    const float have = room > 0.0f ? room : ImGui::GetContentRegionAvail().x;
    const bool scroll = total > have;
    // Its height (a table that scrolls sideways needs it said): the tallest cell of each row.
    const auto tall = [&](const char* text, const int c) { return ImGui::CalcTextSize(text[0] ? text : " ", nullptr, false, widths[c]).y; };
    float height = 0.0f;
    {
        float h = 0.0f;
        for (int c = 0; c < 9; ++c) h = std::max(h, tall(titles[static_cast<std::size_t>(c)], c));
        height += h + style.CellPadding.y * 2.0f;
    }
    for (const auto& row : rows) {
        float h = 0.0f;
        for (int c = 0; c < 9; ++c) h = std::max(h, tall(row[static_cast<std::size_t>(c)].c_str(), c));
        height += h + style.CellPadding.y * 2.0f;
    }
    height += 3.0f + (scroll ? style.ScrollbarSize : 0.0f);
    ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoHostExtendX;
    if (scroll) flags |= ImGuiTableFlags_ScrollX;
    if (!ImGui::BeginTable("##train_schedule", 9, flags, {scroll ? have : 0.0f, scroll ? height : 0.0f})) return;
    for (int c = 0; c < 9; ++c)
        ImGui::TableSetupColumn((std::string("##") + std::to_string(c)).c_str(), ImGuiTableColumnFlags_WidthFixed, widths[c]);
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    for (int c = 0; c < 9; ++c) {
        ImGui::TableSetColumnIndex(c);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + widths[c]);
        ImGui::TextUnformatted(titles[static_cast<std::size_t>(c)]);
        ImGui::PopTextWrapPos();
    }
    for (const auto& row : rows) {
        ImGui::TableNextRow();
        for (int c = 0; c < 9; ++c) {
            ImGui::TableSetColumnIndex(c);
            if (row[static_cast<std::size_t>(c)].empty()) continue;
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + widths[c]);
            ImGui::TextUnformatted(row[static_cast<std::size_t>(c)].c_str());
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::EndTable();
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
    case Tone::nodata: return diagram::colour("nodata");
    case Tone::release: return diagram::colour("release");
    case Tone::preview: return diagram::colour("preview");
    case Tone::callout: return diagram::colour("callout");
    case Tone::route: return diagram::colour("route");
    case Tone::shunt: return diagram::colour("shunt_route");
    }
    return ImGui::GetColorU32(ImGuiCol_Text);
}

float chip_width(const Chip& c) {
    const float h = ImGui::GetFrameHeight() - 2.0f;
    return ImGui::CalcTextSize(c.text.c_str()).x + 14.0f + h * 0.55f;
}

float chip(const Chip& c, const float right_edge) {
    const ImU32 col = tone_colour(c.tone);
    const ImU32 base = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const float h = ImGui::GetFrameHeight() - 2.0f;
    const float lead = h * 0.55f;
    const float w = chip_width(c);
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
        any_icon(list, c.icon, {p.x + 7 + h * 0.25f, p.y + h / 2}, h * 0.62f, col, base);
    }
    list->AddText({p.x + 7 + lead, p.y + (h - ImGui::GetTextLineHeight()) / 2}, diagram::mix(col, IM_COL32_WHITE, 0.4f), c.text.c_str());
    if (right_edge <= 0.0f) ImGui::Dummy({w, h + 2.0f});
    return w;
}

void number_mark(ImDrawList* list, const float x, const float y, const int number, const float radius, const unsigned int colour) {
    const ImU32 col = colour ? colour : diagram::colour("callout");
    list->AddCircleFilled({x, y}, radius, col, 24);
    const std::string n = std::to_string(number);
    const ImVec2 size = ImGui::CalcTextSize(n.c_str());
    list->AddText({std::floor(x - size.x / 2), std::floor(y - size.y / 2)}, IM_COL32(20, 12, 30, 255), n.c_str());
}

void status_icon(ImDrawList* list, const std::string_view name, const ImVec2 c, const float s, const unsigned int col, const unsigned int bg) {
    const float w = std::max(1.4f, s * 0.13f);
    if (name == "warn") {
        list->AddTriangleFilled({c.x, c.y - s * 0.46f}, {c.x + s * 0.5f, c.y + s * 0.4f}, {c.x - s * 0.5f, c.y + s * 0.4f}, col);
        list->AddLine({c.x, c.y - s * 0.16f}, {c.x, c.y + s * 0.12f}, bg, w);
        list->AddCircleFilled({c.x, c.y + s * 0.25f}, s * 0.065f, bg, 8);
    } else if (name == "info" || name == "question") {
        list->AddCircleFilled(c, s * 0.47f, col, 20);
        if (name == "info") {
            list->AddLine({c.x, c.y - s * 0.05f}, {c.x, c.y + s * 0.26f}, bg, w);
            list->AddCircleFilled({c.x, c.y - s * 0.22f}, s * 0.07f, bg, 8);
        } else {
            const ImVec2 size = ImGui::CalcTextSize("?");
            list->AddText({c.x - size.x / 2, c.y - size.y / 2}, bg, "?");
        }
    } else if (name == "ok" || name == "check") {
        if (name == "ok") list->AddCircleFilled(c, s * 0.47f, col, 20);
        const ImU32 line = name == "ok" ? bg : col;
        const float k = name == "ok" ? 0.8f : 1.0f;
        list->PathLineTo({c.x - s * 0.24f * k, c.y});
        list->PathLineTo({c.x - s * 0.06f * k, c.y + s * 0.2f * k});
        list->PathLineTo({c.x + s * 0.26f * k, c.y - s * 0.2f * k});
        list->PathStroke(line, 0, w);
    } else if (name == "fail") {
        list->AddCircleFilled(c, s * 0.47f, col, 20);
        const float k = 0.2f;
        list->AddLine({c.x - s * k, c.y - s * k}, {c.x + s * k, c.y + s * k}, bg, w);
        list->AddLine({c.x - s * k, c.y + s * k}, {c.x + s * k, c.y - s * k}, bg, w);
    } else if (name == "clock") {
        const float t = std::max(1.4f, s * 0.1f);
        list->AddCircle(c, s * 0.45f, col, 20, t);
        list->PathLineTo({c.x, c.y - s * 0.28f});
        list->PathLineTo(c);
        list->PathLineTo({c.x + s * 0.2f, c.y + s * 0.1f});
        list->PathStroke(col, 0, t);
    } else if (name == "user") {
        list->AddCircleFilled({c.x, c.y - s * 0.16f}, s * 0.18f, col, 12);
        list->PathArcTo({c.x, c.y + s * 0.42f}, s * 0.36f, std::numbers::pi_v<float>, 2.0f * std::numbers::pi_v<float>, 12);
        list->PathFillConvex(col);
    } else if (name == "net") {
        const float heights[] = {0.25f, 0.5f, 0.8f};
        for (int i = 0; i < 3; ++i) {
            const float bx = c.x - s * 0.36f + static_cast<float>(i) * s * 0.28f;
            list->AddRectFilled({bx, c.y + s * 0.4f - s * heights[i]}, {bx + s * 0.18f, c.y + s * 0.4f}, col);
        }
    }
}

void draw_items(std::vector<Item>& items, Context& context) {
    if (items.empty()) return;
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float avail = std::max(20.0f, ImGui::GetContentRegionAvail().x);
    const float gap = style.ItemSpacing.x;
    const auto space = [&](const Item& it) { return it.kind == "gap" ? 0.0f : gap; };
    std::size_t split = items.size();
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].kind == "right") {
            split = i;
            break;
        }
    std::vector<ImVec2> sizes(items.size());
    float right_w = 0.0f;
    for (std::size_t i = split + 1; i < items.size(); ++i) {
        sizes[i] = item_size(items[i], context, 0.0f);
        right_w += sizes[i].x + space(items[i]);
    }
    if (right_w > 0.0f) right_w -= gap;
    // The texts that wrap share what the others leave.
    float fixed = 0.0f;
    int wraps = 0;
    for (std::size_t i = 0; i < split; ++i) {
        if (items[i].wrap && items[i].kind == "text") {
            ++wraps;
            continue;
        }
        sizes[i] = item_size(items[i], context, 0.0f);
        fixed += sizes[i].x + space(items[i]);
    }
    if (wraps > 0) {
        const float room = avail - fixed - (right_w > 0.0f ? right_w + gap : 0.0f);
        for (std::size_t i = 0; i < split; ++i)
            if (items[i].wrap && items[i].kind == "text") {
                const ImVec2 natural = text_size(face(context, items[i].font), items[i].text);
                const float w = std::max(60.0f, room / static_cast<float>(wraps));
                sizes[i] = natural.x <= w ? natural : item_size(items[i], context, w);
            }
    }
    // The left part in lines, wrapped at the edge.
    struct Line {
        std::size_t first = 0;
        std::size_t last = 0;
        float height = 0.0f;
        float width = 0.0f;
    };
    std::vector<Line> lines;
    {
        Line line;
        float x = 0.0f;
        for (std::size_t i = 0; i < split; ++i) {
            const float w = sizes[i].x;
            if (i > line.first && x + w > avail + 0.5f && items[i].kind != "gap") {
                line.last = i;
                lines.push_back(line);
                line = {i, i, 0.0f, 0.0f};
                x = 0.0f;
            }
            x += w;
            line.width = x;
            x += space(items[i]);
            line.height = std::max(line.height, sizes[i].y);
        }
        line.last = split;
        lines.push_back(line);
    }
    float right_h = 0.0f;
    for (std::size_t i = split + 1; i < items.size(); ++i) right_h = std::max(right_h, sizes[i].y);
    // The right part beside the last line when it fits, else on a line of its own.
    const bool right_beside = right_w <= 0.0f || lines.back().width + gap + right_w <= avail + 0.5f;
    if (right_w > 0.0f && right_beside) lines.back().height = std::max(lines.back().height, right_h);
    float y = start.y;
    for (std::size_t n = 0; n < lines.size(); ++n) {
        const auto& line = lines[n];
        float x = start.x;
        for (std::size_t i = line.first; i < line.last; ++i) {
            ImGui::PushID(static_cast<int>(i));
            item_draw(items[i], context, {x, std::floor(y + (line.height - sizes[i].y) / 2)}, sizes[i]);
            ImGui::PopID();
            x += sizes[i].x + space(items[i]);
        }
        if (n + 1 < lines.size()) y += line.height + style.ItemSpacing.y;
    }
    float bottom = y + lines.back().height;
    if (right_w > 0.0f) {
        float ry = y;
        float rh = lines.back().height;
        if (!right_beside) {
            ry = y + lines.back().height + style.ItemSpacing.y;
            rh = right_h;
            bottom = ry + rh;
        }
        float x = start.x + avail - right_w;
        for (std::size_t i = split + 1; i < items.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            item_draw(items[i], context, {x, std::floor(ry + (rh - sizes[i].y) / 2)}, sizes[i]);
            ImGui::PopID();
            x += sizes[i].x + space(items[i]);
        }
    }
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy({avail, std::max(1.0f, bottom - start.y)});
}

std::optional<int> draw_menu(const Menu& menu, Context& context) {
    const Face small = face(context, "small");
    auto* list = ImGui::GetWindowDrawList();
    float width = menu.width;
    if (width <= 0.0f) {
        if (!menu.title.empty()) width = ImGui::CalcTextSize(menu.title.c_str()).x + 16.0f;
        for (const auto& it : menu.items) {
            if (it.separator) continue;
            const std::string& right = !it.reason.empty() ? it.reason : it.key;
            const float rw = right.empty() ? 0.0f : text_size(small, right).x + 24.0f;
            width = std::max(width, 30.0f + ImGui::CalcTextSize(it.text.c_str()).x + rw + (it.submenu ? 18.0f : 0.0f) + 12.0f);
        }
    }
    std::optional<int> clicked;
    if (!menu.title.empty()) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        list->AddText({p.x + 6.0f, p.y + 2.0f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), menu.title.c_str());
        ImGui::Dummy({width, ImGui::GetTextLineHeight() + 6.0f});
        const ImVec2 q = ImGui::GetCursorScreenPos();
        list->AddLine({q.x, q.y - 2.0f}, {q.x + width, q.y - 2.0f}, ImGui::GetColorU32(ImGuiCol_Border));
    }
    const float row = ImGui::GetTextLineHeight() + 7.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.0f, 0.0f});
    for (std::size_t i = 0; i < menu.items.size(); ++i) {
        const auto& it = menu.items[i];
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (it.separator) {
            list->AddLine({p.x, p.y + 3.0f}, {p.x + width, p.y + 3.0f}, ImGui::GetColorU32(ImGuiCol_Border));
            ImGui::Dummy({width, 7.0f});
            continue;
        }
        ImGui::PushID(static_cast<int>(i));
        if (it.disabled) ImGui::BeginDisabled();
        const bool pressed = ImGui::InvisibleButton("##item", {width, row});
        const bool hovered = (ImGui::IsItemHovered() || it.hovered) && !it.disabled;
        if (it.disabled) ImGui::EndDisabled();
        ImGui::PopID();
        if (pressed && !it.disabled) {
            clicked = static_cast<int>(i);
            if (!it.action.empty()) context.actions.push_back(it.action);
        }
        const ImU32 popup = ImGui::GetColorU32(ImGuiCol_PopupBg);
        if (hovered) {
            const ImU32 fill = it.responsible ? diagram::mix(diagram::colour("error"), popup, 0.35f) : ImGui::GetColorU32(ImGuiCol_HeaderHovered);
            list->AddRectFilled(p, {p.x + width, p.y + row}, fill);
        }
        ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
        if (it.disabled) text = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        else if (it.responsible && !hovered) text = diagram::mix(diagram::colour("error"), IM_COL32_WHITE, 0.35f);
        const float ty = p.y + (row - ImGui::GetTextLineHeight()) / 2;
        if (it.responsible || !it.icon.empty())
            any_icon(list, it.icon.empty() ? "warn" : it.icon, {p.x + 13.0f, p.y + row / 2}, 14.0f,
                     it.disabled ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : hovered ? text : diagram::colour("error"), popup);
        list->AddText({p.x + 30.0f, ty}, text, it.text.c_str());
        float right = p.x + width - 8.0f;
        if (it.submenu) {
            list->AddTriangleFilled({right - 6.0f, p.y + row / 2 - 4.0f}, {right, p.y + row / 2}, {right - 6.0f, p.y + row / 2 + 4.0f}, text);
            right -= 16.0f;
        }
        const std::string& tail = !it.reason.empty() ? it.reason : it.key;
        if (!tail.empty()) {
            const float tw = text_size(small, tail).x;
            text_at(list, small, {right - tw, p.y + (row - small.size) / 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled), tail);
        }
    }
    ImGui::PopStyleVar();
    return clicked;
}

// ---------------------------------------------------------------- blocks

namespace {

float height_of(const Block& b, const float fallback) {
    if (b.height > 0.0f) return b.height;
    if (b.height < 0.0f) return std::max(40.0f, ImGui::GetContentRegionAvail().y + b.height);
    return fallback;
}

void title_block(Block& b, Context& context) {
    const Face f = face(context, b.font.empty() ? "title" : b.font);
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float chip_w = b.chip ? chip_width(*b.chip) + 10.0f : 0.0f;
    const float room = std::max(60.0f, ImGui::GetContentRegionAvail().x - chip_w);
    const ImVec2 size = text_size(f, b.text, room);
    text_at(ImGui::GetWindowDrawList(), f, at, text_colour(b.tone, b.dim), b.text, room);
    if (b.chip) {
        ImGui::SetCursorScreenPos({at.x, at.y + std::max(0.0f, (f.size - ImGui::GetFrameHeight()) / 2)});
        chip(*b.chip, right);
    }
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy({size.x, std::max(size.y, b.chip ? ImGui::GetFrameHeight() : 0.0f) + 2.0f});
}

void props_block(Block& b, Context&) {
    if (b.properties.empty() || !ImGui::BeginTable("##properties", 2, ImGuiTableFlags_None)) return;
    ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, b.label_width);
    ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
    for (const auto& p : b.properties) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ui::wrapped_hint(p.label.c_str());
        ImGui::TableNextColumn();
        ImGui::PushStyleColor(ImGuiCol_Text, b.dim ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : tone_colour(p.tone));
        ui::wrapped_text(p.value.c_str());
        ImGui::PopStyleColor();
        ImGui::Dummy({1.0f, 2.0f});
    }
    ImGui::EndTable();
}

void buttons_block(Block& b, Context& context) {
    const int per = std::max(1, b.per_row);
    const float gap = 8.0f;
    const float avail = ImGui::GetContentRegionAvail().x;
    const float w = std::floor((avail - gap * static_cast<float>(per - 1)) / static_cast<float>(per));
    bool any_sub = false;
    for (const auto& it : b.items) any_sub = any_sub || !it.sub.empty();
    const float h = b.height > 0.0f ? b.height : any_sub ? 38.0f : 24.0f;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float row_gap = 6.0f;
    // A row is as high as its highest button: one whose label wraps (Item::wrap) takes the lines it needs.
    const ImGuiStyle& style = ImGui::GetStyle();
    const int rows = (static_cast<int>(b.items.size()) + per - 1) / per;
    std::vector<float> heights(static_cast<std::size_t>(rows), h);
    for (std::size_t i = 0; i < b.items.size(); ++i) {
        const auto& it = b.items[i];
        if (!it.wrap || !it.sub.empty()) continue;
        const float width = it.width < 0.0f ? avail : w;
        const float inner = std::max(40.0f, width - 2 * style.FramePadding.x);
        const float lines = ImGui::CalcTextSize(it.text.c_str(), nullptr, false, inner).y;
        auto& row_h = heights[i / static_cast<std::size_t>(per)];
        row_h = std::max(row_h, std::ceil(lines + 2 * style.FramePadding.y + 2.0f));
    }
    float y = start.y;
    for (std::size_t i = 0; i < b.items.size(); ++i) {
        auto& it = b.items[i];
        const int col = static_cast<int>(i) % per;
        const auto row = i / static_cast<std::size_t>(per);
        if (col == 0 && row > 0) y += heights[row - 1] + row_gap;
        // A button with a width below zero takes the whole row.
        const float width = it.width < 0.0f ? avail : w;
        ImGui::PushID(static_cast<int>(i));
        button_at(it, context, {start.x + static_cast<float>(col) * (w + gap), y}, {width, heights[row]});
        ImGui::PopID();
    }
    float total = rows > 0 ? -row_gap : 0.0f;
    for (const float row_h : heights) total += row_h + row_gap;
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy({1.0f, total});
}

void table_block(Block& b, Context& context) {
    const int n = static_cast<int>(b.columns.size());
    if (n == 0) return;
    ImGuiTableFlags flags = ImGuiTableFlags_RowBg;
    if (b.borders) flags |= ImGuiTableFlags_Borders;
    const float h = height_of(b, 0.0f);
    if (h > 0.0f) flags |= ImGuiTableFlags_ScrollY;
    if (!ImGui::BeginTable("##table", n, flags, {0.0f, h})) return;
    if (h > 0.0f) ImGui::TableSetupScrollFreeze(0, b.header ? 1 : 0);
    for (int c = 0; c < n; ++c) {
        const auto& col = b.columns[static_cast<std::size_t>(c)];
        const std::string name = col.title + "##" + std::to_string(c);
        if (col.width > 0.0f) ImGui::TableSetupColumn(name.c_str(), ImGuiTableColumnFlags_WidthFixed, col.width);
        else ImGui::TableSetupColumn(name.c_str(), ImGuiTableColumnFlags_WidthStretch, col.weight);
    }
    if (b.header) ImGui::TableHeadersRow();
    ImGuiTable* table = ImGui::GetCurrentTable();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    std::vector<float> tops(b.rows.size() + 1, 0.0f);
    for (std::size_t r = 0; r < b.rows.size(); ++r) {
        auto& row = b.rows[r];
        ImGui::TableNextRow(ImGuiTableRowFlags_None, row.height);
        tops[r] = table->RowPosY1;
        if (row.selected) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, diagram::mix(ImGui::GetColorU32(ImGuiCol_ButtonActive), window, 0.55f));
        } else if (!row.fill.empty()) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, diagram::mix(tone_colour(tone_from(row.fill)), window, 0.82f));
        }
        ImGui::PushID(static_cast<int>(r));
        for (int c = 0; c < n && c < static_cast<int>(row.cells.size()); ++c) {
            ImGui::TableSetColumnIndex(c);
            auto& cell = row.cells[static_cast<std::size_t>(c)];
            if (cell.empty()) continue;
            // One cell tinted (its first item's `fill`: a tone's name or a colour of the diagram).
            if (const auto& fill = cell.front().fill; !fill.empty()) {
                const Tone tone = tone_from(fill);
                const ImU32 base = tone != Tone::normal || fill == "normal" ? tone_colour(tone) : lamp_colour(fill);
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, diagram::mix(base, window, 0.72f));
            }
            ImGui::PushID(c);
            if (cell.size() == 1 && cell.front().kind == "text") {
                const Item& it = cell.front();
                const Face f = face(context, it.font);
                const Tone tone = it.tone != Tone::normal ? it.tone : row.tone;
                const ImU32 col = text_colour(tone, it.dim || row.dim);
                const float room = std::max(20.0f, ImGui::GetContentRegionAvail().x);
                const ImVec2 size = text_size(f, it.text, room);
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const char align = b.columns[static_cast<std::size_t>(c)].align;
                float x = p.x;
                if (align == 'r') x = p.x + room - size.x;
                else if (align == 'm') x = p.x + (room - size.x) / 2;
                const float dy = row.height > size.y ? std::floor((row.height - size.y) / 2 - ImGui::GetStyle().CellPadding.y) : 0.0f;
                text_at(ImGui::GetWindowDrawList(), f, {x, p.y + std::max(0.0f, dy)}, col, it.text, room);
                ImGui::Dummy({size.x, size.y});
            } else {
                draw_items(cell, context);
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    if (table->IsInsideRow) ImGui::TableEndRow(table);
    tops[b.rows.size()] = table->RowPosY2;
    const ImRect outer = table->OuterRect;
    const ImRect clip = table->InnerClipRect;
    const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && clip.Contains(ImGui::GetIO().MousePos);
    auto* list = ImGui::GetWindowDrawList();
    for (std::size_t r = 0; r < b.rows.size(); ++r) {
        auto& row = b.rows[r];
        const float y0 = tops[r];
        const float y1 = tops[r + 1];
        if (row.outline) {
            const ImU32 col = row.fill.empty() ? diagram::colour("selected") : tone_colour(tone_from(row.fill));
            list->PushClipRect(clip.Min, clip.Max, true);
            list->AddRect({outer.Min.x + 1.0f, y0}, {outer.Max.x - 1.0f, y1}, col, 0.0f, 0, 1.5f);
            list->PopClipRect();
        }
        if (!row.action.empty() && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const float my = ImGui::GetIO().MousePos.y;
            if (my >= y0 && my < y1) {
                for (auto& other : b.rows) other.selected = false;
                row.selected = true;
                context.actions.push_back(row.action);
            }
        }
    }
    ImGui::EndTable();
}

void tree_nodes(std::vector<Node>& nodes, Context& context, int depth);

void tree_node(Node& n, Context& context, const int depth) {
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float x = p.x + static_cast<float>(depth) * 20.0f;
    const Face f = face(context, n.bold ? "bold" : "");
    const float lead = 18.0f + (n.icon.empty() ? 0.0f : 20.0f);
    const float wrap = std::max(60.0f, avail - (x - p.x) - lead - 4.0f);
    const ImVec2 size = text_size(f, n.text, wrap);
    const float row = std::max(size.y, ImGui::GetTextLineHeight()) + 6.0f;
    if (n.selected)
        list->AddRectFilled(p, {p.x + avail, p.y + row}, diagram::mix(ImGui::GetColorU32(ImGuiCol_ButtonActive), ImGui::GetColorU32(ImGuiCol_WindowBg), 0.62f));
    const float cy = p.y + ImGui::GetTextLineHeight() / 2 + 3.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.0f, 0.0f});
    if (!n.children.empty()) {
        if (ImGui::InvisibleButton("##node", {avail, row})) {
            if (n.action.empty()) n.open = !n.open;
            else context.actions.push_back(n.action);
        }
        const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
        if (n.open) list->AddTriangleFilled({x + 2, cy - 3}, {x + 12, cy - 3}, {x + 7, cy + 4}, col);
        else list->AddTriangleFilled({x + 4, cy - 5}, {x + 11, cy}, {x + 4, cy + 5}, col);
    } else {
        if (n.action.empty()) ImGui::Dummy({avail, row});
        else {
            if (ImGui::InvisibleButton("##node", {avail, row})) context.actions.push_back(n.action);
            if (ImGui::IsItemHovered()) list->AddRectFilled(p, {p.x + avail, p.y + row}, ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.35f));
        }
        list->AddCircleFilled({x + 7, cy}, 2.2f, ImGui::GetColorU32(ImGuiCol_TextDisabled), 8);
    }
    ImGui::PopStyleVar();
    float tx = x + 18.0f;
    if (!n.icon.empty()) {
        const Tone tone = n.icon == "ok" ? Tone::ok : n.icon == "fail" ? Tone::error : n.icon == "warn" ? Tone::warn : Tone::info;
        any_icon(list, n.icon, {tx + 8.0f, cy}, 15.0f, tone_colour(tone), ImGui::GetColorU32(ImGuiCol_WindowBg));
        tx += 20.0f;
    }
    text_at(list, f, {tx, p.y + 3.0f}, tone_colour(n.tone), n.text, wrap);
    if (n.open) tree_nodes(n.children, context, depth + 1);
}

// By its place: a live window makes its nodes anew each frame, the one pressed is the one let go.
void tree_nodes(std::vector<Node>& nodes, Context& context, const int depth) {
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        tree_node(nodes[i], context, depth);
        ImGui::PopID();
    }
}

void card_block(Block& b, Context& context) {
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const bool toned = b.tone != Tone::normal;
    const ImU32 col = toned ? tone_colour(b.tone) : ImGui::GetColorU32(ImGuiCol_Border);
    ImU32 fill = diagram::mix(ImGui::GetColorU32(ImGuiCol_FrameBg), window, 0.75f);
    if (b.selected) fill = diagram::mix(ImGui::GetColorU32(ImGuiCol_ButtonActive), window, 0.72f);
    else if (toned) fill = diagram::mix(col, window, 0.9f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, fill);
    ImGui::PushStyleColor(ImGuiCol_Border, b.selected ? diagram::colour("selected") : toned ? diagram::mix(col, window, 0.5f) : col);
    ImGuiChildFlags flags = ImGuiChildFlags_Borders;
    const float h = height_of(b, 0.0f);
    if (h <= 0.0f) flags |= ImGuiChildFlags_AutoResizeY;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool shown = ImGui::BeginChild("##card", {b.width, h}, flags, h > 0.0f ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoScrollbar);
    if (shown) draw_blocks(b.children, context);
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    const ImVec2 q = ImGui::GetItemRectMax();
    auto* list = ImGui::GetWindowDrawList();
    if (toned) list->AddRectFilled(p, {p.x + 3.0f, q.y}, col);
    if (b.selected) list->AddRect(p, q, diagram::colour("selected"), 0.0f, 0, 2.0f);
}

void columns_block(Block& b, Context& context) {
    const int n = static_cast<int>(b.children.size());
    if (n == 0) return;
    ImGuiTableFlags flags = ImGuiTableFlags_None;
    if (b.borders) flags |= ImGuiTableFlags_BordersInnerV;
    if (!ImGui::BeginTable("##columns", n, flags)) return;
    for (int c = 0; c < n; ++c) {
        const float w = c < static_cast<int>(b.widths.size()) ? b.widths[static_cast<std::size_t>(c)] : 0.0f;
        const std::string name = "##c" + std::to_string(c);
        if (w >= 1.5f) ImGui::TableSetupColumn(name.c_str(), ImGuiTableColumnFlags_WidthFixed, w);
        else ImGui::TableSetupColumn(name.c_str(), ImGuiTableColumnFlags_WidthStretch, w > 0.0f ? w : 1.0f);
    }
    ImGui::TableNextRow();
    for (int c = 0; c < n; ++c) {
        ImGui::TableSetColumnIndex(c);
        ImGui::PushID(c);
        draw_blocks(b.children[static_cast<std::size_t>(c)].children, context);
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void banner_block(Block& b, Context& context) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const Tone tone = b.tone == Tone::normal ? Tone::info : b.tone;
    const ImU32 col = tone_colour(tone);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float avail = ImGui::GetContentRegionAvail().x;
    // The controls at its right.
    std::vector<ImVec2> sizes(b.items.size());
    float right_w = 0.0f;
    for (std::size_t i = 0; i < b.items.size(); ++i) {
        sizes[i] = item_size(b.items[i], context, 0.0f);
        right_w += sizes[i].x + style.ItemSpacing.x;
    }
    const Face bold = face(context, "bold");
    const Face plain = face(context, "");
    const float lead_w = b.lead.empty() ? 0.0f : text_size(bold, b.lead).x + 10.0f;
    const float tx = p.x + 26.0f + lead_w;
    const float wrap = std::max(80.0f, avail - 26.0f - lead_w - right_w - 10.0f);
    const ImVec2 size = text_size(plain, b.text, wrap);
    const float sub_h = b.sub.empty() ? 0.0f : text_size(plain, b.sub, wrap + lead_w).y + 2.0f;
    const float h = std::max(ImGui::GetFrameHeight() + 4.0f, std::max(size.y, sub_h > 0.0f ? ImGui::GetTextLineHeight() : 0.0f) + sub_h + 10.0f);
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 fill = diagram::mix(col, window, 0.84f);
    list->AddRectFilled(p, {p.x + avail, p.y + h}, fill, 2.0f);
    list->AddRect(p, {p.x + avail, p.y + h}, diagram::mix(col, window, 0.45f), 2.0f);
    const std::string icon = !b.icon.empty() ? b.icon : tone == Tone::error || tone == Tone::warn ? "warn" : tone == Tone::ok ? "ok" : "info";
    const float first = p.y + (sub_h > 0.0f ? 5.0f : (h - size.y) / 2);
    any_icon(list, icon, {p.x + 13.0f, first + ImGui::GetTextLineHeight() / 2}, 15.0f, col, fill);
    const ImU32 text = b.dim ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : ImGui::GetColorU32(ImGuiCol_Text);
    if (!b.lead.empty()) text_at(list, bold, {p.x + 26.0f, first}, ImGui::GetColorU32(ImGuiCol_Text), b.lead);
    text_at(list, plain, {tx, first}, text, b.text, wrap);
    if (!b.sub.empty()) text_at(list, plain, {p.x + 26.0f, first + std::max(size.y, ImGui::GetTextLineHeight()) + 2.0f}, text, b.sub, wrap + lead_w);
    float x = p.x + avail - right_w;
    for (std::size_t i = 0; i < b.items.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        item_draw(b.items[i], context, {x, std::floor(p.y + (h - sizes[i].y) / 2)}, sizes[i]);
        ImGui::PopID();
        x += sizes[i].x + style.ItemSpacing.x;
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({avail, h});
}

void lights_block(Block& b, Context& context) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float r = b.width > 0.0f ? b.width : 9.0f;
    ImFont* font = context.fonts ? context.fonts->ui : nullptr;
    const bool phase = context.still || std::fmod(context.time, 1.0) < 0.6;
    const auto box = diagram::draw_signal_head(ImGui::GetWindowDrawList(), {at.x + 6.0f, at.y + 2.0f}, b.lenses, b.lit, r, b.lens_texts, font,
                                               ImGui::GetColorU32(ImGuiCol_Text), ImGui::GetColorU32(ImGuiCol_TextDisabled), b.flashing, phase,
                                               context.still);
    ImGui::Dummy({box.GetWidth() + 6.0f, box.GetHeight() + 8.0f});
}

// Numbered reasons: each row's first cell the reason, its second what to do about it.
void reasons_block(Block& b, Context& context) {
    auto* list = ImGui::GetWindowDrawList();
    const Face f = face(context, "");
    int n = 0;
    for (auto& row : b.rows) {
        ++n;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float wrap = std::max(60.0f, ImGui::GetContentRegionAvail().x - 28.0f);
        const std::string text = row.cells.empty() || row.cells[0].empty() ? std::string() : row.cells[0][0].text;
        const std::string sub = row.cells.size() > 1 && !row.cells[1].empty() ? row.cells[1][0].text : std::string();
        const ImVec2 a = text_size(f, text, wrap);
        const ImVec2 s = sub.empty() ? ImVec2{0.0f, 0.0f} : text_size(f, sub, wrap);
        Tone tone = row.tone;
        if (tone == Tone::normal) tone = b.tone == Tone::normal ? Tone::error : b.tone;
        number_mark(list, p.x + 10.0f, p.y + 10.0f, n, 10.0f, tone_colour(tone));
        text_at(list, f, {p.x + 28.0f, p.y + 1.0f}, ImGui::GetColorU32(ImGuiCol_Text), text, wrap);
        if (!sub.empty()) text_at(list, f, {p.x + 28.0f, p.y + 1.0f + a.y}, ImGui::GetColorU32(ImGuiCol_TextDisabled), sub, wrap);
        ImGui::Dummy({28.0f + wrap, std::max(22.0f, a.y + s.y + 4.0f)});
    }
}

// A program window of its own inside a picture of several (sheet 47): its
// title as the OS draws it, its menu's names, its status line.
void os_title_block(Block& b, Context& context) {
    auto* list = ImGui::GetWindowDrawList();
    const float scale = b.fraction > 0.0f ? b.fraction : 1.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = std::floor(30.0f * scale);
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    list->AddRectFilled(p, {p.x + w, p.y + h}, IM_COL32(24, 25, 29, 255));
    const float cy = p.y + h / 2;
    const float icon = 8.0f * scale;
    list->AddRectFilled({p.x + 10.0f * scale, cy - icon}, {p.x + 10.0f * scale + 2 * icon, cy + icon}, diagram::colour("info"), 3.0f * scale);
    list->AddCircle({p.x + 10.0f * scale + icon, cy}, icon * 0.45f, IM_COL32(245, 246, 248, 255), 16, 1.6f * scale);
    const Face f = face(context, scale > 1.2f ? "heading" : "sans");
    const ImVec2 size = text_size(f, b.text);
    list->PushClipRect(p, {p.x + w - 150.0f * scale, p.y + h}, true);
    text_at(list, f, {p.x + 10.0f * scale + 2 * icon + 10.0f * scale, cy - size.y / 2}, text, b.text);
    list->PopClipRect();
    // Minimise, maximise, close.
    const float step = 46.0f * scale;
    const float g = 5.0f * scale;
    float x = p.x + w - step * 2.5f;
    list->AddLine({x - g, cy}, {x + g, cy}, text, 1.2f);
    x += step;
    list->AddRect({x - g, cy - g}, {x + g, cy + g}, text, 0.0f, 0, 1.2f);
    x += step;
    list->AddLine({x - g, cy - g}, {x + g, cy + g}, text, 1.2f);
    list->AddLine({x - g, cy + g}, {x + g, cy - g}, text, 1.2f);
    ImGui::Dummy({w, h});
}

void menu_names_block(Block& b, Context& context) {
    auto* list = ImGui::GetWindowDrawList();
    const Face f = face(context, "");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = ImGui::GetFrameHeight();
    list->AddRectFilled(p, {p.x + w, p.y + h}, ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    float x = p.x + 8.0f;
    for (const auto& it : b.items) {
        text_at(list, f, {x, p.y + (h - f.size) / 2}, ImGui::GetColorU32(ImGuiCol_Text), it.text);
        x += text_size(f, it.text).x + 16.0f;
    }
    if (!b.sub.empty()) {
        const ImU32 col = b.tone == Tone::normal ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : tone_colour(b.tone);
        text_at(list, f, {p.x + w - 8.0f - text_size(f, b.sub).x, p.y + (h - f.size) / 2}, col, b.sub);
    }
    ImGui::Dummy({w, h});
}

void status_line_block(Block& b, Context& context) {
    auto* list = ImGui::GetWindowDrawList();
    const Face f = face(context, "");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = ImGui::GetFrameHeight();
    list->AddRectFilled(p, {p.x + w, p.y + h}, ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    const float y = p.y + (h - f.size) / 2;
    const float gap = 22.0f;
    const auto width = [&](const Item& it) { return (it.tone == Tone::normal ? 0.0f : 12.0f) + text_size(f, it.text).x; };
    const auto draw = [&](float x, const Item& it) {
        if (it.tone != Tone::normal) {
            list->AddCircleFilled({x + 4.0f, p.y + h / 2}, 4.0f, tone_colour(it.tone), 12);
            x += 12.0f;
        }
        text_at(list, f, {x, y}, ImGui::GetColorU32(ImGuiCol_Text), it.text);
    };
    // What stands before "->" from the left edge, the rest from the right one.
    std::size_t split = b.items.size();
    for (std::size_t i = 0; i < b.items.size(); ++i)
        if (b.items[i].kind == "right") {
            split = i;
            break;
        }
    float x = p.x + 8.0f;
    for (std::size_t i = 0; i < split; ++i) {
        draw(x, b.items[i]);
        x += width(b.items[i]) + gap;
    }
    float right = p.x + w - 8.0f;
    for (std::size_t i = b.items.size(); i > split + 1; --i) {
        right -= width(b.items[i - 1]);
        draw(right, b.items[i - 1]);
        right -= gap;
    }
    ImGui::Dummy({w, h});
}

// A tab bar inside a window (a document's pages, a panel's views): the shown tab's own blocks under it.
void tabs_block(Block& b, Context& context) {
    if (!ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_None)) return;
    // The scene's tab is chosen on the first frames; later the one clicked.
    const bool choose = b.frames < 3;
    ++b.frames;
    for (std::size_t i = 0; i < b.children.size(); ++i) {
        auto& page = b.children[i];
        if (page.disabled) continue; // closed by its cross
        const std::string name = page.text + "##" + std::to_string(i);
        const ImGuiTabItemFlags flags = choose && static_cast<int>(i) == b.active ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        bool open = true;
        if (ImGui::BeginTabItem(name.c_str(), page.selected ? &open : nullptr, flags)) {
            ImGui::PushID(static_cast<int>(i));
            draw_blocks(page.children, context);
            ImGui::PopID();
            ImGui::EndTabItem();
        }
        if (!open) page.disabled = true;
    }
    ImGui::EndTabBar();
}

// A running delay: a pie of what is left, what it is in bold and a dim line under it.
void timer_block(Block& b, Context& context) {
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float r = b.width > 0.0f ? b.width : 21.0f;
    const Tone tone = b.tone == Tone::normal ? Tone::release : b.tone;
    const ImU32 col = tone_colour(tone);
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImVec2 c{p.x + r + 2.0f, p.y + r + 2.0f};
    if (b.icon == "lamp") { // a lamp held lit (an invitation): a disc, in the lamp's colour when the scene names it
        list->AddCircleFilled(c, r * 0.7f, b.lenses.empty() ? col : lamp_colour(b.lenses), 24);
        list->AddCircle(c, r * 0.7f, IM_COL32(150, 156, 166, 255), 24, 1.0f);
    } else {
        countdown_at(list, c, r, b.fraction, col, window);
        list->AddCircleFilled(c, r * 0.45f, window, 20);
    }
    const Face bold = face(context, b.font.empty() ? "bold" : b.font);
    const float wrap = std::max(60.0f, ImGui::GetContentRegionAvail().x - 2 * r - 16.0f);
    const ImVec2 a = text_size(bold, b.text, wrap);
    text_at(list, bold, {p.x + 2 * r + 14.0f, p.y + 2.0f}, b.icon == "lamp" ? ImGui::GetColorU32(ImGuiCol_Text) : col, b.text, wrap);
    float bottom = a.y + 4.0f;
    if (!b.sub.empty()) {
        const Face plain = face(context, "");
        text_at(list, plain, {p.x + 2 * r + 14.0f, p.y + 4.0f + a.y}, ImGui::GetColorU32(ImGuiCol_TextDisabled), b.sub, wrap);
        bottom += text_size(plain, b.sub, wrap).y;
    }
    ImGui::Dummy({2 * r + 14.0f + wrap, std::max(2 * r + 6.0f, bottom + 2.0f)});
}

} // namespace

void draw_blocks(std::vector<Block>& blocks, Context& context) {
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        Block& b = blocks[i];
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float avail = ImGui::GetContentRegionAvail().x;
        if (b.disabled) ImGui::BeginDisabled();
        const std::string& k = b.kind;
        if (k == "title") {
            title_block(b, context);
        } else if (k == "props") {
            props_block(b, context);
        } else if (k == "heading") {
            ImGui::SeparatorText(b.text.c_str());
        } else if (k == "text") {
            text_block(face(context, b.font), text_colour(b.tone, b.dim), b.text, b.width);
        } else if (k == "row") {
            draw_items(b.items, context);
        } else if (k == "buttons") {
            buttons_block(b, context);
        } else if (k == "table") {
            table_block(b, context);
        } else if (k == "schedule") {
            std::vector<std::array<std::string, 9>> rows;
            for (const auto& row : b.rows) {
                auto& cells = rows.emplace_back();
                for (std::size_t c = 0; c < 9 && c < row.cells.size(); ++c)
                    if (!row.cells[c].empty()) cells[c] = row.cells[c].front().text;
            }
            draw_train_schedule(rows);
        } else if (k == "tree") {
            tree_nodes(b.nodes, context, 0);
        } else if (k == "card") {
            card_block(b, context);
        } else if (k == "child") {
            ImGuiChildFlags flags = b.border ? ImGuiChildFlags_Borders : ImGuiChildFlags_None;
            const float h = height_of(b, 0.0f);
            if (h <= 0.0f) flags |= ImGuiChildFlags_AutoResizeY;
            if (ImGui::BeginChild("##child", {b.width, h}, flags)) draw_blocks(b.children, context);
            ImGui::EndChild();
        } else if (k == "columns") {
            columns_block(b, context);
        } else if (k == "group") {
            draw_blocks(b.children, context);
        } else if (k == "banner") {
            banner_block(b, context);
        } else if (k == "legend") {
            draw_legend(b.legend, b.legend_columns, context);
        } else if (k == "lights") {
            lights_block(b, context);
        } else if (k == "reasons") {
            reasons_block(b, context);
        } else if (k == "timer") {
            timer_block(b, context);
        } else if (k == "progress") {
            Item bar;
            bar.kind = "progress";
            bar.text = b.text;
            bar.fraction = b.fraction;
            bar.tone = b.tone;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const ImVec2 size{b.width > 0.0f ? b.width : ImGui::GetContentRegionAvail().x, b.height > 0.0f ? b.height : ImGui::GetFrameHeight()};
            item_draw(bar, context, p, size);
            ImGui::SetCursorScreenPos(p);
            ImGui::Dummy(size);
        } else if (k == "diagram") {
            if (b.diagram) {
                const float h = height_of(b, std::max(80.0f, ImGui::GetContentRegionAvail().y));
                const float w = b.width > 0.0f ? b.width : ImGui::GetContentRegionAvail().x;
                const auto geometry = draw_diagram(*b.diagram, context, {w, h}, b.id.empty() ? "##diagram" : b.id.c_str());
                if (!b.id.empty()) {
                    context.diagrams[b.id] = geometry;
                    context.layouts[b.id] = b.diagram->layout ? b.diagram->layout : context.layout ? context.layout(b.diagram->station) : nullptr;
                }
            }
        } else if (k == "cells") {
            draw_cells(b.cells, context);
        } else if (k == "menu") {
            if (b.menu) draw_menu(*b.menu, context);
        } else if (k == "tabs") {
            tabs_block(b, context);
        } else if (k == "os_title") {
            os_title_block(b, context);
        } else if (k == "menu_bar") {
            menu_names_block(b, context);
        } else if (k == "status_line") {
            status_line_block(b, context);
        } else if (k == "separator") {
            ImGui::Separator();
        } else if (k == "spacer") { // below zero: down to that much above the window's bottom
            if (b.height < 0.0f) ImGui::Dummy({1.0f, std::max(0.0f, ImGui::GetContentRegionAvail().y + b.height - ImGui::GetStyle().ItemSpacing.y)});
            else ImGui::Dummy({1.0f, b.height > 0.0f ? b.height : 6.0f});
        } else if (const auto it = registry().find(k); it != registry().end()) {
            it->second(b, context);
        } else {
            ImGui::TextDisabled("[%s]", k.c_str());
        }
        if (b.disabled) ImGui::EndDisabled();
        if (!b.id.empty()) context.rects[b.id] = ImRect{at, {at.x + avail, ImGui::GetCursorScreenPos().y}};
        ImGui::PopID();
    }
}

// ---------------------------------------------------------------- the legend and the stretches' cells

namespace {

// A switch being thrown as the legend shows it: a scheme switch's size, its
// number with the plus bar over the stem, the stem up to the point and both
// branches after a gap, thin dim lines through the gaps so the broken
// branches still read as one switch (the developer on screen 01, 2026-12-14:
// «это как?» about a smaller one).
void moving_switch_symbol(ImDrawList* list, const float x0, const float x1, const float top, const float bottom, ImFont* number_font) {
    const ImU32 track = diagram::colour("track");
    const ImU32 dim = diagram::mix(track, ImGui::GetColorU32(ImGuiCol_WindowBg), 0.6f);
    const float xp = x0 + (x1 - x0) * 0.4f;
    const float g = 8.0f;
    const float k = 0.7071f;
    const float len = (bottom - top) / k;
    list->AddLine({xp - 1, bottom}, {xp + g + 1, bottom}, dim, 1.4f);
    list->AddLine({xp, bottom}, {xp + (g + 1) * k, bottom - (g + 1) * k}, dim, 1.4f);
    list->AddLine({x0, bottom}, {xp, bottom}, track, 4.5f);
    list->AddLine({xp + g, bottom}, {x1, bottom}, track, 4.5f);
    list->AddLine({xp + g * k, bottom - g * k}, {xp + len * k, bottom - len * k}, track, 4.5f);
    const ImU32 white = IM_COL32(226, 230, 238, 255);
    ImFont* font = number_font ? number_font : ImGui::GetFont();
    const float size = 13.0f;
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, "5");
    list->AddText(font, size, {xp - 10 - ts.x / 2, bottom - 9 - ts.y}, white, "5");
    list->AddLine({xp - 17, bottom - 7.5f}, {xp - 3, bottom - 7.5f}, white, 1.8f);
}

float symbol_width(const std::string& symbol) {
    if (symbol == "swmoving") return 62.0f;
    return 34.0f;
}

void legend_symbol(ImDrawList* list, const LegendItem& item, const ImRect& box, Context& context) {
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const float x0 = box.Min.x;
    const float x1 = box.Max.x;
    const float y0 = box.Min.y;
    const float y1 = box.Max.y;
    const float cy = (y0 + y1) / 2;
    const std::string first = item.colours.empty() ? std::string("track") : item.colours.front();
    const ImU32 col = diagram::colour(first);
    const ImU32 track = diagram::colour("track");
    const float lw = 4.0f;
    const std::string& k = item.symbol;
    if (k == "line") {
        list->AddLine({x0, cy}, {x1, cy}, col, lw);
    } else if (k == "code") { // draw_codes
        list->AddLine({x0, cy - 2.0f}, {x1, cy - 2.0f}, track, lw);
        list->AddLine({x0, cy + 3.5f}, {x1, cy + 3.5f}, diagram::colour(item.colours.empty() ? first : item.colours.back()), 3.0f);
        if (item.colours.size() > 1) dashes(list, {x0, cy + 3.5f}, {x1, cy + 3.5f}, col, 3.0f, 6.0f, 6.0f);
    } else if (k == "release") {
        list->AddLine({x0, cy}, {x1, cy}, diagram::colour("route"), lw);
        for (float x = x0 + 4; x < x1; x += 8) list->AddLine({x, cy - lw * 0.8f}, {x, cy + lw * 0.8f}, diagram::colour("release"), 2.4f);
    } else if (k == "dash") {
        list->AddLine({x0, cy}, {x1, cy}, track, lw);
        dashes(list, {x0, cy}, {x1, cy}, col, lw * 0.6f, 7.0f, 4.0f);
    } else if (k == "dots") {
        dashes(list, {x0, cy}, {x1, cy}, col, 2.0f, 4.0f, 4.0f);
    } else if (k == "gap") {
        list->AddLine({x0, cy}, {x0 + 13, cy}, col, lw);
        list->AddLine({x1 - 13, cy}, {x1, cy}, col, lw);
    } else if (k == "thin") {
        list->AddLine({x0, cy}, {x1, cy}, col, 1.3f);
    } else if (k == "thick") {
        list->AddLine({x0, cy}, {x1, cy}, col, 3.2f);
    } else if (k == "dashed") {
        dashes(list, {x0, cy}, {x1, cy}, col, 2.2f, 6.0f, 4.0f);
    } else if (k == "ghost") {
        dashes(list, {x0, cy}, {x1, cy}, diagram::mix(col, window, 0.35f), 3.0f, 4.0f, 3.0f);
    } else if (k == "swmoving") {
        moving_switch_symbol(list, x0, x1, y0 - 3, y1 + 2, context.fonts ? context.fonts->diagram.sans_bold : nullptr);
    } else if (k == "box" || k == "hatch" || k == "dim") {
        const bool wide = k == "dim";
        const ImVec2 a{x0 + (wide ? 0.0f : 6.0f), y0 + 1};
        const ImVec2 b{x1 - (wide ? 0.0f : 6.0f), y1 - 1};
        const ImU32 c = wide ? diagram::mix(track, window, 0.45f) : col;
        if (wide) list->AddRectFilled(a, b, diagram::mix(track, window, 0.7f));
        else list->AddRect(a, b, c, 0.0f, 0, 1.5f);
        if (k != "box") {
            list->PushClipRect(a, b, true);
            for (float x = a.x - (b.y - a.y); x < b.x; x += 5.0f) list->AddLine({x, b.y}, {x + (b.y - a.y), a.y}, c, 1.1f);
            list->PopClipRect();
        }
    } else if (k == "ring") {
        list->AddLine({x0, cy}, {x1, cy}, track, lw);
        const ImVec2 c{(x0 + x1) / 2, cy};
        if (first == "nocontrol") {
            list->AddCircleFilled(c, 8.0f, window, 20);
            list->AddCircle(c, 8.0f, col, 20, 2.0f);
            const ImVec2 size = ImGui::CalcTextSize("!");
            list->AddText({c.x - size.x / 2, c.y - size.y / 2}, col, "!");
        } else {
            list->AddCircleFilled(c, 6.0f, window, 16);
            list->AddCircle(c, 6.0f, col, 16, 2.0f);
        }
    } else if (k == "swframe") {
        const float mx = (x0 + x1) / 2;
        list->AddLine({x0, cy}, {x1, cy}, track, lw);
        list->AddLine({mx + 5, cy - 4}, {x1 - 2, cy - 11}, track, lw);
        list->AddRect({mx - 7, cy - 7}, {mx + 7, cy + 7}, col, 0.0f, 0, 1.8f);
    } else if (k == "cross") {
        list->AddLine({x0, cy}, {x1, cy}, track, lw);
        diagram::draw_icon(list, "cross", {(x0 + x1) / 2, cy}, 15.0f, col, window);
    } else if (k == "lamp") {
        std::vector<std::string> colours = item.colours;
        if (colours.empty()) colours.push_back("lamp_yellow");
        if (colours.size() == 1) colours.push_back(colours.front());
        for (std::size_t i = 0; i < colours.size(); ++i) {
            const ImVec2 c{x0 + 8 + static_cast<float>(i) * 16, cy};
            list->AddCircleFilled(c, 6.0f, diagram::colour(colours[i]), 16);
        }
    } else if (k == "lens") {
        const ImVec2 c{x0 + 10, cy};
        list->AddCircleFilled(c, 6.0f, col, 16);
        list->AddCircle(c, 6.0f, IM_COL32(150, 156, 166, 255), 16, 1.0f);
    } else if (k == "unknown") { // a lens whose light is not known: a ring with «?»
        const ImVec2 c{x0 + 10, cy};
        list->AddCircle(c, 6.5f, col, 16, 1.4f);
        const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, "?");
        list->AddText(ImGui::GetFont(), 12.0f, {c.x - size.x / 2, c.y - size.y / 2}, col, "?");
    } else if (k == "frame") {
        list->AddRect({x0 + 4, y0}, {x1 - 4, y1}, col, 3.0f, 0, 2.0f);
    } else if (k == "dashframe") {
        const float a = x0 + 4;
        const float b = x1 - 4;
        dashes(list, {a, y0}, {b, y0}, col, 2.0f, 5.0f, 3.5f);
        dashes(list, {b, y0}, {b, y1}, col, 2.0f, 5.0f, 3.5f);
        dashes(list, {b, y1}, {a, y1}, col, 2.0f, 5.0f, 3.5f);
        dashes(list, {a, y1}, {a, y0}, col, 2.0f, 5.0f, 3.5f);
    } else if (k == "badge") {
        diagram::TrainTag tag;
        tag.number = "24";
        tag.dir = +1;
        tag.kind = diagram::train_kind_from(first).value_or(diagram::TrainKind::other);
        diagram::draw_train_badge(list, {(x0 + x1) / 2, cy}, tag, nullptr, 13.0f, IM_COL32(12, 13, 16, 255));
    } else if (k == "chip") {
        list->AddRectFilled({x0 + 2, y0 + 2}, {x1 - 2, y1 - 2}, diagram::mix(col, window, 0.78f), (y1 - y0) / 2 - 2);
        list->AddRect({x0 + 2, y0 + 2}, {x1 - 2, y1 - 2}, col, (y1 - y0) / 2 - 2);
    } else if (k == "now") {
        list->AddLine({(x0 + x1) / 2, y0 - 2}, {(x0 + x1) / 2, y1 + 2}, col, 2.0f);
    } else if (k == "alarm") {
        const ImVec2 c{(x0 + x1) / 2, cy};
        list->AddCircle(c, 8.0f, col, 20, 2.2f);
        const ImVec2 size = ImGui::CalcTextSize("!");
        list->AddText({c.x - size.x / 2, c.y - size.y / 2}, col, "!");
    } else if (k == "countdown") {
        countdown_at(list, {(x0 + x1) / 2, cy}, 8.0f, 0.7f, item.colours.empty() ? diagram::colour("release") : col, window);
    } else if (k == "callout") {
        number_mark(list, (x0 + x1) / 2, cy, 1, 9.0f);
    } else if (k == "variant") { // a variant button: a white dot over the track
        list->AddLine({x0, y1 - 3}, {x1, y1 - 3}, track, lw);
        list->AddCircleFilled({(x0 + x1) / 2, y1 - 12}, 3.0f, col, 16);
    } else if (k == "bare") { // a track with no overhead wire: the diagram's strokes beside its line
        for (float x = x0 + 4; x < x1; x += 7) list->AddLine({x + 1.9f, cy + lw / 2 + 2.4f}, {x - 1.9f, cy + lw / 2 + 7.8f}, col, 1.6f);
        list->AddLine({x0, cy}, {x1, cy}, track, lw);
    } else if (k == "slot" || k == "slotflash" || k == "beams") { // a cell of a block console: a free track, its lit slot; a raised retarder's beams
        list->AddRectFilled({x0, y0}, {x1, y1}, hump_look::tile, 2.0f);
        const float half = item.colours.empty() || k == "beams" ? 1.5f : 3.5f;
        list->AddRectFilled({x0 + 2, cy - half}, {x1 - 2, cy + half}, half < 2.0f ? hump_look::way : hump_look::slot);
        const bool lit = k == "slotflash" ? context.still || std::fmod(context.time, 1.0) < 0.55 : k == "slot" && !item.colours.empty();
        if (lit) list->AddRectFilled({x0 + 4, cy - 1.5f}, {x1 - 4, cy + 1.5f}, col);
        if (k == "beams")
            for (const float s : {-1.0f, 1.0f}) list->AddRectFilled({x0 + 4, cy + s * 5.0f - 1.5f}, {x1 - 4, cy + s * 5.0f + 1.5f}, col, 1.0f);
    } else if (k == "crossing") { // a level crossing closed: the diagram's road across the track
        const float mid = (x0 + x1) / 2;
        list->AddLine({x0, cy}, {x1, cy}, track, lw);
        for (const float side : {-1.0f, 1.0f}) {
            const float deck = cy + side * (lw / 2 + 1.5f);
            for (const float s : {-3.0f, 3.0f}) list->AddLine({mid + s, deck}, {mid + s, deck + side * 4.0f}, track, 1.2f);
            list->AddLine({mid - 4.5f, deck}, {mid + 4.5f, deck}, diagram::colour("ok"), 1.4f);
            for (const float s : {-5.0f, 0.0f, 5.0f}) list->AddLine({mid + s - 1.6f, deck + side * 6.0f}, {mid + s + 1.6f, deck + side * 6.0f}, col, 1.6f);
        }
    } else if (k == "diamond") { // a switch shared by two areas of control
        const ImVec2 c{(x0 + x1) / 2, cy};
        list->AddQuadFilled({c.x, c.y - 7}, {c.x + 7, c.y}, {c.x, c.y + 7}, {c.x - 7, c.y}, col);
    } else {
        any_icon(list, k, {(x0 + x1) / 2, cy}, 15.0f, col, window);
    }
}

} // namespace

float legend_height(const std::vector<LegendItem>& items, const float width) {
    if (items.empty()) return 0.0f;
    const float row_h = ImGui::GetTextLineHeight() + 6.0f;
    float total = 0.0f;
    std::vector<float> need(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        need[i] = symbol_width(items[i].symbol) + 10.0f + ImGui::CalcTextSize(items[i].text.c_str()).x;
        total += need[i];
    }
    const float gap = std::max(12.0f, (width - total) / static_cast<float>(items.size()));
    float x = 0.0f;
    int rows = 1;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (x > 0.0f && x + need[i] > width + 0.5f) {
            x = 0.0f;
            ++rows;
        }
        x += need[i] + gap;
    }
    return static_cast<float>(rows) * row_h;
}

void draw_legend(const std::vector<LegendItem>& items, const int columns, Context& context) {
    if (items.empty()) return;
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float row_h = ImGui::GetTextLineHeight() + 6.0f;
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const int n = static_cast<int>(items.size());
    if (columns <= 0) {
        // In a row: each item as wide as it needs, the spare room spread
        // evenly; on to the next row where one does not fit.
        float total = 0.0f;
        std::vector<float> need(items.size());
        for (std::size_t i = 0; i < items.size(); ++i) {
            need[i] = symbol_width(items[i].symbol) + 10.0f + ImGui::CalcTextSize(items[i].text.c_str()).x;
            total += need[i];
        }
        const float gap = std::max(12.0f, (width - total) / static_cast<float>(n));
        float x = start.x;
        float y = start.y;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto& item = items[i];
            if (x > start.x && x + need[i] > start.x + width + 0.5f) {
                x = start.x;
                y += row_h;
            }
            const float sym = symbol_width(item.symbol);
            legend_symbol(list, item, {{x, y + 3.0f}, {x + sym, y + row_h - 3.0f}}, context);
            list->AddText({x + sym + 10.0f, y + 3.0f}, text, item.text.c_str());
            x += need[i] + gap;
        }
        ImGui::Dummy({width, y + row_h - start.y});
        return;
    }
    const float col_w = width / static_cast<float>(columns);
    float y = start.y;
    for (int i = 0; i < n; i += columns) {
        float h = row_h;
        for (int k = 0; k < columns && i + k < n; ++k) {
            const auto& item = items[static_cast<std::size_t>(i + k)];
            const float x = start.x + static_cast<float>(k) * col_w;
            const float sym = symbol_width(item.symbol);
            const float wrap = std::max(40.0f, col_w - sym - 18.0f);
            const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, wrap, item.text.c_str());
            legend_symbol(list, item, {{x, y + 3.0f}, {x + sym, y + row_h - 3.0f}}, context);
            list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {x + sym + 10.0f, y + 3.0f}, text, item.text.c_str(), nullptr, wrap);
            h = std::max(h, size.y + 6.0f);
        }
        y += h;
    }
    ImGui::Dummy({width, y - start.y});
}

namespace {

// A stretch's cells: per track the control lamp, the two direction lamps,
// the state in words, «Смена направления» and «Дача согласия». The tracks'
// names in `bold` (the diagram's bold sans), the rest in the current font.
// A stretch's cells' columns: the tracks' names, the words, the two buttons; their whole width.
constexpr float control_w = 38.0f; // the control's arrow and the gap after it
struct CellColumns {
    float label_w = 0.0f, word_w = 0.0f, b1 = 0.0f, b2 = 0.0f, width = 0.0f;
};

CellColumns cell_columns(const StretchCells& cells, ImFont* bold) {
    const ImGuiStyle& style = ImGui::GetStyle();
    if (!bold) bold = ImGui::GetFont();
    const auto bold_width = [&](const std::string& s) { return bold->CalcTextSizeA(bold->FontSize, FLT_MAX, 0.0f, s.c_str()).x; };
    CellColumns c;
    for (const auto& t : cells.tracks) c.label_w = std::max(c.label_w, bold_width(t.track));
    c.label_w += 10.0f;
    for (const char* w : {tr("receiving"), tr("sending"), tr("waits for consent"), tr("direction changing")})
        c.word_w = std::max(c.word_w, ImGui::CalcTextSize(w).x);
    c.word_w += 12.0f;
    const float confirm_w = ImGui::CalcTextSize(tr("Confirm")).x;
    if (cells.buttons) {
        c.b1 = c.b2 = confirm_w;
        const auto widest = [](float& w, const std::initializer_list<const char*> texts) {
            for (const char* t : texts) w = std::max(w, ImGui::CalcTextSize(t).x);
        };
        // The widest of what a track's lamp and buttons may read, so that they do not move as it changes.
        if (std::any_of(cells.tracks.begin(), cells.tracks.end(), [](const StretchTrack& t) { return t.semi; })) {
            c.word_w -= 12.0f;
            widest(c.word_w, {tr("on the way here"), tr("on the way from here"), tr("consent given"), tr("consent received"), tr("consent is asked")});
            c.word_w += 12.0f;
            widest(c.b1, {tr("Ask for the consent"), tr("Ask no more")});
            widest(c.b2, {tr("Take the consent back"), tr("Give the arrival")});
        }
        if (std::any_of(cells.tracks.begin(), cells.tracks.end(), [](const StretchTrack& t) { return !t.semi; })) widest(c.b1, {tr("Change the stretch's direction")});
        widest(c.b2, {tr("Give consent")});
        c.b1 += 2 * style.FramePadding.x;
        c.b2 += 2 * style.FramePadding.x;
    }
    c.width = std::max(c.label_w + control_w + c.word_w + c.b1 + 6 + c.b2, ImGui::CalcTextSize(cells.title.c_str()).x);
    for (const auto& k : cells.keys) {
        const float bw = k.button.empty() ? 0.0f : ImGui::CalcTextSize(k.button.c_str()).x + 2 * style.FramePadding.x + 8.0f;
        c.width = std::max(c.width, ImGui::CalcTextSize(k.text.c_str()).x + bw);
    }
    return c;
}

float cell_height(const StretchCells& cells) {
    return ImGui::GetTextLineHeight() + 5.0f + static_cast<float>(cells.tracks.size() + cells.keys.size()) * 28.0f + 6.0f;
}

// Where draw_cells lays the cells in `width`: the left ones one under another from the left edge, the right ones
// from the right edge beside them; all one under another where the two do not fit across.
struct CellsPlan {
    bool stacked = false;
    float width = 0.0f;  // the widest row of them
    float height = 0.0f;
};

CellsPlan cells_plan(const std::vector<StretchCells>& cells, const float width, ImFont* bold) {
    CellsPlan plan;
    float left = 0.0f, right = 0.0f, left_h = 0.0f, right_h = 0.0f;
    for (const auto& c : cells) {
        const float w = cell_columns(c, bold).width;
        (c.right ? right : left) = std::max(c.right ? right : left, w);
        (c.right ? right_h : left_h) += cell_height(c);
        plan.width = std::max(plan.width, w + 24.0f);
    }
    plan.stacked = left > 0.0f && right > 0.0f && left + right + 24.0f + 32.0f > width;
    plan.height = plan.stacked ? left_h + right_h : std::max(left_h, right_h);
    if (!plan.stacked) plan.width = left + right + 24.0f + 32.0f;
    return plan;
}

void stretch_cells(StretchCells& cells, const float x, const float y, const bool right, ImFont* bold, Context& context) {
    auto* list = ImGui::GetWindowDrawList();
    const ImGuiStyle& style = ImGui::GetStyle();
    const float rh = 28.0f;
    if (!bold) bold = ImGui::GetFont();
    const auto columns = cell_columns(cells, bold);
    const float label_w = columns.label_w, word_w = columns.word_w, b1 = columns.b1;
    const char* change = tr("Change the stretch's direction");
    const char* consent = tr("Give consent");
    const float width = label_w + control_w + word_w + b1 + 6 + columns.b2;
    const float x0 = right ? x - width : x;
    // A title longer than the row of buttons ends where they do at the right edge (found 2026-12-29: «Перегон
    // Ильичёвская ГРЭС — Ильичёвск-I (автоблокировка по каждому пути)» was cut off by it).
    const float title_x = right ? std::min(x0, x - ImGui::CalcTextSize(cells.title.c_str()).x) : x0;
    list->AddText({title_x, y}, ImGui::GetColorU32(ImGuiCol_TextDisabled), cells.title.c_str());
    float yy = y + ImGui::GetTextLineHeight() + 5.0f;
    const bool phase = context.still || std::fmod(context.time, 1.0) < 0.6;
    // A button is known by its stretch and its place, never by where its cell
    // lies in memory: the cells are made anew each frame, and one pressed in a
    // frame and let go in another was two buttons to ImGui, never clicked
    // (testers 2026-12-25).
    ImGui::PushID(cells.title.c_str());
    int place = 0;
    for (auto& t : cells.tracks) {
        const float cy = yy + rh / 2;
        const float th = ImGui::GetTextLineHeight();
        list->AddText(bold, bold->FontSize, {x0, cy - bold->FontSize / 2}, ImGui::GetColorU32(ImGuiCol_Text), t.track.c_str());
        // The control's arrow, the same as over the track on the diagram. It flashes while a change waits
        // for consent or runs (the dispatcher among the testers: «Мигают»).
        const bool wait = !t.pending.empty();
        const diagram::StretchControl control{t.dir, t.receiving, t.busy, wait, t.idle};
        diagram::draw_control_arrow(list, {x0 + label_w + 15, cy}, 30.0f, t.dir, diagram::control_colour(control, phase));
        const float wx = x0 + label_w + control_w;
        const char* word = t.receiving ? tr("receiving") : tr("sending");
        if (t.pending == "changing") word = tr("direction changing");
        else if (wait) word = tr("waits for consent");
        if (t.semi) word = t.word.c_str();
        list->AddText({wx, cy - th / 2}, t.semi ? tone_colour(t.word_tone) : wait ? diagram::colour("lamp_yellow") : ImGui::GetColorU32(ImGuiCol_Text), word);
        if (!cells.buttons) {
            yy += rh;
            continue;
        }
        const float bx = wx + word_w;
        ImGui::PushID(place++);
        ImGui::SetCursorScreenPos({bx, cy - ImGui::GetFrameHeight() / 2});
        // Its width stays when it reads «Подтвердить»: a second press falls on it.
        const auto two_step = [&](const char* text, const char* id, const float w, const bool confirm, const bool lit, const bool can, const std::string& action) {
            ImGui::BeginDisabled(!can && !confirm);
            if (lit || confirm) ImGui::PushStyleColor(ImGuiCol_Button, diagram::mix(diagram::colour("warn"), ImGui::GetColorU32(ImGuiCol_WindowBg), 0.2f));
            if (ImGui::Button((std::string(confirm ? tr("Confirm") : text) + id).c_str(), {w, 0.0f}) && !action.empty()) context.actions.push_back(action);
            if (lit || confirm) ImGui::PopStyleColor();
            ImGui::EndDisabled();
        };
        two_step(t.semi ? t.first.c_str() : change, "###change", b1, t.confirm_change, false, t.can_change, t.change_action);
        ImGui::SetCursorScreenPos({bx + b1 + 6, cy - ImGui::GetFrameHeight() / 2});
        two_step(t.semi ? t.second.c_str() : consent, "###consent", columns.b2, t.confirm_consent, t.pending == "consent", t.can_consent, t.consent_action);
        ImGui::PopID();
        yy += rh;
    }
    // The key-staffs: where each is, and its button.
    for (auto& k : cells.keys) {
        const float cy = yy + rh / 2;
        const float th = ImGui::GetTextLineHeight();
        const float bw = k.button.empty() ? 0.0f : ImGui::CalcTextSize(k.button.c_str()).x + 2 * style.FramePadding.x + 8.0f;
        const float tw = ImGui::CalcTextSize(k.text.c_str()).x;
        const float kx = right ? x - tw - bw : x;
        list->AddText({kx, cy - th / 2}, k.out ? diagram::colour("lamp_yellow") : ImGui::GetColorU32(ImGuiCol_TextDisabled), k.text.c_str());
        if (!k.button.empty()) {
            ImGui::PushID(place);
            ImGui::SetCursorScreenPos({kx + tw + 8.0f, cy - ImGui::GetFrameHeight() / 2});
            if (ImGui::Button(k.button.c_str()) && !k.action.empty()) context.actions.push_back(k.action);
            ImGui::PopID();
        }
        ++place;
        yy += rh;
    }
    ImGui::PopID();
}

} // namespace

float cells_height(const std::vector<StretchCells>& cells, const float width, const Context& context) {
    if (cells.empty()) return 0.0f;
    ImFont* sans = context.fonts ? context.fonts->diagram.sans : nullptr;
    if (sans) ImGui::PushFont(sans);
    const auto plan = cells_plan(cells, width, context.fonts ? context.fonts->diagram.sans_bold : nullptr);
    if (sans) ImGui::PopFont();
    return plan.height;
}

void draw_cells(std::vector<StretchCells>& cells, Context& context) {
    if (cells.empty()) return;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x;
    ImFont* sans = context.fonts ? context.fonts->diagram.sans : nullptr;
    ImFont* bold = context.fonts ? context.fonts->diagram.sans_bold : nullptr;
    if (sans) ImGui::PushFont(sans);
    const auto plan = cells_plan(cells, width, bold);
    // Too narrow even for one cell: it scrolls sideways (with the window's scrollbar) rather than going past the edge.
    width = std::max(width, plan.width);
    float left_y = start.y + 2.0f, right_y = left_y;
    for (auto& c : cells) {
        auto& y = c.right && !plan.stacked ? right_y : left_y;
        stretch_cells(c, c.right ? start.x + width - 12.0f : start.x + 12.0f, y, c.right, bold, context);
        y += cell_height(c);
    }
    if (sans) ImGui::PopFont();
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy({width, plan.height});
}

namespace {

// The folded line laid from `at` (drawn into `list`, or only measured with none): its width.
float cells_line(const std::vector<StretchCells>& cells, ImFont* bold, ImDrawList* list, const ImVec2 at, const Context& context) {
    if (!bold) bold = ImGui::GetFont();
    const float th = ImGui::GetTextLineHeight();
    const float cy = at.y + 12.0f;
    const bool phase = context.still || std::fmod(context.time, 1.0) < 0.6;
    float x = at.x + 12.0f;
    for (std::size_t ci = 0; ci < cells.size(); ++ci) {
        const auto& c = cells[ci];
        if (ci > 0) x += 28.0f;
        if (list) list->AddText({x, cy - th / 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled), c.title.c_str());
        x += ImGui::CalcTextSize(c.title.c_str()).x + 10.0f;
        for (std::size_t ti = 0; ti < c.tracks.size(); ++ti) {
            const auto& t = c.tracks[ti];
            if (ti > 0) x += 14.0f;
            if (list) list->AddText(bold, bold->FontSize, {x, cy - bold->FontSize / 2}, ImGui::GetColorU32(ImGuiCol_Text), t.track.c_str());
            x += bold->CalcTextSizeA(bold->FontSize, FLT_MAX, 0.0f, t.track.c_str()).x + 6.0f;
            const bool wait = !t.pending.empty();
            const diagram::StretchControl control{t.dir, t.receiving, t.busy, wait, t.idle};
            if (list) diagram::draw_control_arrow(list, {x + 12.0f, cy}, 24.0f, t.dir, diagram::control_colour(control, phase));
            x += 30.0f;
            if (t.semi) {
                if (list) list->AddText({x, cy - th / 2}, tone_colour(t.word_tone), t.word.c_str());
                x += ImGui::CalcTextSize(t.word.c_str()).x + 4.0f;
            } else if (wait) {
                const char* word = t.pending == "changing" ? tr("direction changing") : tr("waits for consent");
                if (list) list->AddText({x, cy - th / 2}, diagram::colour("lamp_yellow"), word);
                x += ImGui::CalcTextSize(word).x + 4.0f;
            }
        }
    }
    return x + 12.0f - at.x;
}

} // namespace

ImVec2 cells_line_size(const std::vector<StretchCells>& cells, const Context& context) {
    if (cells.empty()) return {0.0f, 0.0f};
    ImFont* sans = context.fonts ? context.fonts->diagram.sans : nullptr;
    if (sans) ImGui::PushFont(sans);
    const float width = cells_line(cells, context.fonts ? context.fonts->diagram.sans_bold : nullptr, nullptr, {0.0f, 0.0f}, context);
    if (sans) ImGui::PopFont();
    return {width, 24.0f};
}

void draw_cells_line(const std::vector<StretchCells>& cells, Context& context) {
    if (cells.empty()) return;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImFont* sans = context.fonts ? context.fonts->diagram.sans : nullptr;
    if (sans) ImGui::PushFont(sans);
    const float width = cells_line(cells, context.fonts ? context.fonts->diagram.sans_bold : nullptr, ImGui::GetWindowDrawList(), start, context);
    if (sans) ImGui::PopFont();
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy({std::max(width, ImGui::GetContentRegionAvail().x), 24.0f});
}

} // namespace openrts::dispatch
