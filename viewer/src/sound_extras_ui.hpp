// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <imgui.h>

#include <openrts/ui/text.hpp>

#include "viewer_state.hpp"

namespace openrts::viewer {

// The checkboxes of openRTS's own sounds (SoundExtras), for the panel's
// General tab and the launcher's settings. They take effect at once.
inline void draw_sound_extras() {
    using ui::tr;
    SoundExtras extras = sound_extras();
    bool changed = false;
    ImGui::TextDisabled("%s", tr("openRTS's own sounds (not in RTS):"));
    changed |= ImGui::Checkbox(tr("Rain and snow on the body, heard inside the train"), &extras.rain_inside);
    changed |= ImGui::Checkbox(tr("Doppler effect: a passing train's sound higher coming, lower going"), &extras.doppler);
    changed |= ImGui::Checkbox(tr("Echo in tunnels, cuttings and under platform roofs"), &extras.echo);
    changed |= ImGui::Checkbox(tr("Brake shoes squealing as the train slows to a stop"), &extras.brake_squeal);
    changed |= ImGui::Checkbox(tr("Pantograph arcs crackling and buzzing (the sparks stay seen without it)"), &extras.pantograph_arcs);
    changed |= ImGui::Checkbox(tr("Track retarders squealing on the wheels and letting go (a mod's sounds)"), &extras.track_retarders);
    changed |= ImGui::Checkbox(tr("Couplers jerking as the train is pulled out (openRTS's couplers, a mod's sounds)"), &extras.coupler_jerks);
    ImGui::TextUnformatted(tr("The САВПЭ's announcements heard through:"));
    ImGui::Indent();
    changed |= ImGui::RadioButton(tr("a clean sound, as the file is##savpe_speaker"), &extras.savpe_speaker, 0);
    changed |= ImGui::RadioButton(tr("a car's speaker: narrow, a little hoarse, humming##savpe_speaker"), &extras.savpe_speaker, 1);
    changed |= ImGui::RadioButton(tr("a worn-out speaker on a weak amplifier with no ground: buzzing, punching through, crackling##savpe_speaker"), &extras.savpe_speaker, 2);
    ImGui::Unindent();
    if (changed) set_sound_extras(extras);
}

} // namespace openrts::viewer
