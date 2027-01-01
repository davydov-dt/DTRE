// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace openrts::viewer {

// Where openRTS keeps what it writes for the player: viewer_state.ini, the
// game's log (openrts.log), imgui.ini, saved views (debug_views) and Track
// control's paths (user_paths). %LOCALAPPDATA%\openRTS on Windows
// ($XDG_DATA_HOME/openRTS elsewhere), made on first use, with the settings
// an older version kept next to the program or in the working directory
// copied in once; next to the program instead when a file `portable.txt`
// lies there.
[[nodiscard]] const std::filesystem::path& user_data_directory();

// What the viewer remembers between runs: viewer_state.ini in
// user_data_directory(), one `key=value` per line, UTF-8 (the consist folder
// of Track control's file dialog, where the HUD panels were dragged to).
[[nodiscard]] std::optional<std::string> remembered(std::string_view key);
void remember(std::string_view key, std::string_view value);
// Grows with every remember() of this run.
[[nodiscard]] std::uint64_t remembered_revision() noexcept;

// The file kept as it is for the rest of the run (the full benchmark's
// switches, docs/benchmark.md): from here on what is remembered stays in
// memory only, read back by remembered() in this run, never written.
void freeze_remembered() noexcept;
[[nodiscard]] bool remembered_frozen() noexcept;

// Once per player (2026-11-22, testers: most new players asked why the
// train does not go): the brakes set to openRTS's realistic preset with
// openRTS's brakes and КЛУБ and no Brakes.dll where all of it is openRTS's,
// over whatever was remembered; later choices are kept. Called by the
// launcher and the viewer before they read the settings.
void apply_settings_defaults();

// Captures of the panels (--capture-panel <tab>): the panels shown on that
// tab (the viewer's PanelState::Tab, -1 none) with their sections open.
void set_capture_panel(int tab) noexcept;
[[nodiscard]] int capture_panel() noexcept;
// Captures of F5's car table (--capture-car-info): shown from the start.
void set_capture_car_info(bool on) noexcept;
[[nodiscard]] bool capture_car_info() noexcept;

// "For developers" (2026-11-22, the settings redesign's stage 2): the
// debug settings and readouts, the Performance tab and the inspector shown
// only while it is on. Off by default; the launcher's Settings and the
// panel's General tab have its checkbox, F12 turns it on and off in the
// game. Remembered ("developer_mode").
[[nodiscard]] bool developer_mode();
// keep false: this run only (--developer, captures).
void set_developer_mode(bool on, bool keep = true);

// openRTS's own sounds, beyond RTS (2026-11-22, testers): each on by
// default, remembered ("sound_rain_inside", "sound_doppler", "sound_echo",
// "sound_brake_squeal", "sound_pantograph_arcs").
struct SoundExtras {
    bool rain_inside = true;  // rain_in / snow_in in the train's cab or salon
    bool doppler = true;      // a sound moving to or from the listener
    bool echo = true;         // tunnels, cuttings, platforms' roofs
    bool brake_squeal = true; // the shoes on the wheels, slowing to a stop (train_extra_sounds.hpp)
    // The pantographs' arcs' snap and buzz (pantograph_arcs.hpp; the arcs
    // still seen without them, testers 2026-12-02).
    bool pantograph_arcs = true;
    // The track retarders' squeal and release, openRTS's own sound where a
    // retarder has none (retarder_sounds.hpp; a mod's clips).
    bool track_retarders = true;
    // openRTS's couplers' jerk as a train is pulled out (coupler_sounds.hpp;
    // a mod's clips).
    bool coupler_jerks = true;
    // The САВПЭ's announcements through a car's loudspeaker
    // (audio::SpeakerWear: 0 clean, 1 a car's speaker, 2 worn out;
    // testers 2026-12-21). Kept as sound_savpe_speaker.
    int savpe_speaker = 1;
};
[[nodiscard]] const SoundExtras& sound_extras();
void set_sound_extras(const SoundExtras& extras);

[[nodiscard]] std::filesystem::path remembered_folder(std::string_view key);
void remember_folder(std::string_view key, const std::filesystem::path& folder);

} // namespace openrts::viewer
