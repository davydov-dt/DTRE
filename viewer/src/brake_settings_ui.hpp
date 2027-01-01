// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The brakes' settings, one section for the start menu's Settings page and
// the game's Train window (2026-11-22, testers: the two had different
// settings and players looked for them in the wrong one). On top one
// choice, the preset, and a line of what it gives; under "Details" the
// settings one by one, each shown only where it works. All remembered
// (viewer_state.hpp) under the keys the game has used since 2026-11-13.

#include <string>

#include <openrts/simulation/train.hpp>

namespace openrts::viewer {

struct BrakeSettings {
    bool realistic = true;     // realistic_air: openRTS's air model
    int dll_air = 2;           // dll_air: trains with locomotive DLLs, 0 RTS's air, 1 the DLL's valve, 2 openRTS's valve
    bool gauges = true;        // gauges_openrts_air: the cab's air gauges from the model
    int rails = 1;             // rails: 0 as RTS, 1 by the weather, 2.. dry, wet, snow, ice, leaves
    bool limit = true;         // limit_brake_force: at most real stock's
    bool stability = true;     // distributor_stability (the RTS model)
    int condition = 6;         // brake_condition: 0 as the files, 1..10
    int pressing = 100;        // brake_pressing, %
    int own_brakes = 1;        // own_brakes: 1 openRTS's cab brake devices
    int brake_numbers = 1;     // brake_numbers: 1 the books' (the default since 2026-12-05), 0 Brakes.dll's
    int own_klub = 1;          // own_klub: 1 openRTS's КЛУБ
    bool no_brakes_dll = true; // no_brakes_dll: not loaded where all of it is openRTS's (from the next train)
    bool klub_objects = false; // klub_objects
    bool ek_switches = false;  // ek_switches: the ЭК's limits at switches (simulation::ek_switch_limits())
    bool klub_map = true;      // klub_map
    int overcharge_seconds = 100; // overcharge_removal: 0.2 kgf/cm² of overcharge off in 50-200 s (simulation::overcharge_removal_seconds())
    bool freight_auto_mode = true; // freight_auto_mode (on unless turned off, 2026-12-03): the freight cars' auto mode 265А-1 (simulation::TrainSettings::freight_auto_mode)
    bool physical_air = false; // physical_air: the realistic air's pipe, 395 and freight cars' ВР 483 of parts (experimental; simulation::TrainSettings::physical_air)
    bool dll_64 = false;
    int own_savpe = 1;
    bool savpe_glow = true;    // savpe_glow: its screen's text blue-green with a glow (viewer::CabScreens::set_glow), else as the cab's font
    int passenger_gear = 0;    // passenger_gear: under openRTS's couplers the passenger cars' and multiple units' draft gear: 0 the files' couplings, 1 Р-2П, 2 Р-5П (experimental)
    int own_couplers = 0;      // own_couplers: 1 openRTS's (draft gears), 0 RTS's springs         // own_savpe: 1 openRTS's САВПЭ (Usavp.dll not loaded)           // dll_64: the locomotive DLLs' 64-bit builds where a consist has them all (LegacyConsist::set_prefer_64bit_dlls)
    // derailment: cars come off the rails (simulation::TrainSettings::derailment)
    // in every train of a single player's world; on in both presets (RTS
    // derails) and not part of them: a preset chosen keeps it. A network
    // game's server decides for its trains (--no-derail), this not used there.
    bool derailment = true;
    bool operator==(const BrakeSettings&) const = default;
};

enum class BrakePreset { openrts, rts, own };

// The preset's settings (the КЛУБ's object line and map, the overcharge's
// removal, the freight cars' auto mode and derailment stay as they are).
[[nodiscard]] BrakeSettings brake_preset(BrakePreset preset, const BrakeSettings& now);
[[nodiscard]] BrakePreset brake_preset_of(const BrakeSettings& settings);

[[nodiscard]] BrakeSettings load_brake_settings();
void remember_brake_settings(const BrakeSettings& settings);
// What a train of the player's is given of them (TrainView::update),
// read again only after something was remembered: may be asked every frame.
[[nodiscard]] const simulation::TrainSettings& remembered_train_settings();

// What the game knows of the driven train, shown beside the settings
// (empty: nothing to show; the start menu gives none).
struct BrakeSettingsStatus {
    std::string train;     // its brakes, КЛУБ and Brakes.dll now
    std::string rails;     // the rails by the weather now
    std::string map;       // the ЭК's map
    std::string condition; // this train's wear
    std::string pressing;  // this train's shoes' force
    // A network game: the server decides what is the world's (derailment);
    // shown, not changed here.
    bool network = false;
};

// Draws the section (ImGui); remembers what was changed. True when
// `settings` changed. `label_width`: its labels' column, as the page's.
bool draw_brake_settings(BrakeSettings& settings, const BrakeSettingsStatus* status, float label_width = 200.0f);

} // namespace openrts::viewer
