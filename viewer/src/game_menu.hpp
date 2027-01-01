// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The game's menu on Esc (2026-12-15; the players chose it over two
// generations of mockups, tools/menu-mockups): tiles with a picture and a
// few words each (Continue, Saves, the track map, Settings, Controls,
// Exit); the settings a row each, its level between arrows and what the
// level does in a box under the rows. A modal window over the game: the
// scene takes no keys or clicks while it is open, and in single player the
// world stands (menu_pauses). The old panel with everything in it stays on
// Shift+Esc.

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "brake_settings_ui.hpp"
#include "graphics_settings.hpp"
#include "window_mode.hpp"

namespace openrts::audio {
class AudioEngine;
}

namespace openrts::viewer {

class ViewerScene;

enum class GameMenuPage : std::uint8_t { main, saves, graphics, screen, sound, game, brakes, controls, exit, environment };

// The Screen page's settings: the window's own (window_viewer's panel
// keeps them); the menu changes the copy, the window applies it.
struct MenuScreen {
    WindowMode window_mode = WindowMode::windowed;
    bool window_mode_fixed = false; // always a window (a capture)
    bool vsync = true;
    bool vsync_optional = false; // the surface may present without it
    int fps_limit = 0;           // 0 none, else 30..500
    std::uint32_t msaa = 4;      // from the next start
    std::uint32_t msaa_now = 4;  // this start's
    bool temporal_possible = false; // the frame takes TAA and DLSS (HDR, openRTS's renderer)
    bool taa = false;
    int taa_scale = 0; // TAAU: 0 100 %, 1 77 %, 2 67 %, 3 58 %, 4 50 %
    int dlss = 0;      // 0 off, 1 DLAA, 2 67 %, 3 58 %, 4 50 %, 5 33 %
    std::string dlss_error;
    float fov = 55.0f; // degrees, vertical
    int backend = 0;   // from the next start: auto, vulkan, dx12, opengl
    std::string backend_now;
    bool operator==(const MenuScreen&) const = default;
};

struct MenuSave {
    std::string name;
    std::string when;
};

// The menu between frames (the window's PanelState keeps it).
struct GameMenuState {
    bool open = false;
    GameMenuPage page = GameMenuPage::main;
    // The row each settings page shows in its box (last touched).
    std::array<int, 10> focus{};
    int keys_section = 0;
    std::array<char, 64> find{};
    std::array<char, 96> save_name{};
    // The saves' list, read when the page opens and after a save.
    std::vector<MenuSave> saves;
    bool saves_read = false;
    // The brakes' settings, read when the page opens.
    BrakeSettings brakes;
    bool brakes_read = false;
    bool brakes_all = false; // every brake setting shown
    // The time of this game's last save ("14:02"), empty: none yet.
    std::string last_saved;
};

// What the window gives the menu this frame.
// The Environment page's (a tester asked how to change the time in the new
// menu, 2026-12-18): the game's clock and weather as window_viewer's clock
// keeps them; the menu changes the copy, the window applies it.
struct MenuEnvironment {
    double time_of_day = 12.0 * 3600.0; // s from midnight
    float speed = 1.0f;                 // the time of day's pace: 0 stands
    int season = 1;                     // RTS's order: spring, summer, autumn, winter
    int weather = 0;                    // RTS's order: clear, snow, rain; then 3, a thunderstorm
    bool networked = false;             // the server sets them: shown, not changed
    bool fixed_light = false;           // the route has no environment: the time changes no light
};

struct GameMenuFrame {
    bool pauses = false;  // the world stands while it is open
    std::string status;   // the last save's or load's outcome, while shown
    GraphicsSettings graphics; // experimental: the renderer drawing now
    bool renderer_choice = true; // openRTS's renderer can be chosen (not on OpenGL)
    MenuScreen screen;
    audio::AudioEngine* sound = nullptr; // null: the game runs without sound
    MenuEnvironment environment;
    bool benchmark = false; // a benchmark runs: the exit page only stops it
};

// What the player asked for this frame.
struct GameMenuResult {
    bool graphics = false; // frame.graphics changed: apply and remember
    bool screen = false;   // frame.screen changed
    bool environment = false; // frame.environment changed
    std::optional<BrakeSettings> brakes; // for the driven train (remembered already)
    std::string save;      // a name to save as
    std::optional<std::filesystem::path> load;
    bool track_control = false; // open it (the menu closed)
    bool desks = false;         // the control desks' window (the menu closed)
    bool panel = false;         // the old panel (the menu closed)
    bool train_panel = false;   // the old panel on its Train tab (the menu closed)
    bool tape = false;          // the Exit page's tape (ViewerScene::tape_row)
    enum class Exit : std::uint8_t { none, to_menu, save_and_menu, quit } exit = Exit::none;
};

// Opens the menu at its tiles.
void open_game_menu(GameMenuState& state);
// Esc in it: a page goes back to the tiles, the tiles close it.
void game_menu_escape(GameMenuState& state);

// The menu while open; nothing when closed (but the frame it closes in).
GameMenuResult draw_game_menu(GameMenuState& state, const ViewerScene& scene, GameMenuFrame& frame);

// Single player: the world stands while the menu is open (remembered as
// menu_pauses, on unless turned off). A network game never stands.
[[nodiscard]] bool menu_pauses();
void set_menu_pauses(bool on);

// --capture-game-menu <page>: the menu open at that page for a capture.
[[nodiscard]] std::optional<GameMenuPage> parse_game_menu_page(std::string_view name);
[[nodiscard]] std::optional<GameMenuPage>& capture_game_menu();

} // namespace openrts::viewer
