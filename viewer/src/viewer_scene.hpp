// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_WGPU
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>
#include <string_view>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <webgpu/webgpu.h>

#include <openrts/audio/audio_engine.hpp>
#include <openrts/core/vfs.hpp>
#include "brake_settings_ui.hpp"
#include <openrts/editor/unsaved.hpp>
#include <openrts/formats/activity.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/mods/objects.hpp>
#include <openrts/mods/world_data.hpp>
#include <openrts/net/connection.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/renderer/rts_sky.hpp>
#include <openrts/renderer/ground_mist.hpp>
#include <openrts/renderer/lamp_air.hpp>
#include <openrts/renderer/light_shafts.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include <openrts/renderer/side_mirrors.hpp>

#include "key_repeat.hpp"

#include "camera.hpp"

namespace openrts::editor {
struct SignalsShown;
class UndoStack;
struct TerrainUpdate;
struct PlayStart;
}

namespace openrts::assets {
class RouteContent;
}

namespace openrts::viewer {

struct FrameView {
    glm::vec3 eye{};
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    // The projection without the temporal AA's jitter (labels on the screen,
    // the mouse's picking); none: `projection` has none.
    std::optional<glm::mat4> steady_projection;
    float vertical_fov = 0.0f;
    float view_zoom = 1.0f; // ViewerCamera::view_zoom (Ctrl and the wheel)
    float aspect = 1.0f;
    float viewport_height = 720.0f; // pixels
    float viewport_width = 1280.0f;  // pixels
    // The experimental path's effects (SceneEffects::bind_group) for the
    // terrain; the distance within which shadow casters out of view are
    // wanted (0: none).
    WGPUBindGroup effects = nullptr;
    float shadow_range = 0.0f;
    // The rain's shelters drawn from above this frame: the still casters
    // within this distance (SceneEffects::cover_range; 0: not drawn).
    float cover_range = 0.0f;
    // Workers the scene may spread its culling over (nullptr: none).
    renderer::TaskPool* pool = nullptr;
};

// GPU objects a scene may create resources with.
struct SceneGpu {
    WGPUDevice device = nullptr;
    WGPUTextureFormat target_format = WGPUTextureFormat_Undefined;
    renderer::ModelRenderer& models;
    // Sound output, or nullptr when sound is off or no device is available.
    audio::AudioEngine* audio = nullptr;
};

// RTS's (rts1.exe 0x403B0C): the game's time at most so many times as fast.
inline constexpr int game_pace_limit = 48;

// World clock driven by the viewer.
struct SceneClock {
    std::int32_t time_of_day = 12 * 3600; // seconds
    double time_of_day_exact = 12 * 3600.0; // the same with its fraction (the sky)
    float elapsed = 0.0f;                  // frame time in seconds
    float time_speed = 1.0f;               // the clock's speed (0: time stopped; elapsed still runs)
    int pace = 1;                          // the whole game so many times as fast (Ctrl++, game_pace_limit at most)
    renderer::rts::Season season = renderer::rts::Season::summer;
    renderer::rts::Weather weather = renderer::rts::Weather::clear;
    // A thunderstorm (openRTS's own, with the weather rain): lightning
    // (lightning.hpp), the clouds lower and darker, heavier rain.
    bool storm = false;
    // The window is in the background (frame_limiter.hpp: at most 30
    // frames/s): the streaming makes up for the fewer frames.
    bool background = false;
};

// A service label drawn over the 3D view at a point of the scene (junction
// ids, signal heads); text may have several lines.
struct WorldLabel {
    glm::vec3 position{};
    std::string text;
    std::uint32_t colour = 0xffffffffu; // 0xAABBGGRR (ImGui)
    // Hidden when the scene in front covers it (read from the depth buffer a
    // frame late); off for captions on the very surface they name.
    bool occludable = true;
    // Who the label is, for the late occlusion answer; 0: its text and place
    // (a label riding a moving train needs a key of its own).
    std::size_t key{};
    // A hint near the engineer (a cab control, a door): the F4-style plate.
    bool hint = false;
};

// A line between two points of the scene, `thickness` pixels wide, e.g. a
// signal to its track; drawn in the scene pass, hidden behind what is in front.
struct WorldLine {
    glm::vec3 a{};
    glm::vec3 b{};
    std::uint32_t colour = 0xffffffffu; // 0xAABBGGRR (ImGui)
    float thickness = 2.0f;
};

// Keys the scene reacts to this frame (edges are "pressed this frame").

// A world object the scene draws: its world file's tile and UiD.
struct EditorObjectId {
    std::int32_t tile_x{};
    std::int32_t tile_z{};
    std::uint32_t uid{};
};

// A chosen object's frame (the map editor's, 3.1): a world object's box by
// its model, else a small cross at its place.
struct EditorMark {
    std::int32_t tile_x{};
    std::int32_t tile_z{};
    std::uint32_t uid{}; // 0: not a world object
    formats::RoutePosition place;
    glm::quat rotation = glm::identity<glm::quat>();
    glm::vec3 scale{1.0f};
    bool active = false;
    // editor::ObjectMark's: one box round the `within` ones after it.
    bool whole = false;
    bool within = false;
    bool open = false;
};

struct SceneInput {
    // The eye the train's lights are seen from (--capture-camera, whose
    // camera is set after the scene drives its own); otherwise the camera's.
    std::optional<glm::vec3> light_eye;
    // The lamps' strength by day the last frame drew them with
    // (SceneEffects stats): the drops and flakes in their beams the same.
    float lamp_strength = 1.0f;
    // The new renderer: the signals' lenses light the track
    // (SceneEffectSettings::signal_lamps), and the sky's and the sun's light
    // on it (SceneEffectStats::light): by day they light nothing.
    bool signal_lamps = false;
    float light_on_ground = 0.0f;
    // The new renderer: the signals' lamps warm up and cool down
    // (SceneEffectSettings::gradual_signals).
    bool gradual_signals = false;
    bool step_up = false;        // Up arrow held (shape scenes: animation frames)
    bool step_down = false;      // Down arrow held
    bool toggle_follow = false;  // V
    bool toggle_track = false;   // T
    bool toggle_labels = false;  // L: junction and signal labels
    bool car_menu = false;       // Num3 / `: the car menu at a coupling or bogie, or a pickup (edge)
    bool car_menu_unload = false; // with Ctrl (Alt+` in openRTS's keys): a pickup's unloading (RTS Ctrl+Num3)
    bool walk_collision = false; // Num/ / Shift+=: on foot, collide with the world's objects or not (edge)
    bool object_bounds = false;  // Ctrl+Num* (RTS's): the objects' bounds and the pickups' loading zones shown or not (edge)
    bool flashlight = false;     // Num2 / Shift+`: RTS's flashlight on or off (edge)
    int faster = 0;              // Ctrl++ / Ctrl+-: the game's time so many steps faster, or slower (the viewer's)
    bool clock = false;          // Num4 / Shift+-: the world's time on the screen or not (edge; the viewer's)
    bool tape = false;           // Ctrl+Num5 / Ctrl+`: the tape on or off (edge)
    bool tape_which = false;     // Num5: which locomotive the tape records (edge)
    bool cassette = false;       // Ctrl+R: insert or extract the cassette (edge)
    bool board = false;          // Ctrl+Num7 / Ctrl+=: start the boarding at a scenario's stop (edge)
    bool inspector = false;      // F12: the inspector open or shut (edge)
    // Train driving (edges).
    bool throttle_up = false;      // Home
    bool throttle_down = false;    // End
    bool reverser_forward = false; // Page Up
    bool reverser_back = false;    // Page Down
    bool brake_more = false;       // ]
    bool brake_less = false;       // [
    bool brake_less_held = false;  // [ held (brake valve position I)
    bool independent_more = false; // .
    bool independent_less = false; // ,
    bool toggle_ep = false;        // K: ЭПТ on/off
    // A train without a DLL (openRTS's default logic; a DLL's cab has its own keys).
    bool horn = false;             // Space held
    bool sander = false;           // X held
    bool bell = false;             // B: the bell (whistle) on / off
    bool pantographs = false;      // P: pantographs down / up again
    bool doors_left = false;       // Y: the left doors open / shut
    bool doors_right = false;      // U: the right doors open / shut
    bool toggle_track_control = false; // Ctrl+Alt+F7 (RTS): the Track control window
    bool place_names = false;     // F7 (RTS): platform and siding names along the track
    // RTS's information keys (docs/reverse/dispatcher.md).
    bool car_info = false;        // F5: a page of the train's cars; again: the next page
    bool car_info_shift = false;  // Shift held with F5: the train as a whole
    bool limits_panel = false;    // Ctrl+F5: speed limits and the kilometre
    bool stations_panel = false;  // F6: the stations ahead
    bool drive_panel = false;     // F4: the driver's summary: moving or standing, speed and limit, pressures, the next signal and platform, the time
    bool profile_strip = false;   // Ctrl+F4: the track's profile at the top (openRTS)
    bool car_view = false;        // F3: orbit the train's first car, then its last, then back
    bool signal_names = false;    // Ctrl+F7: signal names near the camera
    bool activity_journal = false; // F11 (RTS): the scenario's messages
    bool savpe_timetable = false;  // Ctrl+F11 (openRTS): the САВПЭ's timetable while driving
    bool activity_menu = false;    // F8 (RTS): the scenario's menu (reports)
    bool tape_window = false;      // Ctrl+F9 (openRTS): the tape window open or shut
    // Ctrl+F (openRTS): from the engineer (in a cab, on foot) to the free
    // camera where his eyes are; again, back into the driving cab (edge).
    bool free_camera = false;
    // The game's window has the keyboard (focused, no text being typed):
    // the locomotives' DLLs read keys themselves (GetAsyncKeyState), and
    // without it they read none (the ЭР9П's horn on Space blew with the game
    // minimised, testers 2026-11-30).
    bool keyboard = true;
    // The Windows virtual-key codes the gamepad holds (gamepad.hpp): the
    // DLLs' GetAsyncKeyState sees them down as the keyboard's.
    std::vector<std::uint8_t> pad_keys;
    // The engineer on foot (engineer.hpp), with the cab keys or without.
    bool walk_forward = false, walk_back = false, walk_left = false, walk_right = false; // arrows held
    bool walk_run = false;             // Shift held
    bool walk_slow = false;            // End held
    bool walk_crouch = false;          // C held, on foot
    bool engineer_action = false;      // Enter
    bool engineer_action_ctrl = false; // Ctrl held with that Enter
    bool cab_labels = false;           // Alt held: the captions of the cab's controls
    bool cab_window = false;           // Num0: the chair's window
    bool head_out = false;             // Num1: the head out of it
    // The mouse over the 3-D view (not over a panel, not turning the view):
    // where it points (normalised device coordinates), a left click, the wheel.
    bool pointer = false;
    float pointer_x{}, pointer_y{};
    bool click = false;
    bool release = false;              // the left button let go (a held cab button returns)
    bool held = false;                 // the left button is down (a cab control is dragged)
    float cursor_x{}, cursor_y{};      // the cursor in window pixels (y down)
    bool click_shift = false;
    bool click_ctrl = false; // Ctrl held with the click (placements: one more train)
    float scroll{};
    std::vector<KeyEvent> keys;   // every key press and release this frame (not repeats)
    // The map editor (--editor, docs/editor.md). `editor`: its windows
    // docked, the inspector always open. `editor_edit`: its Edit tab shown,
    // the camera given to update() the editor's (it streams the world), the
    // game's HUD hidden; the trains then drive `game_camera`, the Play
    // tab's. `editor_pick`: a click in the world chooses (the Select tool).
    // `editor_focus`: F, the camera to the chosen object. The helper lines
    // of its "Show" menu: the grid, the tiles' borders, the chosen object's box.
    bool editor = false;
    bool editor_edit = false;
    bool editor_pick = false;
    bool editor_focus = false;
    bool editor_deselect = false; // Esc in Edit: nothing chosen
    ViewerCamera* game_camera = nullptr;
    ViewerCamera* edit_camera = nullptr; // the Play tab shown: the Edit tab's (its Map draws both)
    bool editor_grid = false;
    bool editor_tile_borders = false;
    bool editor_selection = true;
    // The Edit bar's tool for the chosen lamp's gizmo: 1 Move, 0 Rotate,
    // -1 none; its World/Local.
    int editor_lamp_gizmo = -1;
    bool editor_world_axes = true;
    // The editor's live world (docs/editor.md 3.1): its own Hierarchy and
    // Inspector (the inspector's tree off, its properties the Model window
    // of `editor_active_object`), the chosen objects' frames.
    bool editor_objects = false;
    std::optional<std::tuple<std::int32_t, std::int32_t, std::uint32_t>> editor_active_object;
    // Its undo stack (the inspector's lamps' steps on it too); none without
    // a project.
    editor::UndoStack* editor_undo = nullptr;
    std::vector<EditorMark> editor_marks;
    // The Hierarchy's and the Inspector's places the editor shows a car in
    // itself (docs/car-editor.md): the inspector draws nothing there.
    bool editor_tree = false, editor_properties = false;
};

// Lighting and background colour the scene wants for the current frame.
struct SceneEnvironment {
    renderer::ModelLighting lighting{
        .sun_diffuse = glm::vec4{1.0f},
        .sun_ambient = glm::vec4{0.5f, 0.5f, 0.5f, 1.0f},
        .sun_direction = renderer::rts_sun_direction(135.0f, 45.0f),
    };
    // Mid grey, so that black (missing-texture) materials stay visible.
    glm::vec4 clear_colour{0.35f, 0.35f, 0.35f, 1.0f};
    bool time_of_day_applies = false;
    renderer::CloudShadow cloud_shadow; // openRTS's clouds on the ground (none: map null)
    // The sky's probe (SkyRenderer::reflection_probe; null until drawn): the
    // sky's light is made from it (renderer::SkyLight, PBR stage 2).
    WGPUTextureView sky_probe = nullptr;
    // How open the sky is round the eye (1 .. 0 deep in a tunnel; SkyLightView::openness).
    float sky_openness = 1.0f;
};

// The start's loading screen: shown until the world around the camera and
// the train (its cab, for a start in it) are loaded.
struct SceneLoading {
    bool done = true;
    // No time passes meanwhile (a start in the cab: the locomotive's DLLs
    // run from the moment the cab is shown, not while it loads).
    bool hold_time = false;
    float progress = 1.0f;  // 0..1, never going back
    const char* stage = ""; // English, for tr()
    std::string title;      // the route and the train
    std::string picture;    // the route's load.ace (its virtual path), as RTS shows it; "" none
};

// What the player's Discord profile says the game is doing
// (platform::DiscordPresence): two lines, in the game's language.
struct BrakeSettings;
class GameModWorld; // game_mods_world.hpp
class TrainDisplays; // train_displays.hpp

struct ScenePresence {
    std::string details; // what the player does ("Ведёт VL80s-606")
    std::string state;   // where ("Маршрут Lviv")
    // A network game others may join from Discord (the server allows it):
    // its party and the secret the one who joins gets ("openrts1 host:port").
    std::string party_id;
    int party_size = 0;
    int party_max = 0;
    std::string join_secret;
    bool operator==(const ScenePresence&) const = default;
};

// What the viewer shows. A scene is loaded on the CPU first so that content
// errors are reported before any window or GPU device is created.
class ViewerScene {
public:
    virtual ~ViewerScene() = default;

    [[nodiscard]] virtual std::string_view title() const = 0;
    // Creates GPU resources and positions the camera. Returns an error message
    // on failure, empty on success.
    [[nodiscard]] virtual std::string attach(const SceneGpu& gpu, ViewerCamera& camera) = 0;
    // Releases GPU resources; called before the renderer and device go away.
    virtual void detach() = 0;
    virtual void update(renderer::ModelRenderer& renderer, ViewerCamera& camera, const SceneClock& clock,
                        const SceneInput& input) = 0;
    [[nodiscard]] virtual SceneEnvironment environment() const { return {}; }
    // Draws behind everything else (sky); called before the models are rendered.
    virtual void draw_background(WGPURenderPassEncoder, const FrameView&) {}
    // In the main pass after the solid models and the cut-outs' depth, before
    // what writes none (ModelRenderer::render, `after_solids`): the ground.
    virtual void draw_after_solids(WGPURenderPassEncoder, const FrameView&) {}
    virtual void submit(renderer::ModelRenderer& renderer, const FrameView& frame) = 0;
    // The trains' side mirrors (renderer/side_mirrors.hpp): shown as mirrors
    // or not (the setting); those within `distance` of the eye, where they
    // are this frame. submit_mirror() gives the models seen in mirror `id`,
    // draw_mirror() draws the scene into its image: both before the frame's
    // own submit(), in a submission of their own, and nothing the frame keeps
    // or steps is touched by them.
    virtual void show_side_mirrors(bool) {}
    [[nodiscard]] virtual std::vector<renderer::MirrorGlass> side_mirrors(const glm::vec3& /*eye*/, float /*distance*/) { return {}; }
    virtual void submit_mirror(renderer::ModelRenderer&, const FrameView&, std::uint64_t /*id*/, float /*draw_distance*/) {}
    virtual void draw_mirror(WGPURenderPassEncoder, renderer::ModelRenderer&, const FrameView&) {}
    // Draws after the models (debug overlays such as the track network).
    virtual void draw_foreground(WGPURenderPassEncoder, const FrameView&) {}
    // In the main pass after the opaque models, before the translucent ones
    // (glass): helpers that show through glass but hide behind solid models.
    virtual void draw_before_translucent(WGPURenderPassEncoder, const FrameView&) {}
    // Depth only, for the experimental path's shadow cascades and depth
    // pre-pass (SceneEffects): what the scene draws besides the models (the
    // terrain).
    virtual void draw_depth(WGPURenderPassEncoder, std::uint32_t /*slot*/, const glm::mat4& /*view_projection*/,
                            renderer::DepthPassKind /*kind*/) {}
    // Called once before the depth passes, which may run on several threads.
    virtual void prepare_depth() {}
    // After prepare_depth(), on this thread: the snow's shelters drawn from
    // above when due (renderer::snow_wind_volume): `draw` puts the still
    // world's depth into the pass (ModelRenderer::cover_slot, a shadow pass).
    virtual void draw_cover(WGPUCommandEncoder, const std::function<void(WGPURenderPassEncoder, const glm::mat4&)>& /*draw*/) {}
    // Outside any pass, just before the main pass begins (after the
    // experimental path's depth passes): what the main pass reads.
    virtual void before_main_pass(WGPUCommandEncoder, const FrameView&) {}
    // After the translucent models (glass), before the cab: where RTS draws
    // its lights (0x408574's light loop between object passes 2 and 3).
    virtual void draw_after_translucent(WGPURenderPassEncoder, const FrameView&) {}
    // The lights into the bloom's source (renderer::BloomRenderer::begin_sources:
    // one sample, HDR, depth-tested against the camera's pre-pass), after
    // the main pass.
    virtual void draw_bloom_sources(WGPURenderPassEncoder, const FrameView&) {}
    // Into the temporal AA's or DLSS's mask (R8, one sample, depth-tested
    // against the camera's pre-pass), after the main pass: what has no
    // motion of its own and should be taken from this frame over the history
    // (the rain and snow). true: something was drawn.
    virtual bool draw_reactive_mask(WGPURenderPassEncoder) { return false; }
    // DLAA this frame (its output the scene's size): the rain and snow are
    // left out of the main pass and drawn over its output by
    // draw_precipitation_late (one sample, the camera's pre-pass), which
    // DLSS's models smoothed away (testers 2026-11-30).
    virtual void set_precipitation_late(bool) {}
    virtual bool draw_precipitation_late(WGPURenderPassEncoder, const FrameView&) { return false; }
    // The same for the cab screens (КЛУБ, САУТ, МСУД ...) over DLAA's or the
    // temporal AA's output, without the jitter: their text was smeared
    // (testers 2026-12-02). Then into the frame the AA read, for its bloom
    // and light (`last`: this frame's last draw of them).
    virtual void set_screens_late(bool) {}
    virtual bool draw_screens_late(WGPURenderPassEncoder, const FrameView&, bool /*last*/ = true) { return false; }
    // Where the route is on the globe (the map editor's project, tied to
    // another place as it is edited): the sun's height, the mods' latitude.
    virtual void set_route_geo(const formats::RouteGeo&) {}
    // The occlusion queries the main pass is begun with (nullptr: none).
    [[nodiscard]] virtual WGPUQuerySet occlusion_query_set() const { return nullptr; }
    // After the main pass ended, before the encoder is finished; and after
    // the frame was submitted.
    virtual void after_main_pass(WGPUCommandEncoder) {}
    virtual void frame_submitted() {}
    // Route coordinates of the scene's local origin (route scenes only), for
    // saving and restoring debug views in absolute coordinates.
    [[nodiscard]] virtual std::optional<formats::RoutePosition> origin() const { return std::nullopt; }
    // Adds scene-specific lines to the debug overlay (ImGui builds only).
    virtual void draw_overlay(const ViewerCamera& camera) const = 0;
    // The scene takes the keyboard (a cab's own keys): the camera and the
    // default driving keys stay off.
    [[nodiscard]] virtual bool keyboard_captured() const { return false; }
    // Shows the route's map (Track control): the shell's Esc menu asks for it.
    virtual void open_track_map() {}
    // The engineer on his feet (standing in a cab, outside, on a car), not
    // in a chair: W A S D walk him (key_layout.hpp, wasd_walking).
    [[nodiscard]] virtual bool engineer_on_foot() const { return false; }
    // The window's close button or Alt+F4: true when the scene asks first
    // (the game's exit confirmation) and the window must stay open; false
    // closes it at once (the tools).
    virtual bool request_close() { return false; }
    // The photo mode (F1 in the game): the world stands still, the HUD is
    // hidden and the free camera still moves. The scene decides whether it
    // has one (the menu has none).
    [[nodiscard]] virtual bool photo_mode() const { return false; }
    virtual void toggle_photo_mode() {}
    // Where Ctrl+S puts a screenshot: <content root>/DTRE_SCREENSHOTS; empty
    // when the scene has no content root.
    [[nodiscard]] virtual std::filesystem::path screenshot_folder() const { return {}; }
    // The scene is done: its window closes (the start menu, updated, starts again).
    [[nodiscard]] virtual bool wants_close() const { return false; }
    // The program's exit code when the scene closed it (exit_codes.hpp).
    [[nodiscard]] virtual int close_code() const { return 0; }
    // Esc closes something of the scene's this frame (the car menu, a
    // placement in Track control): it does not show or hide the panels then.
    [[nodiscard]] virtual bool escape_taken() const { return false; }
    // The mouse wheel works the scene (the 3-D cab) instead of zooming.
    [[nodiscard]] virtual bool takes_scroll() const { return false; }
    // The eye back from a screen of the cab the wheel took it to, smoothly
    // (the * key: TME's CameraReset does the same).
    virtual void restore_screen_focus() {}
    // Switch `id` of the driven train's cab to `state` (--capture-switch).
    virtual void set_cab_switch(std::uint32_t, std::uint32_t) {}
    // Where it is now: State and SetState (the capture's report).
    [[nodiscard]] virtual std::optional<std::pair<std::uint32_t, std::uint32_t>> cab_switch_state(std::uint32_t) const { return std::nullopt; }
    // The driven train's air, a line (--capture-air).
    [[nodiscard]] virtual std::string air_report() const { return {}; }
    // What the world has around (water, forests, crossings, cars, rain,
    // smoke), a line for the capture's report.
    [[nodiscard]] virtual std::string world_report() const { return {}; }
    // A time of day the scene sets (an RTS server's clock), taken once.
    [[nodiscard]] virtual std::optional<double> take_time_of_day() { return std::nullopt; }
    // Seconds the trains ran in the last update beyond its frame's
    // (SceneClock::pace): the clock goes on by them too.
    [[nodiscard]] virtual double time_ahead() const { return 0.0; }
    // A scenario runs: Ctrl and +/- make the whole game faster, else they
    // wind the clock alone (as RTS).
    [[nodiscard]] virtual bool in_scenario() const { return false; }
    // Saved games (docs/saves.md): `name` written into saves_folder() (an
    // error, or empty); a file put back over this game (the same route and
    // scenario); the names there. Empty folder: this scene has no saves.
    [[nodiscard]] virtual std::filesystem::path saves_folder() const { return {}; }
    // A network game: no pause of one's own (the others run on; the
    // server's pause is everyone's).
    [[nodiscard]] virtual bool networked() const { return false; }
    // A network game's player with no train of his own (nothing of his to save).
    [[nodiscard]] virtual bool networked_without_train() const { return false; }
    // The driver's tape on the Esc menu's Exit page (tape_handin.hpp): what
    // is offered or how it goes; none: no tape, or a server that takes none.
    struct TapeRow {
        std::string label, note;
        bool window = false; // chosen, its window shows it: the menu closes
    };
    [[nodiscard]] virtual std::optional<TapeRow> tape_row() const { return std::nullopt; }
    virtual void tape_row_chosen() {}
    // The script mods' world in this scene (game_mods_world.hpp: its trains,
    // track, ground, weather); nullptr: none.
    [[nodiscard]] virtual GameModWorld* mod_world() { return nullptr; }
    // Single player: the script mods' say on a train about to be made
    // (trains.Spawning), given by the window before attach(): the first
    // train is made while the scene loads. Called with the scene's world,
    // whether this is a network game, and the train's draft.
    void set_train_spawning(std::function<void(GameModWorld*, bool, mods::TrainDraft&)> ask) { train_spawning_ = std::move(ask); }

protected:
    std::function<void(GameModWorld*, bool, mods::TrainDraft&)> train_spawning_;

public:
    // The script mods' documents (mod_ui.hpp): the trains' displays' RmlUi
    // they share (nullptr: none); a network game's mods' messages and
    // forms from the server since the last take, and ours to it.
    [[nodiscard]] virtual TrainDisplays* mod_displays() { return nullptr; }
    [[nodiscard]] virtual std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> take_mods_messages() { return {}; }
    virtual bool send_mods_message(std::uint32_t /*type*/, const std::vector<std::uint8_t>& /*body*/) { return false; }
    // The player's cab's keys (AssignKey) and what each works: the game's
    // keys a script mod's key gives way to (game_keys.hpp).
    [[nodiscard]] virtual std::vector<std::pair<std::string, std::string>> cab_keys() const { return {}; }
    // The script mods' world objects with a model this frame (stage 4,
    // mod_objects_view.hpp): drawn with the route's.
    virtual void set_mod_objects(std::vector<mods::DrawnObject> /*objects*/) {}
    // How those with bones are since it was last taken (ModObjectsView::take_news).
    [[nodiscard]] virtual std::vector<mods::AnimationNews> take_mod_animations() { return {}; }
    // Their lights this frame (stage 6, render.Light): with the scene's
    // further lights, after the train's.
    virtual void set_mod_lights(std::vector<mods::DrawnLight> /*lights*/) {}
    // The cars' nodes the script mods posed (car.Visual:Node), on the
    // cars' outsides.
    virtual void set_mod_cars(std::vector<mods::DrawnCar> /*cars*/) {}
    // A network game's clock pace and season as the server runs them (pace
    // 1 and no season from a server that does not say).
    struct ServerClock {
        float speed = 1.0f;
        std::optional<int> season;
    };
    [[nodiscard]] virtual std::optional<ServerClock> server_clock() const { return std::nullopt; }
    [[nodiscard]] virtual std::vector<std::string> saved_games() const { return {}; }
    [[nodiscard]] virtual std::string save_game(const std::string& /*name*/) { return "nothing to save"; }
    // The same into `file` (a debug view's own save, beside it).
    [[nodiscard]] virtual std::string save_game_file(const std::filesystem::path& /*file*/) { return "nothing to save"; }
    // The engineer inside the driven train's cab (seated or on foot there).
    [[nodiscard]] virtual bool viewing_cab() const { return false; }
    // `none_allowed` (the map editor's Stop): a save with no trains is put back too.
    [[nodiscard]] virtual std::string load_game(const std::filesystem::path& /*file*/, bool /*none_allowed*/ = false) {
        return "nothing to load into";
    }
    // A loaded game's clock, once: the window's clock takes it.
    struct SavedClock {
        double time_of_day{};
        int season{};
        int weather{};
        bool storm = false;
    };
    [[nodiscard]] virtual std::optional<SavedClock> take_saved_clock() { return std::nullopt; }
    // The game is paused from outside (a network server): no time passes.
    [[nodiscard]] virtual bool paused() const { return false; }
    // The shell's pause menu asks the window to lift its own Pause/F1 pause
    // as well, so resuming never leaves the world frozen by panel.paused.
    virtual bool take_resume_request() { return false; }
    // The map editor (docs/editor.md): the files the scene reads (its Assets
    // window; null: none), the inspector's chosen object ("": nothing).
    [[nodiscard]] virtual const core::Vfs* vfs() const { return nullptr; }
    // The same, shared (a worker thread reading it keeps it).
    [[nodiscard]] virtual std::shared_ptr<const core::Vfs> shared_vfs() const { return nullptr; }
    [[nodiscard]] virtual std::string editor_selection() const { return {}; }
    // The map editor's Map tab asked the Edit camera to a point (scene
    // coordinates, y the ground's): once, then nothing till asked again.
    [[nodiscard]] virtual std::optional<glm::vec3> take_editor_teleport() { return std::nullopt; }
    // The map editor's live world (docs/editor.md 3.1): the route's shared
    // content (its live tiles the editor's), the editor's changes to the
    // world's objects (the streamer moves, adds or removes them; generated
    // models built again), the objects drawn by index (a pick's owner - 1),
    // the ground's height under a point, the track nearest one (its point
    // and heading), a world object's model box (its own axes).
    [[nodiscard]] virtual std::shared_ptr<assets::RouteContent> editor_route_content() const { return nullptr; }
    virtual void apply_editor_changes(std::span<const renderer::StreamedChange>) {}
    // The map editor's ground (docs/editor.md 3.3): a tile it changed drawn
    // and stood on as it has it; `after_files` true: the tiles it holds
    // unsaved given again after the route's files were read again.
    virtual void apply_editor_terrain(const editor::TerrainUpdate&) {}
    // The Edit tab's picture: ground under the horizon where there is none
    // (openRTS's own sky draws it), not the haze's white.
    virtual void show_bare_ground(bool) {}
    // The route's terrain files changed since asked last (a build).
    [[nodiscard]] virtual bool take_terrain_files_changed() { return false; }
    [[nodiscard]] virtual std::vector<EditorObjectId> editor_object_ids() const { return {}; }
    [[nodiscard]] virtual std::optional<float> editor_ground(const glm::vec3& /*local*/) const { return std::nullopt; }
    [[nodiscard]] virtual std::optional<std::pair<glm::vec3, float>> editor_track_near(const glm::vec3& /*local*/, float /*metres*/) const {
        return std::nullopt;
    }
    // The lamps of the editor's signals in place of the game's (Bridge::show_signals).
    virtual void show_signals(std::shared_ptr<const editor::SignalsShown> /*signals*/) {}
    [[nodiscard]] virtual std::optional<std::pair<glm::vec3, glm::vec3>> editor_model_box(const EditorObjectId&) const { return std::nullopt; }
    // The consist editor's "Show on the track" (docs/consist-editor.md): the
    // .con at `file` put down as a standing, sleeping train on the track
    // nearest `near` (the scene's space), in place of the one shown before
    // and where that one stood; an empty path: taken off. `look`: where to
    // see it whole from its side (the eye, the point looked at), given when
    // it is first put down and when its length changed. "" done, else why not.
    [[nodiscard]] virtual std::string editor_show_consist(const std::filesystem::path& /*file*/, const glm::vec3& /*near*/,
                                                          std::optional<std::pair<glm::vec3, glm::vec3>>& /*look*/) {
        return "this scene has no track";
    }
    // Taken off, its place kept for the next editor_show_consist; where it
    // stands, as Play's start.
    virtual void editor_hide_consist() {}
    [[nodiscard]] virtual bool editor_consist_place(editor::PlayStart& /*start*/) { return false; }
    // That train's car under a point of the picture (0..1 from its top
    // left): its place in the train, how far along it from its front end
    // (0..1); `through`: whatever stands before it. And those outlined, the
    // active one the last.
    [[nodiscard]] virtual std::optional<std::pair<std::size_t, float>> editor_consist_car_at(float /*x*/, float /*y*/, bool /*through*/) const {
        return std::nullopt;
    }
    virtual void editor_mark_consist(const std::vector<std::size_t>& /*cars*/) {}
    // The map editor's Play (docs/editor.md stage 5, part 6): the driven
    // train put where `start` says once its shapes are loaded, the player
    // in its cab; the consist loaded here, else the one chosen last in the
    // start menu. "" done or left as it stands, else why there is no train.
    [[nodiscard]] virtual std::string editor_play(const editor::PlayStart& /*start*/) { return "this scene has no track"; }
    // The route was loaded with track for trains.
    [[nodiscard]] virtual bool editor_has_track() const { return false; }
    // The open project's data of cars (editor::Bridge::car_companions) for
    // every car made from now on, and whether a train there has a car made
    // with others.
    virtual void editor_car_companions(const std::map<std::string, std::string>& /*companions*/, const std::string& /*route*/) {}
    // editor::Bridge::route_built, aside.
    virtual void editor_route_built(const std::filesystem::path& /*installation*/) {}
    // The lamp in hand in the car editor (editor::Bridge::car_lamp), on
    // the shown consist's cars of that file.
    virtual void editor_car_lamp(const std::string& /*folder*/, const std::string& /*name*/, bool /*engine*/, std::int32_t /*lamp*/) {}
    [[nodiscard]] virtual bool editor_cars_outdated() const { return false; }
    // A model's lamps as the game has them (the editor's model lamps,
    // docs/editor.md 3.1): its file as found (VFS) and its lamps; and the
    // lamps the editor gave a model, shown at once.
    [[nodiscard]] virtual std::optional<std::pair<std::string, std::vector<formats::ShapeLight>>> editor_model_lamps(const std::string&) const {
        return std::nullopt;
    }
    virtual void editor_set_model_lamps(const std::string&, const std::vector<formats::ShapeLight>&) {}
    // A model changed in the Model window and not saved ("" none); saved as
    // its buttons do ("" done, else why not).
    [[nodiscard]] virtual std::string editor_unsaved_model() const { return {}; }
    virtual std::string editor_save_model() { return {}; }
    // The same, one by one, for the editor's autosave; one put back, not saved.
    [[nodiscard]] virtual std::vector<editor::ModelEdit> editor_model_edits() const { return {}; }
    virtual bool editor_put_model_back(const editor::ModelEdit&) { return false; }
    // The start's loading, as the last update left it.
    [[nodiscard]] virtual SceneLoading loading() const { return {}; }
    // For the Discord profile, asked about once a second; none: nothing shown.
    [[nodiscard]] virtual std::optional<ScenePresence> presence() const { return std::nullopt; }
    // Discord's "Join" from a player's profile: the start menu takes the
    // games joined so (DiscordStatus hands it the secret).
    [[nodiscard]] virtual bool wants_discord_joins() const { return false; }
    virtual void discord_join(const std::string& secret) { (void)secret; }
    // A cab control in hand (dragged): in the mouse lock the mouse moves it
    // rather than the view.
    [[nodiscard]] virtual bool control_in_hand() const { return false; }
    // On foot with something for Enter where he stands (key_layout.hpp,
    // offers_enter): E does it, else E opens the car menu.
    [[nodiscard]] virtual bool engineer_action_at_hand() const { return false; }
    // Car `car` of the driven train, shape space to world (--capture-camera).
    [[nodiscard]] virtual std::optional<glm::mat4> train_car_transform(std::size_t) const { return std::nullopt; }
    // The engineer into the driven train's cab (--capture-cab).
    virtual void enter_cab() {}
    // The engineer sits in a cab (the near plane's experiment).
    [[nodiscard]] virtual bool seated_in_cab() const { return false; }
    // The panel's Train tab: whether the scene has one, and its contents.
    [[nodiscard]] virtual bool has_train_panel() const { return false; }
    virtual void draw_train_panel() const {}
    // The Esc menu (game_menu.hpp): the track map there (Track control, or
    // the network player's map) and opened; the brakes' settings for the
    // driven train (remembered already; the next train takes them anyway).
    [[nodiscard]] virtual bool has_track_control() const { return false; }
    virtual void open_track_control() {}
    virtual void apply_brake_settings(const BrakeSettings& /*settings*/) {}
    // --capture-menu: pick an item of the open car menu; the menu as text.
    virtual void choose_car_menu_item(int) {}
    // --capture-uncouple: uncouple the driven train before car `index` (from 0).
    virtual void uncouple_driven(std::size_t) {}
    // --capture-couple: couple the driven train at its front (or rear) end
    // to the train standing there.
    virtual void couple_driven(bool) {}
    // --capture-drive: train `index` (from 0, in order) becomes the driven one.
    virtual void drive_unit(std::size_t) {}
    // --capture-board: the engineer on the ground at a cab door of car
    // `index` (from 0) of the driven train.
    virtual void stand_at_cab_door(std::size_t) {}
    // --capture-hand-switch: the engineer on foot by the hand switch nearest
    // to the driven train; the report prints its branch.
    virtual void stand_at_hand_switch() {}
    virtual void report_hand_switch() const {}
    // --capture-screen-click: a click on object `object` of the screen of display `display` in the driven cab.
    virtual void click_screen(std::uint32_t /*display*/, std::size_t /*object*/) {}
    // --capture-display-click: a click at (x, y) of the driven cab's train display `display`.
    virtual bool click_display(const std::string& /*display*/, float /*x*/, float /*y*/) { return false; }
    // --watch-displays: the trains' displays read anew when their files change.
    virtual void set_watch_displays(bool /*on*/) {}
    // --capture-passage: the engineer at the passage door of car `index`.
    virtual void stand_at_passage(std::size_t) {}
    // How closed in the listener is, for the sounds' echo (openRTS, the
    // "Echo" sound setting): 0 in the open .. 1 deep in a tunnel.
    [[nodiscard]] virtual float echo_amount() const { return 0.0f; }
    // How fast the camera moves with what it rides on, m/s, scene (the
    // listener's Doppler: TrainView::listener_velocity); zero standing.
    [[nodiscard]] virtual glm::vec3 listener_velocity() const { return glm::vec3{0.0f}; }
    [[nodiscard]] virtual std::string car_menu_report() const { return {}; }
    // --capture-ok: the scenario's open message closed (its OK).
    virtual void close_activity_message() {}
    // --capture-report: the first item of the scenario's report menu picked
    // (each menu once).
    virtual void report_activity() {}
    // The inspector's choice as text (--capture-inspect).
    [[nodiscard]] virtual std::string inspector_report() const { return {}; }
    // The tape window's tape as text (--capture-tape).
    [[nodiscard]] virtual std::string tape_report() const { return {}; }
    // The window the player's own control desks are assigned in (desks.hpp).
    virtual void open_desks() {}
    [[nodiscard]] virtual bool desks_open() const { return false; }
    // The pneumatics inspector on car `car` of the driven train and what it
    // shows (--capture-air-inspector).
    virtual void open_air_inspector(std::size_t) {}
    [[nodiscard]] virtual std::string air_inspector_report() const { return {}; }
    // The player's train's timetable as it stands (--capture-boarding).
    [[nodiscard]] virtual std::string timetable_report() const { return {}; }
    // What the shadows look at most closely this frame (after submit): the
    // cab the engineer is in.
    [[nodiscard]] virtual std::optional<renderer::ShadowFocus> shadow_focus() const { return std::nullopt; }
    // The player's train's place this frame (route space; the temporal AA's
    // trains move by it), none without one.
    [[nodiscard]] virtual std::optional<glm::vec3> player_train_place() const { return std::nullopt; }
    // The body (place and turn, route space) of the car the camera rides in.
    [[nodiscard]] virtual std::optional<glm::mat4> riding_body() const { return std::nullopt; }
    // The trains' cars drawn this frame (after submit()), for the screen's
    // motion and the rays' light kept (renderer::MovingCars).
    [[nodiscard]] virtual std::span<const renderer::MovingCar> moving_cars() const { return {}; }
    // The room the engineer is in (the cab's or salon's box), for the light
    // shafts' dust (renderer/light_shafts.hpp).
    [[nodiscard]] virtual std::optional<renderer::LightShaftRoom> light_shaft_room() const { return std::nullopt; }
    // The lamps' beams in the falling snow or rain this frame (none: clear).
    [[nodiscard]] virtual renderer::LightShaftBeams light_shaft_beams() const { return {}; }
    // How much of the lamps' light the air scatters, per metre, by the
    // weather, the season and the hour (renderer::air_scattering), the mist
    // `mist` times as thick (SceneEffectSettings::mist); 0: none. Its layer
    // on the ground apart: mist().
    [[nodiscard]] virtual float lamp_air(float mist) const {
        static_cast<void>(mist);
        return 0.0f;
    }
    // The map the morning's low patches lie on (ground_mist.hpp), the eye in
    // it filled in; null while there are none.
    virtual void fill_ground_mist(renderer::GroundMistFrame& /*frame*/) const {}
    [[nodiscard]] virtual const renderer::SceneMist& mist() const {
        static const renderer::SceneMist none;
        return none;
    }
    // In flight: the sphere the lamps' shadows cover, where the camera looks
    // (nullopt: the shadow focus, or around the view).
    [[nodiscard]] virtual std::optional<renderer::ShadowFocus> lamp_shadow_focus(const ViewerCamera&) const { return std::nullopt; }
};

struct SceneLoadResult {
    std::unique_ptr<ViewerScene> scene;
    std::string error;
};

// Content a scene reads: the VFS over the installation, with hot reload when
// `watching` (changes are taken with Vfs::poll_changes each frame).
struct SceneContent {
    std::shared_ptr<core::Vfs> vfs;
    bool watching = false;
    std::string consist;         // route scenes: consist to load, put on a path start
    std::string path;            // route scenes: the path for the consist (file name, id or name); the first by default
    bool track_control = false;  // route scenes: open the Track control window at start
    int start_state = -1;        // route scenes: the DLLs' start (--start cold|on|running)
    // Route scenes: the player's train on chocks under its first and last
    // wheels when its consist puts none (--chocks: the menu's choice).
    bool start_chocks = false;
    // Route scenes: a saved situation to put the trains back from
    // (--situation: a file, or a name in the route's situation folder).
    std::filesystem::path situation;
    // Route scenes: where the player starts (--spawn): 0 as before (the
    // camera at the route start), 1 the cab, 2 beside the cab car, 3 above
    // the train.
    int start_view = 0;
    // Route scenes: every train on the openRTS realistic air (--realistic-air,
    // the Train window's "Realistic air (openRTS)" from the start).
    bool realistic_air = false;
    // Route scenes: the start menu's brakes' preset (brake_settings_ui.hpp),
    // applied before the first train is made.
    BrakeSettings brakes;
    // Route scenes: the realistic air with the pneumatics of parts for this
    // run (--physical-air; docs/pneumatics.md), nothing remembered.
    bool physical_air = false;
    // Route scenes: no train comes off the rails in this run (--no-derail,
    // TrainSettings::derailment), nothing remembered; not in a network game.
    bool no_derail = false;
    // Route scenes: save the situation under this name once the train
    // stands on the track (--save-situation).
    std::string save_situation;
    // The installation folder: RTS's own files (RTS\config.ini) are not in the VFS.
    std::filesystem::path root;
    // Route scenes: an RTS startup snapshot to set the world from
    // (--mp-snapshot, docs/net.md): junctions, signal aspects, trains.
    std::shared_ptr<const net::Snapshot> snapshot;
    // Route scenes: a live RTS server (--mp-connect) the snapshot came from;
    // the scene watches its game (NetSession). `early`: packages that came
    // after the snapshot's end.
    std::shared_ptr<net::RtsConnection> connection;
    std::string server_address; // as --mp-connect gave it
    // The login's nick and dispatcher password: the game logs in again by
    // itself when the connection breaks (NetRejoin).
    std::string server_nick, server_password;
    std::vector<net::ReceivedPackage> early;
    // Route scenes: logged in to an openRTS server as the dispatcher's
    // console (--mp-console): Track control and the console's window.
    bool console = false;
    // Route scenes: the host of a user-hosted room: a player with the
    // dispatcher's Track control and console window.
    bool host = false;
    // Route scenes: an RTS scenario to start (--activity,
    // docs/activities.md) and the folder of its own files (RTS_ACT/<name>).
    std::shared_ptr<const formats::Activity> activity;
    core::VirtualPath activity_folder;
    // Route scenes: a saved game to start from (--load, docs/saves.md), put
    // back once the world is loaded (the scenario's state before its start).
    std::filesystem::path load_game;
    // The scenario as --activity named it (a save keeps it to start again).
    std::string activity_name;
};

[[nodiscard]] SceneLoadResult load_shape_scene(SceneContent content, const core::VirtualPath& shape, float initial_frame = 0.0f);
[[nodiscard]] SceneLoadResult load_route_scene(SceneContent content, const core::VirtualPath& route);

} // namespace openrts::viewer
#endif
