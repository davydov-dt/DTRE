// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_WGPU
#include <cstdint>
#include <array>
#include <optional>
#include <vector>
#include <utility>

#include <openrts/renderer/webgpu_context.hpp>

#include "debug_view.hpp"
#include "viewer_scene.hpp"
#include "window_mode.hpp"

namespace openrts::viewer {

// Opens a window and runs the interactive loop for `scene` until the window is
// closed. Returns the process exit code.
struct WindowOptions {
    renderer::ShadingPath shading = renderer::ShadingPath::rts_compatible;
    // --experimental-auto: the new renderer as the default the player never
    // changed (graphics_settings.hpp, renderer_chosen()): on graphics built
    // into the processor the game draws as RTS instead, and says so.
    bool shading_auto = false;
    // --effects shadows,clusters,ao,aerial | none: the experimental path's
    // effects for this run, instead of the panel's remembered ones.
    std::optional<std::string> effects;
    // --effects-later <s> <list>: that list in place of the effects <s> s
    // after the loop starts (a switch's cost measured, --frame-log).
    std::optional<std::pair<double, std::string>> effects_later;
    // --experimental-later <s>: the experimental path chosen <s> s after the
    // loop starts, as F10 would (its models made again, a check).
    std::optional<double> experimental_later;
    // --light-range <m>: the experimental path's light range for this run (0: as RTS).
    std::optional<float> light_range;
    // --headlight-reach <factor>: the trains' headlights' reach for this run (1: as RTS).
    std::optional<float> headlight_reach;
    // --lamps-daylight <0..1>: the lamps' strength in full daylight for this run.
    std::optional<float> lamps_daylight;
    // --ground-bounce <0..0.5>: the ground's reflectance for this run.
    std::optional<float> ground_bounce;
    // The sky's light tuned for one run (SceneEffectSettings::sky_light_*):
    // --sky-light-strength, --sky-reflections, --sky-reflections-indoors,
    // --sky-light-tunnel.
    std::optional<float> sky_light_strength, sky_reflections, sky_reflections_indoors, sky_light_tunnel;
    // Auto exposure for one run (--auto-exposure on|off, --auto-exposure-strength).
    std::optional<bool> auto_exposure;
    // A part of the models' material as the colour (--material-view, PBR stage 4).
    std::optional<int> material_view;
    std::optional<float> auto_exposure_strength;
    // --lamp-shadows <0..8>: lamps throwing shadows for this run.
    std::optional<int> lamp_shadows;
    // --shadow-settings distance,size,cascades,softness: this run's shadows.
    std::optional<std::string> shadow_settings;
    // --parallel-recording on|off: this run's choice.
    std::optional<bool> parallel_recording;
    // --paused: the world starts paused (Pause resumes it): nothing moves,
    // not even a flashing signal, so once the scene has loaded (a big
    // station: some 45 s) captures repeat pixel for pixel.
    bool start_paused = false;
    // --multi-draw on|off: this run's multi-draw indirect (the remembered
    // "multi_draw" otherwise, on by default).
    std::optional<bool> multi_draw;
    // --shadow-cache on|off: this run's far-cascade caching.
    std::optional<bool> shadow_cache;
    std::optional<bool> parallax; // --parallax on|off: the height maps' relief
    std::optional<int> compress_textures; // --compress-textures off|memory|on (renderer/bc7.hpp: 0, 1, 2)
    std::optional<int> texture_size;      // --texture-size full|1024|512|256 (GraphicsSettings::texture_size: 0..3)
    // --save-game-after <s> <name>: save the game once, that long after the
    // loading ended (scripted checks of the saved games).
    std::optional<std::pair<double, std::string>> save_game_after;
    // --save-view-after <s> (automated runs): a debug view saved once (as
    // Ctrl+F6), s seconds after the world loaded.
    std::optional<double> save_view_after;
    // --cab-shadows on|off: this run's shadow map around the cab.
    std::optional<bool> cab_shadows;
    std::int32_t time_of_day = 12 * 3600; // seconds
    float time_speed = 1.0f;
    renderer::rts::Season season = renderer::rts::Season::summer;
    renderer::rts::Weather weather = renderer::rts::Weather::clear;
    bool storm = false; // --weather storm: a thunderstorm (the weather rain)
    // --snow-eddies: snow in the wind's eddies this run (renderer::snow_eddies), not remembered.
    bool snow_eddies = false;
    // --snow-volume: the wind round the trains and shelters, the drifting
    // snow, the wheels' snow carried this run (renderer::snow_wind_volume,
    // the eddies with it), not remembered.
    bool snow_volume = false;
    // --wind <m/s>: the wind near the ground this run (renderer::wind_override; < 0 the weather's).
    float wind = -1.0f;
    bool vsync = true;
    // The FPS limit: 30..500 frames per second, 0 none (--fps-limit; else
    // the remembered "fps_limit", the start menu's and the panel's setting).
    int fps_limit = 0;
    // --fps-background: no 30 frames/s cap in the background (benchmarks run
    // beside other windows; a capped GPU clocks down and its times grow).
    bool fps_background = false;
    // --shadow-cache-check: the sun's shadow cache compared with the cascades
    // drawn whole every frame, the differing texels printed (SceneEffects).
    bool shadow_cache_check = false;
    // --fly-test <m/s> [deg/s]: the free camera flies on, turning (a check).
    float fly_speed = 0.0f;
    // --benchmark <scene> <file> (benchmark.hpp, docs/benchmark.md): once
    // the loading is over and a warm-up passed, the frames measured for the
    // scene's seconds, the result written to the file, the game closed.
    std::string benchmark_scene;
    std::string benchmark_file;
    // --benchmark-full: the full benchmark's parts in the one run (the RTS
    // renderer, then the new one at each preset), MSAA 4x and HDR for all;
    // nothing it switches is kept (viewer_state.hpp: freeze_remembered).
    bool benchmark_full = false;
    // --benchmark-ab: the A/B run on High (benchmark.hpp: ab_benchmark_plan),
    // each part one change from the baseline, frozen state as the full one;
    // MSAA 4x, its part without MSAA in a second start (MSAA is fixed when
    // the pipelines are made): --benchmark-ab-msaa, that part alone, added
    // to the result's file.
    bool benchmark_ab = false;
    bool benchmark_ab_msaa = false;
    // --benchmark-ab-study: the A/B run's study of the cut-outs instead
    // (benchmark.hpp: ab_study_plan; no second start), the fragments
    // counted; --benchmark-ab-height <lines>: every part drawn at that
    // height (the size parts at their own).
    bool benchmark_ab_study = false;
    int benchmark_ab_height = 0;
    // --benchmark-seconds <s>: each measure's seconds instead of the scene's
    // (the full benchmark's 40): short runs for checks.
    int benchmark_seconds = 0;
    // --vr: the frames in a headset through OpenXR, seated in the cab
    // (docs/vr.md; openRTS's wgpu-native, on Vulkan).
    bool vr = false;
    // --vr-scale: the eyes' resolution over the headset's recommended one.
    float vr_scale = 1.5f;
    // --vr-fake [WxH]: VR with a headset of openRTS's own, no OpenXR (eyes
    // of WxH, by default a Quest 3's recommended size times --vr-scale):
    // the VR path checked without a headset; captures too.
    bool vr_fake = false;
    std::uint32_t vr_fake_width = 0, vr_fake_height = 0;
    float fly_turn = 0.0f;
    // The window: in a window, borderless or full screen (--window-mode;
    // else the remembered "window_mode"; window_mode.hpp). A capture and the
    // start menu are always a window.
    std::optional<WindowMode> window_mode;
    bool batching = true;
    // Samples wanted (--msaa 1|2|4|8; what the device takes:
    // renderer::supported_sample_count); 4 as RTS's "4x MSAA +Alpha".
    std::uint32_t msaa = 4;
    bool sound = true;
    // --sound-offline: the sounds run without a device, nothing is heard
    // (automated checks with OPENRTS_SOUND_TRACE).
    bool sound_offline = false;
    float sound_volume = 0.5f; // master volume, 0..1
    // What is open (root, mode, content), recorded in saved debug views.
    DebugView identity;
    // Camera to restore after the scene is attached (--view).
    std::optional<DebugView> view;
    // A menu (openrts_game): the scene draws the whole interface, no viewer panel.
    bool menu = false;
    // --editor: the map editor round the game (docs/editor.md, stage 1): its
    // docked windows, the game's picture in a panel, the Edit and Play tabs.
    bool editor = false;
    // --mcp-port, --mcp-token: the editor's MCP server on for this run at
    // this port (with this token), its settings not changed (scripts, tests).
    std::uint16_t editor_mcp_port = 0;
    std::string editor_mcp_token;
    // --project: the editor's project opened at start.
    std::filesystem::path editor_project;
    std::string editor_play; // --editor-play: Play once the route is loaded (editor::Options::play)
    bool editor_consist = false; // --editor-consist: the consist editor in front from the start
    // --editor-fps: the editor's windows at most this many frames a second
    // (0: the screen's refresh rate); the game's picture keeps fps_limit.
    int editor_fps = 0;
    // The key the window's size and place are remembered under (empty: the
    // menu's or the game's).
    std::string placement_key;
    // The Discord profile (discord_status.hpp); off with --no-discord, and
    // never for a capture.
    bool discord = true;
    // HDR frame with a tone curve (AgX in the experimental path), --hdr.
    bool hdr = false;
    // --hdr-encoding linear|gamma: the experimental HDR frame's encoding
    // (renderer::linear_hdr(); linear by default).
    std::optional<bool> hdr_linear;
    // --hdr-output: to an HDR display (renderer/hdr_output.hpp; with --hdr,
    // DirectX 12); --hdr-paper-white / --hdr-peak nits.
    bool hdr_output = false;
    std::optional<float> hdr_paper_white, hdr_peak;
    // --pbr on|off: the experimental path's physically based light
    // (renderer::pbr_shading(); the remembered choice otherwise).
    std::optional<bool> pbr;
    // --sky-light on|off: the sky's light from its probe (PBR stage 2,
    // renderer::sky_light_from_probe(); on by default).
    std::optional<bool> sky_light;
    // --native-sky on|off: openRTS's sky or RTS's dome for this run (else
    // the remembered choice).
    std::optional<bool> native_sky;
    // --cloud-cover <0..100>: the native sky's cover for this run (%), not the
    // weather's, the setting kept as it was.
    std::optional<float> cloud_cover;
    // --capture-switch-path: with --capture, the rendering path switched at
    // a third of capture_at and back at two thirds (a check that nothing of
    // the other path's frames is left).
    bool capture_switch_path = false;
    // --backend auto|vulkan|dx12|opengl: this run's graphics API, instead of
    // the remembered one (viewer_state.ini `backend`).
    std::optional<renderer::GraphicsBackend> backend;
    // --reshade-depth on|off: keep the depth for ReShade this run (else remembered).
    std::optional<bool> reshade_depth;
    std::string title = "openRTS shape viewer";
    // A frame to a file and exit (--capture <file.ppm>): the window off the
    // screen, without focus and panels, the frame taken `capture_at` seconds
    // after the start; the camera, when given, at eye and target in car
    // `capture_car`'s shape space (x right, y up, z forward).
    std::string capture_path;
    float capture_at = 10.0f;
    // --capture-series <count>: so many frames in a row from capture_at on,
    // each to the path with -000, -001... before its extension (the last
    // with the reports); for what changes from frame to frame.
    std::uint32_t capture_series = 0;
    std::optional<std::array<float, 6>> capture_camera;
    // --capture-turn <degrees>: the view that far round for the 0.4 s
    // before capture_at, then back at once (a check: what a fast turn
    // leaves on the screen, the light by rays' frames).
    float capture_turn = 0.0f;
    std::size_t capture_car = 0;
    // Cab switches set before the capture (--capture-switch <id> <state>,
    // repeatable): from half of capture_at on, half a second apart and in
    // order, so the DLL has the time to act.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> capture_switches;
    // Cab switches at their own times, seconds after the capture's start
    // (--capture-switch-at <s> <id> <state>, repeatable): a brake handle
    // held in a position for a while, then moved on.
    struct TimedSwitch {
        double at = 0.0;
        std::uint32_t id = 0, state = 0;
    };
    std::vector<TimedSwitch> capture_timed_switches;
    // --capture-air: every second the driven train's air (each engine's
    // pipe, УР, cylinder, ЭПТ), for checks of the brakes in the window.
    bool capture_air = false;
    // The engineer in the cab's seat for the capture (--capture-cab), at
    // half of capture_at with the switches.
    bool capture_cab = false;
    // The car menu for the capture (--capture-menu <item>): opened at half of
    // capture_at with the camera where --capture-camera puts it, item
    // `capture_menu` picked a moment later (0: none); the capture prints it.
    // More --capture-menu items: the menu is opened again for each, one
    // after another before the capture (an uncoupling, then a coupling).
    std::optional<int> capture_menu;
    std::vector<int> capture_menu_more;
    // --capture-inspect: at 0.5 of capture_at the inspector (F12) opens and
    // a click at the picture's middle chooses what is there; the capture
    // prints the inspector's choice.
    bool capture_inspect = false;
    // --capture-uncouple <index>: at 0.6 of capture_at the driven train is
    // uncoupled before car `index` (from 0), as the Train window's button does.
    std::optional<std::size_t> capture_uncouple;
    // --capture-couple front|rear: at 0.6 of capture_at the driven train is
    // coupled at that end to the train standing there (the car menu's "Couple").
    std::optional<bool> capture_couple;
    // --capture-drive <index>: at 0.8 of capture_at train `index` (in the
    // trains' order, from 0) becomes the driven one, as the Train window's
    // "drive" does.
    std::optional<std::size_t> capture_drive;
    // --shape-frame <frame>: the shape mode's animation frame at the start.
    float shape_frame = 0.0f;
    // --capture-board <index> (repeatable): from 0.3 of capture_at, one
    // after another, the engineer stands on the ground at a cab door of car
    // `index` (from 0) of the driven train, then Enter (to that cab, its door
    // opened) and Ctrl+Enter (up the steps) are pressed; each takes 0.6 of
    // capture_at shared out.
    std::vector<std::size_t> capture_board;
    // --capture-hand-switch: at 0.3 of capture_at the engineer stands on the
    // ground beside the hand switch nearest to the driven train; at 0.45 its
    // branch and the prompt go to the log, at 0.5 Enter is pressed, at 0.7
    // the branch goes to the log again.
    bool capture_hand_switch = false;
    // --capture-screen-click <display>:<object>: 10 s before the capture, a
    // click on that object of that display's screen in the driven cab.
    std::optional<std::pair<std::uint32_t, std::size_t>> capture_screen_click;
    // --capture-display-click <display>:<x>:<y>: 10 s before the capture, a
    // click at (x, y) (its pixels) on that train display of the driven cab
    // (docs/train-displays.md), through its document as the mouse's.
    struct DisplayClick {
        std::string display;
        float x = 0.0f, y = 0.0f;
    };
    std::optional<DisplayClick> capture_display_click;
    // --watch-displays: the trains' displays read anew when their files
    // change (their documents, styles, scripts, the shapes' .openrts).
    bool watch_displays = false;
    // --capture-passage <index>: at 0.3 of capture_at the engineer stands in
    // the cab or salon of car `index` (from 0) of the driven train, at its
    // passage door to the next car, the door opened (the next car's room
    // seen through it); from 0.6 to 0.75 he walks on through it.
    std::optional<std::size_t> capture_passage;
    // --capture-ok: a scenario's messages closed as they come (their OK).
    bool capture_ok = false;
    // --capture-report: from 0.5 of capture_at, every 2 s, the first item
    // of the scenario's report menu (F8) picked, each menu once.
    bool capture_report = false;
    // --capture-tape: at 0.2 of capture_at the tape starts (Ctrl+Num5) and
    // its window opens (Ctrl+F9); it rolls until the capture ends, when the
    // window's tape is printed.
    bool capture_tape = false;
    std::optional<std::size_t> capture_air_inspector; // --capture-air-inspector <car, from 1>
    bool capture_scripts = false; // --capture-scripts: the "Scripts (mods)" window open (with the panels)
    bool capture_profile = false; // the profile strip (Ctrl+F4) on at 0.2 of capture_at
    // --frame-log <file>: a CSV line a frame (its time, the CPU stages, the
    // GPU's frame when measured, the lamps), for finding stutters.
    std::string frame_log;
    bool capture_ui = false;      // the panels in the capture too (they are left out otherwise)
    // --capture-boarding: at 0.4 of capture_at the boarding key (Ctrl+Num7)
    // at a scenario's stop; the timetable is printed when the capture ends.
    bool capture_boarding = false;
    // --capture-minimise: the window minimised from 0.3 to 0.7 of capture_at;
    // meanwhile, once a second, the clock, the frames and the sound's voices
    // go to the log (the world and its sound run on in the background).
    bool capture_minimise = false;
    // --capture-size <w>x<h>: a capture's window at this size, not 1280 x 720
    // (a check at the player's screen's; the window is off the screen).
    std::optional<std::pair<int, int>> capture_size;
};

[[nodiscard]] int run_window_viewer(ViewerScene& scene, const WindowOptions& options);

// The map editor asked to start again on its project's built route
// (editor::Commands::restart_route): taken once run_window_viewer returned.
struct EditorRestart {
    std::string route;
    std::string project; // the project's folder, UTF-8
    std::string play;    // --editor-play: Play from there once loaded ("" none)
};
[[nodiscard]] std::optional<EditorRestart> take_editor_restart();
// The A/B run's first start done (its parts written): the part without
// MSAA wanted now, in a second start (main.cpp starts it and waits).
[[nodiscard]] bool take_benchmark_msaa_part();

} // namespace openrts::viewer
#endif
