// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The Russian texts kept apart from text.cpp's table, merged into it.

#include <span>

namespace openrts::ui {

struct TextPair {
    const char* english;
    const char* russian;
};

// The server's messages and its log (text_server.cpp).
[[nodiscard]] std::span<const TextPair> server_texts();
// The server console's answers (text_console.cpp).
[[nodiscard]] std::span<const TextPair> console_texts();
// The game's log, its console (Ctrl+F2) and openrts.log, by the parts of
// the code that write it (2026-12-03): the train and its DLLs
// (text_log_train.cpp), the network (text_log_net.cpp), the window and
// the start (text_log_window.cpp), the scene, the activity, the renderer
// (text_log_scene.cpp).
[[nodiscard]] std::span<const TextPair> log_train_texts();
[[nodiscard]] std::span<const TextPair> log_net_texts();
[[nodiscard]] std::span<const TextPair> log_window_texts();
[[nodiscard]] std::span<const TextPair> log_scene_texts();
// The described types' labels and units (reflect::Meta; text_fields.cpp).
[[nodiscard]] std::span<const TextPair> fields_texts();
// The map editor's (text_editor.cpp).
[[nodiscard]] std::span<const TextPair> editor_texts();
// The consist editor's (text_consist.cpp).
[[nodiscard]] std::span<const TextPair> consist_texts();
// The map editor's Fill tool's (text_fill.cpp).
[[nodiscard]] std::span<const TextPair> fill_texts();
// The pneumatics inspector's and the devices' parts' names (text_air.cpp).
[[nodiscard]] std::span<const TextPair> air_texts();
// The dispatchers' consoles: the АРМ's windows and legends (text_dispatch.cpp).
[[nodiscard]] std::span<const TextPair> dispatch_texts();
// The benchmark: the launcher's tab, the measure, the message for Discord (text_benchmark.cpp).
[[nodiscard]] std::span<const TextPair> benchmark_texts();
// The game's menu on Esc and the graphics' short rows (text_menu.cpp).
[[nodiscard]] std::span<const TextPair> menu_texts();
// Script mods: their loading, their errors, the "Scripts" window (text_mods.cpp).
[[nodiscard]] std::span<const TextPair> mods_texts();
// The speed recorder tape: its analysis, table, rules (text_tape.cpp).
[[nodiscard]] std::span<const TextPair> tape_texts();
// The player's own control desks: their window and messages (text_desk.cpp).
[[nodiscard]] std::span<const TextPair> desk_texts();
// openRTS's sky's settings: its air, the colours of the sky and sunsets (text_sky.cpp).
[[nodiscard]] std::span<const TextPair> sky_texts();
// The map editor's look: its toolbar, start screen, messages (text_look.cpp).
[[nodiscard]] std::span<const TextPair> look_texts();
// Where the cars go to be loaded and unloaded (text_cargo.cpp).
[[nodiscard]] std::span<const TextPair> cargo_texts();
// The points where freight trains appear by themselves (text_spawn.cpp).
[[nodiscard]] std::span<const TextPair> spawn_texts();
// The map editor's train paths (text_train_paths.cpp).
[[nodiscard]] std::span<const TextPair> train_path_texts();
// The map editor's roads (text_roads.cpp).
[[nodiscard]] std::span<const TextPair> road_texts();
// The map editor's platforms (text_platforms.cpp).
[[nodiscard]] std::span<const TextPair> platform_texts();
// The map editor's fences (text_fences.cpp).
[[nodiscard]] std::span<const TextPair> fence_texts();
// The import of models: what the importers say of a file (text_import.cpp).
[[nodiscard]] std::span<const TextPair> import_texts();
// Its contact lines (text_catenary.cpp).
[[nodiscard]] std::span<const TextPair> catenary_texts();
// The map editor's signals: their letters and RTS values (text_signal_values.cpp).
[[nodiscard]] std::span<const TextPair> signal_values_texts();
// A map's signalling file, the zones openRTS lights (text_signalling_file.cpp).
[[nodiscard]] std::span<const TextPair> signalling_file_texts();
[[nodiscard]] std::span<const TextPair> signalling_editor_texts();
// The cases of wrong signals: the server's history, the console's windows (text_signal_cases.cpp).
[[nodiscard]] std::span<const TextPair> signal_case_texts();
// The animation and the graphs it is written in (text_anim.cpp).
[[nodiscard]] std::span<const TextPair> anim_texts();
// The editor's graph window (text_graph.cpp).
[[nodiscard]] std::span<const TextPair> graph_texts();

} // namespace openrts::ui
