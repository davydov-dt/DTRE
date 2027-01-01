// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The Fill window's rows, the same in each of its modes (fill_tools.cpp,
// road_tools.cpp).

#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>

#include <imgui.h>

#include <cfloat>

namespace openrts::editor::fill_ui {

// A label on its own row, then the item the whole width.
inline void row_label(const char* label) {
    ui::wrapped_text(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

inline bool float_row(const char* label, const char* id, double& value, const float low, const float high, const char* format, const bool logarithmic = false) {
    row_label(label);
    auto shown = static_cast<float>(value);
    if (!ImGui::SliderFloat(id, &shown, low, high, format, logarithmic ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None)) return false;
    value = shown;
    return true;
}

// Buttons in a row, the chosen one lit: true when another was pressed.
inline bool choice_buttons(const char* const* labels, const int count, int& chosen) {
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        const bool on = chosen == i;
        if (i > 0) ui::same_line_for(labels[i]);
        if (ui::look::button(ui::look::Icon::none, labels[i], {.selected = on}) && !on) {
            chosen = i;
            changed = true;
        }
    }
    return changed;
}

} // namespace openrts::editor::fill_ui
