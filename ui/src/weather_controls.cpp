// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/ui/weather_controls.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>

#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::ui {

const char* wind_point_text(const float from_degrees) {
    static constexpr const char* points[] = {"northerly (from the north)", "north-easterly (from the north-east)", "easterly (from the east)",
                                             "south-easterly (from the south-east)", "southerly (from the south)",
                                             "south-westerly (from the south-west)", "westerly (from the west)",
                                             "north-westerly (from the north-west)"};
    const float bearing = std::isfinite(from_degrees) ? std::fmod(std::fmod(from_degrees, 360.0f) + 360.0f, 360.0f) : 0.0f;
    return tr(points[static_cast<int>(std::lround(bearing / 45.0f)) % 8]);
}

std::string wind_words(const float speed, const float from_degrees) {
    if (!(speed >= 0.5f)) return tr("calm");
    return trf("%s, %.0f m/s", wind_point_text(from_degrees), speed);
}

WeatherEffectsEdit weather_effects_controls(WeatherEffectsChoice& c, const char* environment_wind) {
    WeatherEffectsEdit edit;
    // A slider held or let go this frame.
    const auto track = [&edit] {
        if (ImGui::IsItemActive()) edit.active = true;
        if (ImGui::IsItemDeactivatedAfterEdit()) edit.done = true;
    };
    ImGui::PushID("weather_effects");
    {
        const char* strengths[] = {tr("as the weather"), tr("drizzle"), tr("rain##strength"), tr("downpour"), tr("my own##strength"), tr("blizzard")};
        c.strength = std::clamp(c.strength, 0, 5);
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::Combo(tr("Rain and snow strength"), &c.strength, strengths, 6)) edit.changed = edit.done = true;
        if (c.strength == 4) {
            same_line_if_fits(160.0f);
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::SliderFloat("##precipitation_custom", &c.amount, 0.1f, 3.0f, "%.2f")) edit.changed = true;
            track();
        }
    }
    // The wind near the ground: the route's environment's, or set here.
    const auto radio_fits = [](const char* label) {
        same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label, nullptr, true).x);
    };
    ImGui::TextUnformatted(tr("Wind:"));
    radio_fits(tr("as the route's environment##wind"));
    if (ImGui::RadioButton(tr("as the route's environment##wind"), !c.wind_by_hand) && c.wind_by_hand) {
        c.wind_by_hand = false;
        edit.changed = edit.done = true;
    }
    radio_fits(tr("set by hand##wind"));
    if (ImGui::RadioButton(tr("set by hand##wind"), c.wind_by_hand) && !c.wind_by_hand) {
        c.wind_by_hand = true;
        edit.changed = edit.done = true;
    }
    if (!c.wind_by_hand) {
        if (environment_wind) wrapped_hint(environment_wind);
    } else {
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderFloat(tr("Wind speed, m/s"), &c.wind_speed, 0.0f, 30.0f, "%.1f")) edit.changed = true;
        track();
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderFloat(tr("Blows from, degrees"), &c.wind_from, 0.0f, 360.0f, "%.0f")) edit.changed = true;
        track();
        c.wind_speed = std::clamp(c.wind_speed, 0.0f, 40.0f);
        c.wind_from = std::clamp(c.wind_from, 0.0f, 360.0f);
        // What it is in words, beside the sliders while it fits.
        const auto words = wind_words(c.wind_speed, c.wind_from);
        same_line_if_fits(ImGui::CalcTextSize(words.c_str()).x);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.85f, 1.0f, 1.0f));
        wrapped_text(words.c_str());
        ImGui::PopStyleColor();
        wrapped_hint(tr("(0 from the north, 90 from the east, 180 from the south, 270 from the west)"));
    }
    ImGui::PopID();
    return edit;
}

} // namespace openrts::ui
