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
// openRTS's sky's settings: its air, the colours of the sky and sunsets (text_sky.cpp).
[[nodiscard]] std::span<const TextPair> sky_texts();

} // namespace openrts::ui
