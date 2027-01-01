// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "atmosphere_ui.hpp"

#include <algorithm>
#include <cstddef>

#include "ui_text.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>

#include <openrts/ui/layout.hpp>

#include "ui_slider.hpp"
#endif

namespace openrts::viewer {
namespace {

// The presets' names and what each shows (renderer::atmosphere_preset's order).
[[nodiscard]] const char* preset_name(const std::size_t index) {
    switch (index) {
    case 0: return tr("As on Earth");
    case 1: return tr("Haze");
    case 2: return tr("Wildfire smoke");
    case 3: return tr("After a volcanic eruption");
    case 4: return tr("Clean mountain air");
    case 5: return tr("Raspberry sunset");
    default: return tr("custom##atmosphere");
    }
}

[[nodiscard]] const char* preset_note(const std::size_t index) {
    switch (index) {
    case 0: return tr("A clear summer day: a blue sky, a yellow and orange sunset. The sky as openRTS has always drawn it.");
    case 1: return tr("Summer haze, dust, moist air: a paler sky, a dull orange sun low down, the distance hazy.");
    case 2:
        return tr("Smoke of forest fires: its small particles take blue light more than red, so the sun is red even high up and the sky brown.");
    case 3:
        return tr("Droplets of sulphuric acid some 20 km up (as after the Pinatubo eruption, 1991): when the sun has set they are still lit and "
                  "glow pink and lilac.");
    case 4: return tr("As high in the mountains: less air, next to no dust: a deep blue sky, a white sun, a yellower sunset.");
    case 5:
        return tr("For fun, not from the Earth: much ozone and a volcanic layer: by day a lilac-blue sky, after sunset raspberry over a red "
                  "horizon.");
    default: return tr("Your own: set by the sliders below.");
    }
}

#ifdef OPENRTS_HAS_IMGUI
// A slider under its label (the label wrapped on a line of its own).
bool labelled_slider(const char* label, const char* id, float* value, const renderer::AtmosphereRange range, const char* format,
                     const char* typed_format, const ImGuiSliderFlags flags = 0) {
    ui::wrapped_text(label);
    ImGui::SetNextItemWidth((std::min)(ImGui::GetContentRegionAvail().x, 320.0f));
    return slider_with_input(id, value, range.low, range.high, format, typed_format, flags);
}
#endif

} // namespace

float atmosphere_visibility_km(const renderer::Atmosphere& air) {
    const auto medium = renderer::atmosphere_medium(air);
    const double extinction = medium.rayleigh[1] + medium.mie_extinction[1];
    return extinction > 0.0 ? static_cast<float>(3.912 / extinction / 1000.0) : 9999.0f;
}

bool draw_atmosphere_settings(renderer::Atmosphere& air) {
#ifdef OPENRTS_HAS_IMGUI
    bool changed = false;
    ImGui::PushID("##atmosphere");
    ImGui::SeparatorText(tr("Atmosphere: the colours of the sky and sunsets"));
    const std::size_t chosen = renderer::matching_atmosphere_preset(air);
    ImGui::SetNextItemWidth((std::min)(ImGui::GetContentRegionAvail().x, 320.0f));
    if (ImGui::BeginCombo("##preset", preset_name(chosen))) {
        for (std::size_t i = 0; i < renderer::atmosphere_preset_count; ++i) {
            if (ImGui::Selectable(preset_name(i), i == chosen)) {
                air = renderer::atmosphere_preset(i).air;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    ui::wrapped_hint(preset_note(renderer::matching_atmosphere_preset(air)));

    // The sliders: what each is, in words; the Earth's clear day at 1 (x1).
    changed |= labelled_slider(tr("Air: the sky's blue (less: as in the mountains; more: a whiter sky, a redder sunset)"), "##air", &air.air,
                               renderer::atmosphere_air_range, "x%.2f", "%.2f", ImGuiSliderFlags_Logarithmic);
    changed |= labelled_slider(tr("Haze and dust near the ground (a paler sky, a dimmer sun, the distance hazy)"), "##haze", &air.haze,
                               renderer::atmosphere_haze_range, "x%.1f", "%.1f", ImGuiSliderFlags_Logarithmic);
    {
        float km = air.haze_height / 1000.0f;
        if (labelled_slider(tr("How high the haze reaches"), "##haze_height", &km,
                            {renderer::atmosphere_haze_height_range.low / 1000.0f, renderer::atmosphere_haze_height_range.high / 1000.0f},
                            tr("%.1f km"), "%.1f")) {
            air.haze_height = km * 1000.0f;
            changed = true;
        }
    }
    changed |= labelled_slider(tr("Haze particles: 0 large (a white haze), 2 small (smoke: a red sun even high up)"), "##particles",
                               &air.particles, renderer::atmosphere_particles_range, "%.1f", "%.1f");
    {
        float percent = air.soot * 100.0f;
        if (labelled_slider(tr("Soot in the haze: light it takes in, not scatters (a darker, duller sky and sun)"), "##soot", &percent,
                            {renderer::atmosphere_soot_range.low * 100.0f, renderer::atmosphere_soot_range.high * 100.0f}, "%.0f %%",
                            "%.0f")) {
            air.soot = percent / 100.0f;
            changed = true;
        }
    }
    changed |= labelled_slider(tr("Ozone: it takes orange light, the twilight stays blue and turns purple"), "##ozone", &air.ozone,
                               renderer::atmosphere_ozone_range, "x%.1f", "%.1f");
    changed |= labelled_slider(tr("Volcanic layer in the stratosphere: crimson and lilac twilight (0.1 .. 0.2: as after Pinatubo, 1991; 0: none)"),
                               "##volcanic", &air.volcanic, renderer::atmosphere_volcanic_range, "%.2f", "%.2f");
    ImGui::BeginDisabled(air.volcanic <= 0.0f);
    {
        float km = air.volcanic_height / 1000.0f;
        if (labelled_slider(tr("How high the volcanic layer is"), "##volcanic_height", &km,
                            {renderer::atmosphere_volcanic_height_range.low / 1000.0f, renderer::atmosphere_volcanic_height_range.high / 1000.0f},
                            tr("%.0f km"), "%.0f")) {
            air.volcanic_height = km * 1000.0f;
            changed = true;
        }
    }
    ImGui::EndDisabled();
    if (changed) air = renderer::clamped(air);
    ui::wrapped_text(trf("Visibility near the ground: %.0f km", atmosphere_visibility_km(air)).c_str());
    ui::wrapped_hint(tr("What colours a sunset: a low sun's light crosses some forty times more air than a high one's, and the air scatters "
                        "blue light away first, so yellow, orange and red are left. Haze and dust dim the sun and pale the sky; the smaller "
                        "their particles, the redder the sun. Ozone takes orange light and keeps the twilight sky blue; droplets high up after "
                        "a volcano stay lit after the sun has set and glow crimson and lilac. Clouds lit from below by the low sun take its "
                        "colour. Under a thick overcast the light is grey."));
    if (ImGui::Button(tr("As on Earth##atmosphere_reset")) && !(air == renderer::Atmosphere{})) {
        air = renderer::Atmosphere{};
        changed = true;
    }
    ImGui::PopID();
    return changed;
#else
    (void)air;
    return false;
#endif
}

} // namespace openrts::viewer
